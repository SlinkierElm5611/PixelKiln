//
// Created by Stefan Balta on 2026-09-21.
//

// Presentation tests. They open real windows, so they need a display and are only registered with
// -DPIXELKILN_TEST_WINDOW=ON (see tests/CMakeLists.txt). Tests run on the main thread, as AppKit requires.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#else
#define GLFW_EXPOSE_NATIVE_X11
#endif
#include <GLFW/glfw3native.h>

#include "testFramework.h"
#include "testUtil.h"

static const uint32_t backgroundVertSpirv[] =
#include "background.vert.h"
;
static const uint32_t solidFragSpirv[] =
#include "solid.frag.h"
;
static const uint32_t doubleSpirv[] =
#include "double.comp.h"
;

// A visible GLFW window for the duration of a test.
struct TestWindow {
    GLFWwindow* window = nullptr;

    TestWindow(int width, int height)
    {
        REQUIRE(glfwInit());
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        window = glfwCreateWindow(width, height, "PixelKiln test", nullptr, nullptr);
        REQUIRE(window);
        pumpEvents();
    }
    ~TestWindow()
    {
        glfwDestroyWindow(window);
    }

    NativeWindow native() const
    {
#if defined(_WIN32)
        return {NATIVE_WINDOW_WIN32, GetModuleHandleW(nullptr), glfwGetWin32Window(window)};
#elif defined(__APPLE__)
        return {NATIVE_WINDOW_COCOA_VIEW, nullptr, glfwGetCocoaView(window)};
#else
        return {NATIVE_WINDOW_XLIB, glfwGetX11Display(),
                reinterpret_cast<void*>(static_cast<uintptr_t>(glfwGetX11Window(window)))};
#endif
    }

    void framebufferSize(uint32_t &width, uint32_t &height) const
    {
        int w = 0, h = 0;
        glfwGetFramebufferSize(window, &w, &h);
        width = uint32_t(w);
        height = uint32_t(h);
    }

    static void pumpEvents()
    {
        for (int i = 0; i < 10; i++) {
            glfwWaitEventsTimeout(0.01);
        }
    }
};

static uint64_t createSwapchain(PixelKiln &kiln, const TestWindow &window, uint32_t maxFramesInFlight = 2)
{
    uint32_t width, height;
    window.framebufferSize(width, height);
    SwapchainDesc desc{};
    desc.width = width;
    desc.height = height;
    desc.maxFramesInFlight = maxFramesInFlight;
    return kiln.createSwapchain(window.native(), desc);
}

// Full screen solid color in the given format.
static uint64_t loadSolidFormat(PixelKiln &kiln, ImageFormat format)
{
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(backgroundVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.colorFormats = {format};
    return kiln.loadRasterDrawProgram(program);
}

// Full screen solid color in the swapchain's format.
static uint64_t loadSolid(PixelKiln &kiln, uint64_t swapchain)
{
    return loadSolidFormat(kiln, kiln.getSwapchainInfo(swapchain).format);
}

static ProgramCall solidCall(uint64_t program, uint64_t image, const float (&color)[4])
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = program;
    call.bindings = {{.data = color, .size = sizeof(color)}};
    call.colorTargets = {{image, true, {0.0f, 0.0f, 0.0f, 1.0f}}};
    call.vertexCount = 3;
    return call;
}

static uint64_t drawSolid(PixelKiln &kiln, uint64_t program, uint64_t image, const float (&color)[4])
{
    return kiln.call(solidCall(program, image, color));
}

// A frame's offscreen work, recorded: a deferred upload of the frame's input, two dependent double.comp calls
// (input -> first -> second, each value * 2 + 1) and a solid color draw into an offscreen image.
struct OffscreenFrame {
    static constexpr uint32_t COUNT = 64 * 64;
    static constexpr uint32_t SIZE = 32;
    PixelKiln &kiln;
    uint64_t doubleProgram = 0;
    uint64_t drawProgram = 0;
    uint64_t input = 0;
    uint64_t first = 0;
    uint64_t second = 0;
    uint64_t image = 0;
    int lastFrame = -1;

