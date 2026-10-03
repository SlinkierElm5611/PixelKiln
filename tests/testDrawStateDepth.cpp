//
// Created by Stefan Balta on 2026-09-28.
//

// Draw state set on the program (the defaults of its calls) and the depth fields of DrawState: compare op, depth test,
// depth write and depth bias. Each test records all its calls and flushes once, so state one call left in the command
// buffer would show in the next.

#include <cstdint>
#include <optional>
#include <vector>

#include "testFramework.h"
#include "testUtil.h"

static const uint32_t positionVertSpirv[] =
#include "position.vert.h"
;
static const uint32_t solidFragSpirv[] =
#include "solid.frag.h"
;

static const uint32_t SIZE = 64;
static const float RED[4] = {1.0f, 0.0f, 0.0f, 1.0f};
static const float GREEN[4] = {0.0f, 1.0f, 0.0f, 1.0f};
static const float BLUE[4] = {0.0f, 0.0f, 1.0f, 1.0f};
static const float WHITE[4] = {1.0f, 1.0f, 1.0f, 1.0f};
static const uint32_t BLACK_PIXEL = packRgba(0, 0, 0, 255);
static const uint32_t RED_PIXEL = packRgba(255, 0, 0, 255);
static const uint32_t GREEN_PIXEL = packRgba(0, 255, 0, 255);
static const uint32_t BLUE_PIXEL = packRgba(0, 0, 255, 255);
static const uint32_t WHITE_PIXEL = packRgba(255, 255, 255, 255);

// position.vert + solid.frag: vec4 positions from vertex buffer 0, color from uniform binding 0, one RGBA8 color target
// and a depth target of depthFormat (none when UNDEFINED).
static RasterDrawProgram solidProgram(ImageFormat depthFormat)
{
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{4 * sizeof(float)}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    program.depthFormat = depthFormat;
    return program;
}

struct Mesh {
    uint64_t buffer;
    uint32_t vertexCount;
};

static Mesh createMesh(PixelKiln &kiln, const std::vector<float> &positions)
{
    uint64_t buffer = kiln.createBuffer(positions.size() * sizeof(float));
    kiln.uploadBuffer(buffer, positions.data(), positions.size() * sizeof(float));
    return {buffer, static_cast<uint32_t>(positions.size() / 4)};
}

// Covers the whole target at depth z. Clockwise in the target (clip space y = -1 is the top row).
static std::vector<float> fullScreenTriangle(float z)
{
    return {-1.0f, -1.0f, z, 1.0f, 3.0f, -1.0f, z, 1.0f, -1.0f, 3.0f, z, 1.0f};
}

// Every row of clip space x0..x1, at depth z0 on its left edge and z1 on its right.
static std::vector<float> rectangle(float x0, float x1, float z0, float z1)
{
    return {x0, -1.0f, z0, 1.0f, x1, -1.0f, z1, 1.0f, x0, 1.0f, z0, 1.0f,
            x0, 1.0f, z0, 1.0f, x1, -1.0f, z1, 1.0f, x1, 1.0f, z1, 1.0f};
}

// A SIZE x SIZE color target and, when depth is set, a D32 depth target.
struct Targets {
    uint64_t color;
    uint64_t depth;
};

static Targets createTargets(PixelKiln &kiln, bool depth = true)
{
    Targets targets{};
    targets.color = kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    if (depth) {
        targets.depth = kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});
    }
    return targets;
}

// Draws `mesh` in `color`. With `clear` the call first clears its targets: color to black, depth to clearDepth.
static ProgramCall drawCall(uint64_t program, const Mesh &mesh, const float (&color)[4], const Targets &targets,
                            bool clear, float clearDepth = 1.0f)
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = program;
    call.bindings = {{.data = color, .size = sizeof(color)}};
    call.colorTargets = {{targets.color, clear, {0.0f, 0.0f, 0.0f, 1.0f}}};
    if (targets.depth) {
        call.depthTarget = {targets.depth, clear, clearDepth};
    }
    call.vertexBuffers = {mesh.buffer};
    call.vertexCount = mesh.vertexCount;
    return call;
}

// How many pixels of columns x0..x1 - 1 (every row) of a SIZE x SIZE RGBA8 image aren't `expected`, each channel
// within `tolerance`.
static int wrongPixels(const std::vector<uint8_t> &pixels, uint32_t x0, uint32_t x1, uint32_t expected,
                       int tolerance = 0)
{
    int wrong = 0;
    for (uint32_t y = 0; y < SIZE; y++) {
        for (uint32_t x = x0; x < x1; x++) {
            wrong += !nearRgba(pixelAt(pixels, SIZE, x, y), expected, tolerance);
        }
    }
    return wrong;
}