    explicit OffscreenFrame(PixelKiln &kiln) : kiln(kiln)
    {
        doubleProgram = kiln.loadComputeProgram({shaderFrom(doubleSpirv), {UNIFORM_BINDING_TYPE_STORAGE_BUFFER,
                                                                           UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
        drawProgram = loadSolidFormat(kiln, IMAGE_FORMAT_RGBA8_UNORM);
        input = kiln.createBuffer(COUNT * sizeof(uint32_t));
        first = kiln.createBuffer(COUNT * sizeof(uint32_t));
        second = kiln.createBuffer(COUNT * sizeof(uint32_t));
        image = kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    }

    static uint32_t inputValue(int frame, uint32_t i) { return uint32_t(frame) * 1000003u + i; }
    static uint32_t expectedColor(int frame) { return packRgba(uint32_t(frame % 4) * 85, 128, 255, 255); }

    // Returns the ticket of the frame's last offscreen call.
    uint64_t record(int frame)
    {
        std::vector<uint32_t> values(COUNT);
        for (uint32_t i = 0; i < COUNT; i++) {
            values[i] = inputValue(frame, i);
        }
        kiln.uploadBuffer(input, values.data(), COUNT * sizeof(uint32_t));
        ProgramCall step{};
        step.type = PROGRAM_TYPE_COMPUTE;
        step.program = doubleProgram;
        step.bindings = {{.resource = input}, {.resource = first}};
        step.groupCountX = COUNT / 64;
        kiln.record(step);
        step.bindings = {{.resource = first}, {.resource = second}};
        kiln.record(step);
        const float color[4] = {float(frame % 4) / 3.0f, 128.0f / 255.0f, 1.0f, 1.0f};
        ProgramCall draw{};
        draw.type = PROGRAM_TYPE_RASTER_DRAW;
        draw.program = drawProgram;
        draw.bindings = {{.data = color, .size = sizeof(color)}};
        draw.colorTargets = {{image, true, {0.0f, 0.0f, 0.0f, 1.0f}}};
        draw.vertexCount = 3;
        lastFrame = frame;
        return kiln.record(draw);
    }

    // The results of the last recorded frame (the downloads submit whatever is still only recorded).
    void check()
    {
        std::vector<uint32_t> values = download<uint32_t>(kiln, second, COUNT);
        int wrong = 0;
        for (uint32_t i = 0; i < COUNT; i++) {
            wrong += values[i] != (inputValue(lastFrame, i) * 2 + 1) * 2 + 1;
        }
        CHECK_EQ(wrong, 0);
        std::vector<uint8_t> pixels = downloadPixels(kiln, image, SIZE, SIZE);
        CHECK(nearRgba(pixelAt(pixels, SIZE, SIZE / 2, SIZE / 2), expectedColor(lastFrame)));
        CHECK(nearRgba(pixelAt(pixels, SIZE, 0, SIZE - 1), expectedColor(lastFrame)));
    }
};

// Pixel (x, y) of a downloaded swapchain image as packRgba, whatever the channel order of the format.
static uint32_t swapchainPixel(const std::vector<uint8_t> &pixels, ImageFormat format, uint32_t width, uint32_t x,
                               uint32_t y)
{
    const uint8_t* p = &pixels[(size_t(y) * width + x) * 4];
    bool bgra = format == IMAGE_FORMAT_BGRA8_UNORM || format == IMAGE_FORMAT_BGRA8_SRGB;
    return bgra ? packRgba(p[2], p[1], p[0], p[3]) : packRgba(p[0], p[1], p[2], p[3]);
}

TEST(window_render_and_screenshot)
{
    TestWindow window(256, 256);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    SwapchainInfo info = kiln.getSwapchainInfo(swapchain);
    uint32_t width, height;
    window.framebufferSize(width, height);
    CHECK_EQ(info.width, width);
    CHECK_EQ(info.height, height);
    CHECK(info.imageCount >= 2);
    CHECK_EQ(info.format, IMAGE_FORMAT_BGRA8_UNORM); // requested, and universally supported on desktop
    uint64_t solid = loadSolid(kiln, swapchain);

    const float colors[2][4] = {{1.0f, 0.5f, 0.25f, 1.0f}, {0.0f, 0.25f, 1.0f, 1.0f}};
    const uint32_t expected[2] = {packRgba(255, 128, 64, 255), packRgba(0, 64, 255, 255)};
    for (int frame = 0; frame < 60; frame++) {
        TestWindow::pumpEvents();
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        drawSolid(kiln, solid, image, colors[frame % 2]);
        if (frame % 10 == 0) {
            info = kiln.getSwapchainInfo(swapchain);
            std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
            kiln.downloadImage(image, pixels.data(), pixels.size());
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, info.width / 2, info.height / 2),
                           expected[frame % 2]));
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, 0, 0), expected[frame % 2]));
        }
        kiln.present(swapchain);
    }
    kiln.destroySwapchain(swapchain);
}

// Hundreds of frames with uniform uploads: every acquire / rendered semaphore gets reused many times.
TEST(window_many_frames)
{
    TestWindow window(128, 128);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    uint64_t solid = loadSolid(kiln, swapchain);
    for (int frame = 0; frame < 300; frame++) {
        glfwPollEvents();
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        const float color[4] = {float(frame % 100) / 100.0f, 0.5f, 0.5f, 1.0f};
        drawSolid(kiln, solid, image, color);
        kiln.present(swapchain);
    }
    kiln.waitIdle();
}

// Acquire returns only once the frame maxFramesInFlight presents back is done on the GPU. 16 is more than any swapchain
// here has images, so the driver's own throttling is what limits it.
TEST(window_frames_in_flight)
{
    TestWindow window(128, 128);
    PixelKiln kiln;
    for (uint32_t maxFramesInFlight : {1u, 2u, 16u}) {
        uint64_t swapchain = createSwapchain(kiln, window, maxFramesInFlight);
        uint64_t solid = loadSolid(kiln, swapchain);
        const float color[4] = {0.5f, 0.5f, 1.0f, 1.0f};
        std::vector<uint64_t> tickets;
        for (int frame = 0; frame < 40; frame++) {
            glfwPollEvents();
            uint64_t image = kiln.acquireSwapchainImage(swapchain);
            REQUIRE(image != 0);
            if (tickets.size() >= maxFramesInFlight) {
                CHECK(kiln.isComplete(tickets[tickets.size() - maxFramesInFlight]));
            }
            tickets.push_back(drawSolid(kiln, solid, image, color));
            kiln.present(swapchain);
        }
        kiln.destroySwapchain(swapchain);
    }
}

// Acquire and present without any call in between: present consumes the acquire itself.
TEST(window_present_without_rendering)
{
    TestWindow window(128, 128);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    for (int frame = 0; frame < 20; frame++) {
        glfwPollEvents();
        REQUIRE(kiln.acquireSwapchainImage(swapchain) != 0);
        kiln.present(swapchain);
    }
}

TEST(window_resize)
{
    TestWindow window(200, 150);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    uint64_t solid = loadSolid(kiln, swapchain);
    const float color[4] = {0.0f, 1.0f, 0.0f, 1.0f};

    const int sizes[3][2] = {{320, 200}, {160, 240}, {200, 150}};
    for (const auto &size : sizes) {
        glfwSetWindowSize(window.window, size[0], size[1]);
        TestWindow::pumpEvents();
        uint32_t width, height;
        window.framebufferSize(width, height);
        kiln.resizeSwapchain(swapchain, width, height);
        for (int frame = 0; frame < 3; frame++) {
            uint64_t image = kiln.acquireSwapchainImage(swapchain);
            REQUIRE(image != 0);
            SwapchainInfo info = kiln.getSwapchainInfo(swapchain);
            CHECK_EQ(info.width, width);
            CHECK_EQ(info.height, height);
            drawSolid(kiln, solid, image, color);
            std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
            kiln.downloadImage(image, pixels.data(), pixels.size());
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, info.width - 1, info.height - 1),
                           packRgba(0, 255, 0, 255)));
            kiln.present(swapchain);
        }
    }
}