static int wrongPixels(PixelKiln &kiln, uint64_t image, uint32_t expected, int tolerance = 0)
{
    return wrongPixels(downloadPixels(kiln, image, SIZE, SIZE), 0, SIZE, expected, tolerance);
}

// The new program fields are the defaults of its calls: with no override, each program draws with its own front face,
// depth compare op, blend equation, color write mask and depth bias.
TEST(draw_state_program_defaults)
{
    PixelKiln kiln;
    Mesh far = createMesh(kiln, fullScreenTriangle(0.25f));
    Mesh middle = createMesh(kiln, fullScreenTriangle(0.5f));

    RasterDrawProgram cullBack = solidProgram(IMAGE_FORMAT_UNDEFINED);
    cullBack.cullMode = CULL_MODE_BACK;
    RasterDrawProgram cullBackClockwise = cullBack;
    cullBackClockwise.frontFace = FRONT_FACE_CLOCKWISE;
    RasterDrawProgram greater = solidProgram(IMAGE_FORMAT_D32_FLOAT);
    greater.depthCompare = COMPARE_OP_GREATER;
    RasterDrawProgram additive = solidProgram(IMAGE_FORMAT_UNDEFINED);
    additive.blendEnable = true;
    additive.blendEquation = BLEND_EQUATION_ADDITIVE;
    RasterDrawProgram redAlpha = solidProgram(IMAGE_FORMAT_UNDEFINED);
    redAlpha.colorWriteMask = COLOR_COMPONENT_R | COLOR_COMPONENT_A;
    RasterDrawProgram biased = solidProgram(IMAGE_FORMAT_D32_FLOAT);
    biased.depthBias.constant = -1000.0f;
    const uint64_t cullBackProgram = kiln.loadRasterDrawProgram(cullBack);
    const uint64_t cullBackClockwiseProgram = kiln.loadRasterDrawProgram(cullBackClockwise);
    const uint64_t greaterProgram = kiln.loadRasterDrawProgram(greater);
    const uint64_t additiveProgram = kiln.loadRasterDrawProgram(additive);
    const uint64_t redAlphaProgram = kiln.loadRasterDrawProgram(redAlpha);
    const uint64_t depthProgram = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
    const uint64_t biasedProgram = kiln.loadRasterDrawProgram(biased);

    // The clockwise triangle is back facing under the default counter-clockwise front face, front facing under CW.
    const Targets culled = createTargets(kiln, false);
    kiln.record(drawCall(cullBackProgram, middle, WHITE, culled, true));
    const Targets clockwise = createTargets(kiln, false);
    kiln.record(drawCall(cullBackClockwiseProgram, middle, WHITE, clockwise, true));

    // Reversed depth, cleared to 0: red at 0.5 passes GREATER, green at 0.25 and blue at the same 0.5 don't.
    const Targets reversed = createTargets(kiln);
    kiln.record(drawCall(greaterProgram, middle, RED, reversed, true, 0.0f));
    kiln.record(drawCall(greaterProgram, far, GREEN, reversed, false));
    kiln.record(drawCall(greaterProgram, middle, BLUE, reversed, false));

    // (0.25, 0.5, 0, 0.5) added to (0.5, 0.25, 0.25, 0.5); the default ALPHA equation would give (96, 96, 32, 191).
    const float quarterHalf[4] = {0.25f, 0.5f, 0.0f, 0.5f};
    const Targets added = createTargets(kiln, false);
    ProgramCall addCall = drawCall(additiveProgram, middle, quarterHalf, added, true);
    addCall.colorTargets = {{added.color, true, {0.5f, 0.25f, 0.25f, 0.5f}}};
    kiln.record(addCall);

    // (1, 1, 0, 1) over (0, 0, 1, 0) only writes red and alpha.
    const float yellow[4] = {1.0f, 1.0f, 0.0f, 1.0f};
    const Targets masked = createTargets(kiln, false);
    ProgramCall maskCall = drawCall(redAlphaProgram, middle, yellow, masked, true);
    maskCall.colorTargets = {{masked.color, true, {0.0f, 0.0f, 1.0f, 0.0f}}};
    kiln.record(maskCall);

    // Red at 0.5 without bias, then green at the same depth biased towards the viewer passes LESS.
    const Targets redrawn = createTargets(kiln);
    kiln.record(drawCall(depthProgram, middle, RED, redrawn, true));
    kiln.record(drawCall(biasedProgram, middle, GREEN, redrawn, false));
    kiln.flush();

    CHECK_EQ(wrongPixels(kiln, culled.color, BLACK_PIXEL), 0);
    CHECK_EQ(wrongPixels(kiln, clockwise.color, WHITE_PIXEL), 0);
    CHECK_EQ(wrongPixels(kiln, reversed.color, RED_PIXEL), 0);
    CHECK_EQ(wrongPixels(kiln, added.color, packRgba(191, 191, 64, 255), 2), 0);
    CHECK_EQ(wrongPixels(kiln, masked.color, packRgba(255, 0, 255, 255)), 0);
    CHECK_EQ(wrongPixels(kiln, redrawn.color, GREEN_PIXEL), 0);
}