TEST(window_two_windows)
{
    TestWindow first(160, 120);
    TestWindow second(120, 160);
    PixelKiln kiln;
    uint64_t firstSwapchain = createSwapchain(kiln, first);
    uint64_t secondSwapchain = createSwapchain(kiln, second);
    uint64_t solid = loadSolid(kiln, firstSwapchain);
    CHECK_EQ(kiln.getSwapchainInfo(secondSwapchain).format, kiln.getSwapchainInfo(firstSwapchain).format);
    const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    for (int frame = 0; frame < 30; frame++) {
        glfwPollEvents();
        uint64_t firstImage = kiln.acquireSwapchainImage(firstSwapchain);
        uint64_t secondImage = kiln.acquireSwapchainImage(secondSwapchain);
        REQUIRE(firstImage != 0 && secondImage != 0);
        drawSolid(kiln, solid, firstImage, red);
        drawSolid(kiln, solid, secondImage, blue);
        kiln.present(secondSwapchain);
        kiln.present(firstSwapchain);
    }
    kiln.destroySwapchain(firstSwapchain);
    kiln.destroySwapchain(secondSwapchain);
}

// Destroying a swapchain (or the whole kiln) with an image acquired but never presented.
TEST(window_destroy_with_acquired_image)
{
    TestWindow window(128, 128);
    {
        PixelKiln kiln;
        uint64_t swapchain = createSwapchain(kiln, window);
        REQUIRE(kiln.acquireSwapchainImage(swapchain) != 0);
        kiln.destroySwapchain(swapchain);

        swapchain = createSwapchain(kiln, window);
        uint64_t solid = loadSolid(kiln, swapchain);
        const float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        drawSolid(kiln, solid, image, color);
        // The kiln goes away without destroySwapchain or present.
    }
}

TEST(window_misuse)
{
    TestWindow window(128, 128);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    uint64_t solid = loadSolid(kiln, swapchain);
    const float color[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    SwapchainInfo info = kiln.getSwapchainInfo(swapchain);
    std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);

    CHECK_THROWS_INVALID(kiln.present(swapchain)); // nothing acquired
    uint64_t image = kiln.acquireSwapchainImage(swapchain);
    REQUIRE(image != 0);
    CHECK_THROWS_INVALID(kiln.acquireSwapchainImage(swapchain)); // one at a time
    CHECK_THROWS_INVALID(kiln.destroyImage(image));
    CHECK_THROWS_INVALID(kiln.uploadImage(image, pixels.data(), pixels.size()));
    CHECK_THROWS_INVALID(kiln.downloadImage(image, pixels.data(), pixels.size())); // nothing rendered yet
    drawSolid(kiln, solid, image, color);
    kiln.downloadImage(image, pixels.data(), pixels.size());
    kiln.present(swapchain);

    // After present the handle is stale until acquired again.
    CHECK_THROWS_INVALID(drawSolid(kiln, solid, image, color));
    CHECK_THROWS_INVALID(kiln.downloadImage(image, pixels.data(), pixels.size()));

    // A program for another format can't draw into the window.
    RasterDrawProgram other{};
    other.vertexShader = shaderFrom(backgroundVertSpirv);
    other.fragmentShader = shaderFrom(solidFragSpirv);
    other.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    other.colorFormats = {IMAGE_FORMAT_RGBA16_FLOAT};
    uint64_t wrongFormat = kiln.loadRasterDrawProgram(other);
    image = kiln.acquireSwapchainImage(swapchain);
    REQUIRE(image != 0);
    CHECK_THROWS_INVALID(drawSolid(kiln, wrongFormat, image, color));
    drawSolid(kiln, solid, image, color);
    kiln.present(swapchain);
}