// Clip space x edges of three columns, on whole pixels (0, 22, 42 and 64).
static const float COLUMN_EDGES[4] = {-1.0f, -0.3125f, 0.3125f, 1.0f};

static uint32_t columnPixel(int edge)
{
    return uint32_t((COLUMN_EDGES[edge] + 1.0f) * SIZE / 2);
}

// Bit i set when column i is white, -1 when a column is neither all white nor all black.
static int whiteColumns(PixelKiln &kiln, uint64_t image)
{
    std::vector<uint8_t> pixels = downloadPixels(kiln, image, SIZE, SIZE);
    int white = 0;
    for (int i = 0; i < 3; i++) {
        if (wrongPixels(pixels, columnPixel(i), columnPixel(i + 1), WHITE_PIXEL) == 0) {
            white |= 1 << i;
        } else if (wrongPixels(pixels, columnPixel(i), columnPixel(i + 1), BLACK_PIXEL) != 0) {
            return -1;
        }
    }
    return white;
}

// Every compare op, against depth cleared to 0.5, on three columns at 0.25, 0.5 and 0.75 (without writing depth). A
// call that doesn't set depthCompare uses the program's LESS, not the ALWAYS of the call before it.
TEST(draw_state_depth_compare)
{
    PixelKiln kiln;
    const uint64_t program = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
    std::vector<float> positions;
    const float depths[3] = {0.25f, 0.5f, 0.75f};
    for (int i = 0; i < 3; i++) {
        std::vector<float> column = rectangle(COLUMN_EDGES[i], COLUMN_EDGES[i + 1], depths[i], depths[i]);
        positions.insert(positions.end(), column.begin(), column.end());
    }
    const Mesh columns = createMesh(kiln, positions);
    const uint64_t depth = kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});

    struct Case {
        std::optional<CompareOp> compare;
        int drawn; // bit i: the column at depths[i]
    };
    const Case cases[] = {
        {COMPARE_OP_NEVER, 0b000},
        {COMPARE_OP_LESS, 0b001},
        {COMPARE_OP_EQUAL, 0b010},
        {COMPARE_OP_LESS_OR_EQUAL, 0b011},
        {COMPARE_OP_GREATER, 0b100},
        {COMPARE_OP_NOT_EQUAL, 0b101},
        {COMPARE_OP_GREATER_OR_EQUAL, 0b110},
        {COMPARE_OP_ALWAYS, 0b111},
        {std::nullopt, 0b001},
    };
    std::vector<uint64_t> images;
    for (const Case &c : cases) {
        images.push_back(kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET}));
        ProgramCall call = drawCall(program, columns, WHITE, {images.back(), depth}, true, 0.5f);
        if (c.compare) {
            call.drawState.depthWrite = false;
            call.drawState.depthCompare = c.compare;
        }
        kiln.record(call);
    }
    kiln.flush();

    for (size_t i = 0; i < images.size(); i++) {
        CHECK_EQ(whiteColumns(kiln, images[i]), cases[i].drawn);
    }
}