// A multisampled target resolved straight into the window's image, which isn't otherwise rendered to.
TEST(window_msaa_resolve)
{
    TestWindow window(160, 120);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    SwapchainInfo info = kiln.getSwapchainInfo(swapchain);
    uint32_t samples = 0;
    for (uint32_t count : {4u, 8u, 2u}) {
        if (kiln.getSupportedSampleCounts(info.format) & count) {
            samples = count;
            break;
        }
    }
    if (!samples) {
        std::printf("  skipped: the window's format can't be multisampled\n");
        return;
    }
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(backgroundVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.colorFormats = {info.format};
    program.samples = samples;
    uint64_t draw = kiln.loadRasterDrawProgram(program);
    uint64_t target = kiln.createImage({info.width, info.height, info.format, IMAGE_USAGE_COLOR_TARGET, samples});

    const float color[4] = {0.25f, 0.5f, 1.0f, 1.0f};
    for (int frame = 0; frame < 12; frame++) {
        TestWindow::pumpEvents();
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        ProgramCall call{};
        call.type = PROGRAM_TYPE_RASTER_DRAW;
        call.program = draw;
        call.bindings = {{.data = color, .size = sizeof(color)}};
        call.colorTargets = {{.image = target, .clearColor = {0.0f, 0.0f, 0.0f, 1.0f}, .resolveImage = image,
                              .store = false}};
        call.vertexCount = 3;
        kiln.call(call);
        if (frame % 4 == 0) {
            std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
            kiln.downloadImage(image, pixels.data(), pixels.size());
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, info.width / 2, info.height / 2),
                           packRgba(64, 128, 255, 255)));
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, 0, info.height - 1),
                           packRgba(64, 128, 255, 255)));
        }
        kiln.present(swapchain);
    }
    kiln.destroySwapchain(swapchain);
}

// Offscreen work (a deferred upload, dependent computes, an offscreen draw) and the draw into the window all recorded,
// never flushed: present() submits the frame as one submission, which waits for the acquire. Some frames download the
// window's image (and the offscreen results) mid-frame, which submits the recorded work before present.
TEST(window_record_frame_without_flush)
{
    TestWindow window(160, 120);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    uint64_t solid = loadSolid(kiln, swapchain);
    OffscreenFrame offscreen(kiln);
    const float colors[2][4] = {{1.0f, 0.5f, 0.25f, 1.0f}, {0.0f, 0.25f, 1.0f, 1.0f}};
    const uint32_t expected[2] = {packRgba(255, 128, 64, 255), packRgba(0, 64, 255, 255)};
    std::vector<uint64_t> tickets;
    for (int frame = 0; frame < 60; frame++) {
        glfwPollEvents();
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        tickets.push_back(offscreen.record(frame));
        tickets.push_back(kiln.record(solidCall(solid, image, colors[frame % 2])));
        if (frame % 10 == 0) {
            SwapchainInfo info = kiln.getSwapchainInfo(swapchain);
            std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
            kiln.downloadImage(image, pixels.data(), pixels.size());
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, info.width / 2, info.height / 2),
                           expected[frame % 2]));
            offscreen.check();
        }
        kiln.present(swapchain);
    }
    offscreen.check();
    kiln.waitIdle();
    for (uint64_t ticket : tickets) {
        CHECK(kiln.isComplete(ticket));
    }
    kiln.destroySwapchain(swapchain);
}

// Offscreen work recorded while nothing is rendered to the acquired image: present() still has the acquire pending and
// submits the recorded work together with the image's transition, all waiting for the acquire. Some frames wait for the
// offscreen work before presenting, which leaves present() an empty batch.
TEST(window_record_offscreen_present_without_rendering)
{
    TestWindow window(128, 128);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    OffscreenFrame offscreen(kiln);
    uint64_t ticket = 0;
    for (int frame = 0; frame < 40; frame++) {
        glfwPollEvents();
        REQUIRE(kiln.acquireSwapchainImage(swapchain) != 0);
        ticket = offscreen.record(frame);
        if (frame % 5 == 3) {
            kiln.wait(ticket);
        }
        kiln.present(swapchain);
        if (frame % 8 == 0) {
            offscreen.check();
        }
    }
    kiln.wait(ticket);
    offscreen.check();
    kiln.destroySwapchain(swapchain);
}

// The pattern the examples use: offscreen work recorded and flushed on its own (it doesn't wait for the window), then
// the draw into the window recorded and submitted by present().
TEST(window_flush_before_swapchain_draw)
{
    TestWindow window(160, 120);
    PixelKiln kiln;
    uint64_t swapchain = createSwapchain(kiln, window);
    uint64_t solid = loadSolid(kiln, swapchain);
    OffscreenFrame offscreen(kiln);
    const float colors[2][4] = {{0.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f, 1.0f}};
    const uint32_t expected[2] = {packRgba(0, 255, 0, 255), packRgba(255, 0, 255, 255)};
    for (int frame = 0; frame < 60; frame++) {
        glfwPollEvents();
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        uint64_t offscreenTicket = offscreen.record(frame);
        kiln.flush();
        if (frame % 4 == 1) {
            kiln.wait(offscreenTicket); // already submitted, independent of the window
        }
        kiln.record(solidCall(solid, image, colors[frame % 2]));
        if (frame % 10 == 0) {
            SwapchainInfo info = kiln.getSwapchainInfo(swapchain);
            std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
            kiln.downloadImage(image, pixels.data(), pixels.size());
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, 0, info.height - 1), expected[frame % 2]));
            offscreen.check();
        }
        kiln.present(swapchain);
    }
    offscreen.check();
    kiln.destroySwapchain(swapchain);
}

// Two windows drawn by recorded calls in one batch, presented in the opposite order: the first present submits both
// draws (waiting for both acquires), the second only the transition of its image.
TEST(window_two_windows_recorded)
{
    TestWindow first(160, 120);
    TestWindow second(120, 160);
    PixelKiln kiln;
    uint64_t firstSwapchain = createSwapchain(kiln, first);
    uint64_t secondSwapchain = createSwapchain(kiln, second);
    uint64_t solid = loadSolid(kiln, firstSwapchain);
    OffscreenFrame offscreen(kiln);
    const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    for (int frame = 0; frame < 30; frame++) {
        glfwPollEvents();
        uint64_t firstImage = kiln.acquireSwapchainImage(firstSwapchain);
        uint64_t secondImage = kiln.acquireSwapchainImage(secondSwapchain);
        REQUIRE(firstImage != 0 && secondImage != 0);
        kiln.record(solidCall(solid, firstImage, red));
        offscreen.record(frame);
        kiln.record(solidCall(solid, secondImage, blue));
        if (frame % 10 == 5) {
            SwapchainInfo info = kiln.getSwapchainInfo(firstSwapchain);
            std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
            kiln.downloadImage(firstImage, pixels.data(), pixels.size());
            CHECK(nearRgba(swapchainPixel(pixels, info.format, info.width, info.width / 2, info.height / 2),
                           packRgba(255, 0, 0, 255)));
        }
        kiln.present(secondSwapchain);
        kiln.present(firstSwapchain);
    }
    offscreen.check();
    kiln.destroySwapchain(firstSwapchain);
    kiln.destroySwapchain(secondSwapchain);
}

// Destroying a swapchain (or the whole kiln) while a recorded, never flushed draw into its acquired image holds the
// acquire wait.
TEST(window_destroy_with_recorded_frame)
{
    TestWindow window(128, 128);
    const float color[4] = {1.0f, 1.0f, 0.0f, 1.0f};
    {
        PixelKiln kiln;
        OffscreenFrame offscreen(kiln);
        uint64_t swapchain = createSwapchain(kiln, window);
        uint64_t solid = loadSolid(kiln, swapchain);
        uint64_t image = kiln.acquireSwapchainImage(swapchain);
        REQUIRE(image != 0);
        offscreen.record(0);
        kiln.record(solidCall(solid, image, color));
        kiln.destroySwapchain(swapchain);
        offscreen.check(); // the recorded offscreen work still ran

        // Recorded offscreen work only, image acquired but untouched.
        swapchain = createSwapchain(kiln, window);
        REQUIRE(kiln.acquireSwapchainImage(swapchain) != 0);
        offscreen.record(1);
        kiln.destroySwapchain(swapchain);
        offscreen.check();
    }
    {
        PixelKiln kiln;
        OffscreenFrame offscreen(kiln);
        uint64_t swapchain = createSwapchain(kiln, window);
        uint64_t solid = loadSolid(kiln, swapchain);
        for (int frame = 0; frame < 3; frame++) {
            glfwPollEvents();
            uint64_t image = kiln.acquireSwapchainImage(swapchain);
            REQUIRE(image != 0);
            offscreen.record(frame);
            kiln.record(solidCall(solid, image, color));
            if (frame < 2) {
                kiln.present(swapchain);
            }
        }
        // The kiln goes away with the last frame recorded, never flushed or presented.
    }
}