// With the depth test off a call draws everywhere and writes no depth, unlike COMPARE_OP_ALWAYS, which writes it
// everywhere; with depthWrite off it tests without writing. The calls after them test and write again.
TEST(draw_state_depth_test_write)
{
    PixelKiln kiln;
    const uint64_t program = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
    const Mesh leftNear = createMesh(kiln, rectangle(-1.0f, 0.0f, 0.3f, 0.3f));
    const Mesh leftFar = createMesh(kiln, rectangle(-1.0f, 0.0f, 0.6f, 0.6f));
    const Mesh near = createMesh(kiln, fullScreenTriangle(0.3f));
    const Mesh middle = createMesh(kiln, fullScreenTriangle(0.45f));
    const Mesh far = createMesh(kiln, fullScreenTriangle(0.6f));
    const Mesh farther = createMesh(kiln, fullScreenTriangle(0.8f));

    // Red at 0.3 on the left half, green at 0.6 everywhere without the test, then blue at 0.45: the left half still
    // has 0.3, so blue only lands on the right half.
    const Targets untested = createTargets(kiln);
    kiln.record(drawCall(program, leftNear, RED, untested, true));
    ProgramCall testOff = drawCall(program, far, GREEN, untested, false);
    testOff.drawState.depthTest = false;
    kiln.record(testOff);
    kiln.record(drawCall(program, middle, BLUE, untested, false));

    // The same with COMPARE_OP_ALWAYS instead: green writes 0.6 everywhere, so blue lands everywhere.
    const Targets always = createTargets(kiln);
    kiln.record(drawCall(program, leftNear, RED, always, true));
    ProgramCall alwaysPass = drawCall(program, far, GREEN, always, false);
    alwaysPass.drawState.depthCompare = COMPARE_OP_ALWAYS;
    kiln.record(alwaysPass);
    kiln.record(drawCall(program, middle, BLUE, always, false));

    // Red at 0.3 everywhere without writing depth, green at 0.6 on the left half, then blue at 0.8: green wrote 0.6
    // on the left, the right half still has the cleared 1.
    const Targets unwritten = createTargets(kiln);
    ProgramCall writeOff = drawCall(program, near, RED, unwritten, true);
    writeOff.drawState.depthWrite = false;
    kiln.record(writeOff);
    kiln.record(drawCall(program, leftFar, GREEN, unwritten, false));
    kiln.record(drawCall(program, farther, BLUE, unwritten, false));
    kiln.flush();

    std::vector<uint8_t> pixels = downloadPixels(kiln, untested.color, SIZE, SIZE);
    CHECK_EQ(wrongPixels(pixels, 0, SIZE / 2, GREEN_PIXEL), 0);
    CHECK_EQ(wrongPixels(pixels, SIZE / 2, SIZE, BLUE_PIXEL), 0);
    CHECK_EQ(wrongPixels(kiln, always.color, BLUE_PIXEL), 0);
    pixels = downloadPixels(kiln, unwritten.color, SIZE, SIZE);
    CHECK_EQ(wrongPixels(pixels, 0, SIZE / 2, GREEN_PIXEL), 0);
    CHECK_EQ(wrongPixels(pixels, SIZE / 2, SIZE, BLUE_PIXEL), 0);
}

// Depth bias moves a redraw of red's triangles in front of (green) or behind (red) them, on a flat triangle through
// its constant and on a sloped one through its slope, limited by its clamp. Every case draws into its own targets
// after all the red ones, so the bias of one case would carry over into the next if it wasn't set on every call.
TEST(draw_state_depth_bias)
{
    PixelKiln kiln;
    const uint64_t program = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
    const Mesh flat = createMesh(kiln, fullScreenTriangle(0.5f));
    const Mesh blocker = createMesh(kiln, fullScreenTriangle(0.49999f)); // about 170 D32 steps in front of flat
    const Mesh sloped = createMesh(kiln, rectangle(-1.0f, 1.0f, 0.25f, 0.75f)); // 1/128 deeper per pixel to the right

    struct Case {
        const Mesh *red;
        const Mesh *green;
        DrawState state;
        uint32_t expected;
    };
    const Case cases[] = {
        {&flat, &flat, {}, RED_PIXEL}, // the same depth fails LESS
        {&flat, &flat, {.depthBias = DepthBias{.constant = -1000.0f}}, GREEN_PIXEL},
        {&flat, &flat, {}, RED_PIXEL},
        {&flat, &flat, {.depthCompare = COMPARE_OP_LESS_OR_EQUAL, .depthBias = DepthBias{.constant = 1000.0f}},
         RED_PIXEL},
        {&flat, &flat, {.depthCompare = COMPARE_OP_LESS_OR_EQUAL}, GREEN_PIXEL},
        {&sloped, &sloped, {.depthBias = DepthBias{.slope = -1.0f}}, GREEN_PIXEL},
        {&sloped, &sloped, {}, RED_PIXEL},
        {&flat, &flat, {.depthBias = DepthBias{.slope = -1.0f}}, RED_PIXEL}, // no slope, no bias
        // Clamped to at least -1e-6 (about 17 steps), the bias no longer reaches in front of the blocker.
        {&blocker, &flat, {.depthBias = DepthBias{.constant = -1000.0f}}, GREEN_PIXEL},
        {&blocker, &flat, {.depthBias = DepthBias{.constant = -1000.0f, .clamp = -1e-6f}}, RED_PIXEL},
    };
    std::vector<Targets> targets;
    for (const Case &c : cases) {
        targets.push_back(createTargets(kiln));
        kiln.record(drawCall(program, *c.red, RED, targets.back(), true));
    }
    for (size_t i = 0; i < targets.size(); i++) {
        ProgramCall call = drawCall(program, *cases[i].green, GREEN, targets[i], false);
        call.drawState = cases[i].state;
        kiln.record(call);
    }
    kiln.flush();

    for (size_t i = 0; i < targets.size(); i++) {
        CHECK_EQ(wrongPixels(kiln, targets[i].color, cases[i].expected), 0);
    }
}
