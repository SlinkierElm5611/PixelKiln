//
// Created by Stefan Balta on 2026-10-02.
//

// Draw state chosen per call (ProgramCall::drawState, viewport, scissor): calls that leave it unset draw exactly as
// before draw state could be chosen, and state set on one call never reaches the next. Each test records all its calls
// and flushes once, so state one call left in the command buffer would show in the next.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "testFramework.h"
#include "testUtil.h"

static const uint32_t positionVertSpirv[] =
#include "position.vert.h"
;
static const uint32_t backgroundVertSpirv[] =
#include "background.vert.h"
;
static const uint32_t solidFragSpirv[] =
#include "solid.frag.h"
;
static const uint32_t storeSpirv[] =
#include "store.comp.h"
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
static RasterDrawProgram solidProgram(ImageFormat depthFormat = IMAGE_FORMAT_UNDEFINED)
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
static std::vector<float> fullScreenTriangle(float z = 0.5f)
{
    return {-1.0f, -1.0f, z, 1.0f, 3.0f, -1.0f, z, 1.0f, -1.0f, 3.0f, z, 1.0f};
}

// Clip space x0..x1, y0..y1 at depth z, as two triangles.
static std::vector<float> rectangle(float x0, float y0, float x1, float y1, float z = 0.5f)
{
    return {x0, y0, z, 1.0f, x1, y0, z, 1.0f, x0, y1, z, 1.0f, x0, y1, z, 1.0f, x1, y0, z, 1.0f, x1, y1, z, 1.0f};
}

// A SIZE x SIZE color target and, when depth is set, a D32 depth target.
struct Targets {
    uint64_t color;
    uint64_t depth;
};

static Targets createTargets(PixelKiln &kiln, bool depth = false)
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

static uint32_t pixel(PixelKiln &kiln, uint64_t image, uint32_t x, uint32_t y)
{
    return pixelAt(downloadPixels(kiln, image, SIZE, SIZE), SIZE, x, y);
}

// Two scenes - straight alpha blending without depth, and depth testing - each drawn three ways that must give the
// same pixels: with nothing set on the calls, with every DrawState field, the viewport and the scissor set to what the
// program and target already give, and with the program's new fields set to their defaults explicitly.
TEST(draw_state_defaults_unchanged)
{
    PixelKiln kiln;
    const Mesh full = createMesh(kiln, fullScreenTriangle(0.5f));
    const Mesh farHalf = createMesh(kiln, rectangle(-1.0f, -1.0f, 0.0f, 1.0f, 0.7f));
    const Mesh nearCorner = createMesh(kiln, rectangle(-0.5f, -0.5f, 0.5f, 0.5f, 0.3f));

    RasterDrawProgram blended = solidProgram();
    blended.blendEnable = true;
    RasterDrawProgram explicitBlended = blended;
    explicitBlended.frontFace = FRONT_FACE_COUNTER_CLOCKWISE;
    explicitBlended.depthCompare = COMPARE_OP_LESS;
    explicitBlended.depthBias = DepthBias{};
    explicitBlended.blendEquation = BLEND_EQUATION_ALPHA;
    explicitBlended.colorWriteMask = COLOR_COMPONENT_ALL;
    RasterDrawProgram depth = solidProgram(IMAGE_FORMAT_D32_FLOAT);
    RasterDrawProgram explicitDepth = depth;
    explicitDepth.frontFace = FRONT_FACE_COUNTER_CLOCKWISE;
    explicitDepth.depthCompare = COMPARE_OP_LESS;
    explicitDepth.depthBias = DepthBias{};
    explicitDepth.blendEquation = BLEND_EQUATION_ALPHA;
    explicitDepth.colorWriteMask = COLOR_COMPONENT_ALL;
    const uint64_t programs[2][2] = {{kiln.loadRasterDrawProgram(blended), kiln.loadRasterDrawProgram(explicitBlended)},
                                     {kiln.loadRasterDrawProgram(depth), kiln.loadRasterDrawProgram(explicitDepth)}};

    auto spelledOut = [](ProgramCall call, bool blendEnable) {
        call.drawState = {PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, CULL_MODE_NONE, FRONT_FACE_COUNTER_CLOCKWISE, true, true,
                          COMPARE_OP_LESS, DepthBias{}, blendEnable, BLEND_EQUATION_ALPHA, COLOR_COMPONENT_ALL, false};
        call.viewport = Viewport{0.0f, 0.0f, float(SIZE), float(SIZE), 0.0f, 1.0f};
        call.scissor = Scissor{0, 0, SIZE, SIZE};
        call.blendConstant[0] = 0.5f; // unused by the ALPHA equation
        return call;
    };
    const float halfRed[4] = {1.0f, 0.0f, 0.0f, 0.5f};
    const float quarterGreen[4] = {0.0f, 1.0f, 0.0f, 0.25f};
    std::vector<uint64_t> images[2];
    for (int scene = 0; scene < 2; scene++) {
        for (int way = 0; way < 3; way++) {
            const uint64_t program = programs[scene][way == 2 ? 1 : 0];
            const Targets targets = createTargets(kiln, scene == 1);
            images[scene].push_back(targets.color);
            std::vector<ProgramCall> calls;
            if (scene == 0) {
                ProgramCall first = drawCall(program, full, halfRed, targets, true);
                first.colorTargets[0].clearColor[2] = 1.0f; // over blue
                calls = {first, drawCall(program, nearCorner, quarterGreen, targets, false)};
            } else {
                calls = {drawCall(program, full, RED, targets, true), drawCall(program, farHalf, GREEN, targets, false),
                         drawCall(program, nearCorner, BLUE, targets, false)};
            }
            for (const ProgramCall &call : calls) {
                kiln.record(way == 1 ? spelledOut(call, scene == 0) : call);
            }
        }
    }
    kiln.flush();

    for (int scene = 0; scene < 2; scene++) {
        const std::vector<uint8_t> reference = downloadPixels(kiln, images[scene][0], SIZE, SIZE);
        for (int way = 1; way < 3; way++) {
            CHECK(downloadPixels(kiln, images[scene][way], SIZE, SIZE) == reference);
        }
    }
    // And what that is: (1, 0, 0, 0.5) over blue, then (0, 1, 0, 0.25) over that in the middle; red in front of the
    // green behind it, blue in front of both in the middle.
    const std::vector<uint8_t> blendedPixels = downloadPixels(kiln, images[0][0], SIZE, SIZE);
    CHECK(nearRgba(pixelAt(blendedPixels, SIZE, 4, 4), packRgba(128, 0, 128, 255)));
    CHECK(nearRgba(pixelAt(blendedPixels, SIZE, 32, 32), packRgba(96, 64, 96, 255)));
    const std::vector<uint8_t> depthPixels = downloadPixels(kiln, images[1][0], SIZE, SIZE);
    CHECK_EQ(pixelAt(depthPixels, SIZE, 4, 4), RED_PIXEL);
    CHECK_EQ(pixelAt(depthPixels, SIZE, 32, 32), BLUE_PIXEL);
}

// Which faces are culled: the full screen triangle is clockwise, so back facing under the default counter-clockwise
// front face. A negative viewport height mirrors it, which turns it front facing. The program culls back faces, the
// calls that leave cullMode and frontFace unset cull it again.
TEST(draw_state_cull_front_face)
{
    PixelKiln kiln;
    RasterDrawProgram cullBack = solidProgram();
    cullBack.cullMode = CULL_MODE_BACK;
    const uint64_t program = kiln.loadRasterDrawProgram(cullBack);
    const Mesh full = createMesh(kiln, fullScreenTriangle());

    struct Case {
        DrawState state;
        bool flip;
        bool drawn;
    };
    const Case cases[] = {
        {{}, false, false},
        {{.cullMode = CULL_MODE_NONE}, false, true},
        {{.cullMode = CULL_MODE_FRONT}, false, true},
        {{.frontFace = FRONT_FACE_CLOCKWISE}, false, true},
        {{.cullMode = CULL_MODE_FRONT, .frontFace = FRONT_FACE_CLOCKWISE}, false, false},
        {{}, true, true},
        {{.frontFace = FRONT_FACE_CLOCKWISE}, true, false},
        {{}, false, false},
    };
    std::vector<uint64_t> images;
    for (const Case &c : cases) {
        const Targets targets = createTargets(kiln);
        images.push_back(targets.color);
        ProgramCall call = drawCall(program, full, WHITE, targets, true);
        call.drawState = c.state;
        if (c.flip) {
            call.viewport = Viewport{0.0f, float(SIZE), float(SIZE), -float(SIZE)};
        }
        kiln.record(call);
    }
    kiln.flush();
    for (size_t i = 0; i < images.size(); i++) {
        CHECK_EQ(pixel(kiln, images[i], 32, 32), cases[i].drawn ? WHITE_PIXEL : BLACK_PIXEL);
    }
}

// A call switches between list and strip. Four vertices of a strip are a quad, as a list only its first triangle (the
// top left half).
TEST(draw_state_topology)
{
    PixelKiln kiln;
    const uint64_t list = kiln.loadRasterDrawProgram(solidProgram());
    RasterDrawProgram stripProgram = solidProgram();
    stripProgram.topology = PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    const uint64_t strip = kiln.loadRasterDrawProgram(stripProgram);
    const Mesh quad = createMesh(kiln, {-1.0f, -1.0f, 0.5f, 1.0f, 1.0f, -1.0f, 0.5f, 1.0f,
                                        -1.0f, 1.0f, 0.5f, 1.0f, 1.0f, 1.0f, 0.5f, 1.0f});

    struct Case {
        uint64_t program;
        DrawState state;
        bool quad;
    };
    const Case cases[] = {
        {list, {}, false},
        {list, {.topology = PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP}, true},
        {list, {}, false},
        {strip, {}, true},
        {strip, {.topology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST}, false},
        {strip, {}, true},
    };
    std::vector<uint64_t> images;
    for (const Case &c : cases) {
        const Targets targets = createTargets(kiln);
        images.push_back(targets.color);
        ProgramCall call = drawCall(c.program, quad, WHITE, targets, true);
        call.drawState = c.state;
        kiln.record(call);
    }
    kiln.flush();
    for (size_t i = 0; i < images.size(); i++) {
        const std::vector<uint8_t> pixels = downloadPixels(kiln, images[i], SIZE, SIZE);
        CHECK_EQ(pixelAt(pixels, SIZE, 4, 4), WHITE_PIXEL);
        CHECK_EQ(pixelAt(pixels, SIZE, 60, 60), cases[i].quad ? WHITE_PIXEL : BLACK_PIXEL);
    }
}

// Where a draw lands: part of the target, partly outside of it, mirrored, and its depth range (also reversed).
TEST(draw_state_viewport)
{
    PixelKiln kiln;
    const uint64_t program = kiln.loadRasterDrawProgram(solidProgram());
    const Mesh full = createMesh(kiln, fullScreenTriangle());
    const Mesh topHalf = createMesh(kiln, rectangle(-1.0f, -1.0f, 1.0f, 0.0f));
    const float size = float(SIZE);
    const float half = size / 2;

    struct Case {
        const Mesh* mesh;
        std::optional<Viewport> viewport;
        uint32_t drawn[4]; // pixels (16, 16), (48, 16), (16, 48), (48, 48): 1 drawn
    };
    const Case cases[] = {
        {&full, Viewport{0.0f, 0.0f, half, half}, {1, 0, 0, 0}},
        {&full, Viewport{half, half, half, half}, {0, 0, 0, 1}},
        {&full, Viewport{-half, 0.0f, size, size}, {1, 0, 1, 0}}, // its left half is outside the target
        {&full, std::nullopt, {1, 1, 1, 1}},
        {&topHalf, std::nullopt, {1, 1, 0, 0}},
        {&topHalf, Viewport{0.0f, size, size, -size}, {0, 0, 1, 1}}, // +y up
        {&topHalf, std::nullopt, {1, 1, 0, 0}},
    };
    std::vector<uint64_t> images;
    for (const Case &c : cases) {
        const Targets targets = createTargets(kiln);
        images.push_back(targets.color);
        ProgramCall call = drawCall(program, *c.mesh, WHITE, targets, true);
        call.viewport = c.viewport;
        kiln.record(call);
    }

    // Depth range: background.vert's depth 0.9 fails LESS against 0.5, mapped into 0..0.5 (0.45) it passes.
    RasterDrawProgram background = solidProgram(IMAGE_FORMAT_D32_FLOAT);
    background.vertexShader = shaderFrom(backgroundVertSpirv);
    background.vertexLayout = {};
    const uint64_t backgroundProgram = kiln.loadRasterDrawProgram(background);
    const Targets unmapped = createTargets(kiln, true);
    const Targets mapped = createTargets(kiln, true);
    ProgramCall backgroundCall = drawCall(backgroundProgram, {0, 3}, WHITE, unmapped, true, 0.5f);
    backgroundCall.vertexBuffers = {};
    kiln.record(backgroundCall);
    backgroundCall.colorTargets[0].image = mapped.color;
    backgroundCall.depthTarget.image = mapped.depth;
    backgroundCall.viewport = Viewport{0.0f, 0.0f, size, size, 0.0f, 0.5f};
    kiln.record(backgroundCall);

    // Reversed depth (maxDepth < minDepth, cleared to 0, GREATER): far green, then near red, then far blue. Red stays in
    // front. With the usual depth range and GREATER, the far draws win instead.
    const uint64_t depthProgram = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
    const Mesh near = createMesh(kiln, fullScreenTriangle(0.1f));
    const Mesh far = createMesh(kiln, fullScreenTriangle(0.9f));
    const Targets reversed = createTargets(kiln, true);
    const Targets usual = createTargets(kiln, true);
    for (const Targets &targets : {reversed, usual}) {
        const struct {
            const Mesh* mesh;
            const float (*color)[4];
        } draws[] = {{&far, &GREEN}, {&near, &RED}, {&far, &BLUE}};
        for (int i = 0; i < 3; i++) {
            ProgramCall call = drawCall(depthProgram, *draws[i].mesh, *draws[i].color, targets, i == 0, 0.0f);
            call.drawState.depthCompare = COMPARE_OP_GREATER;
            if (targets.color == reversed.color) {
                call.viewport = Viewport{0.0f, 0.0f, size, size, 1.0f, 0.0f};
            }
            kiln.record(call);
        }
    }
    kiln.flush();

    const uint32_t points[4][2] = {{16, 16}, {48, 16}, {16, 48}, {48, 48}};
    for (size_t i = 0; i < images.size(); i++) {
        const std::vector<uint8_t> pixels = downloadPixels(kiln, images[i], SIZE, SIZE);
        for (int p = 0; p < 4; p++) {
            const uint32_t expected = cases[i].drawn[p] ? WHITE_PIXEL : BLACK_PIXEL;
            if (pixelAt(pixels, SIZE, points[p][0], points[p][1]) != expected) {
                reportFailure(__FILE__, __LINE__, "case " + std::to_string(i) + ", point " + std::to_string(p));
            }
        }
    }
    CHECK_EQ(pixel(kiln, unmapped.color, 32, 32), BLACK_PIXEL);
    CHECK_EQ(pixel(kiln, mapped.color, 32, 32), WHITE_PIXEL);
    CHECK_EQ(pixel(kiln, reversed.color, 32, 32), RED_PIXEL);
    CHECK_EQ(pixel(kiln, usual.color, 32, 32), GREEN_PIXEL);
}

// Only the pixels inside the scissor change, none for an empty one; clearing still covers the whole target.
TEST(draw_state_scissor)
{
    PixelKiln kiln;
    const uint64_t program = kiln.loadRasterDrawProgram(solidProgram());
    const Mesh full = createMesh(kiln, fullScreenTriangle());

    const Targets rightHalf = createTargets(kiln);
    ProgramCall call = drawCall(program, full, WHITE, rightHalf, true);
    call.scissor = Scissor{SIZE / 2, 0, SIZE / 2, SIZE};
    kiln.record(call);
    const Targets empty = createTargets(kiln);
    call = drawCall(program, full, WHITE, empty, true);
    call.scissor = Scissor{0, 0, 0, 0};
    kiln.record(call);
    const Targets whole = createTargets(kiln);
    kiln.record(drawCall(program, full, WHITE, whole, true));

    // Filled red, then cleared to blue by a call drawing white inside a small scissor.
    const Targets cleared = createTargets(kiln);
    kiln.record(drawCall(program, full, RED, cleared, true));
    call = drawCall(program, full, WHITE, cleared, true);
    call.colorTargets[0].clearColor[2] = 1.0f;
    call.scissor = Scissor{16, 16, 16, 16};
    kiln.record(call);
    kiln.flush();

    std::vector<uint8_t> pixels = downloadPixels(kiln, rightHalf.color, SIZE, SIZE);
    CHECK_EQ(pixelAt(pixels, SIZE, 16, 32), BLACK_PIXEL);
    CHECK_EQ(pixelAt(pixels, SIZE, 48, 32), WHITE_PIXEL);
    pixels = downloadPixels(kiln, empty.color, SIZE, SIZE);
    CHECK_EQ(pixelAt(pixels, SIZE, 16, 32), BLACK_PIXEL);
    CHECK_EQ(pixelAt(pixels, SIZE, 48, 32), BLACK_PIXEL);
    pixels = downloadPixels(kiln, whole.color, SIZE, SIZE);
    CHECK_EQ(pixelAt(pixels, SIZE, 16, 32), WHITE_PIXEL);
    pixels = downloadPixels(kiln, cleared.color, SIZE, SIZE);
    CHECK_EQ(pixelAt(pixels, SIZE, 24, 24), WHITE_PIXEL);
    CHECK_EQ(pixelAt(pixels, SIZE, 4, 4), BLUE_PIXEL);
}

// Records the no-override scene: depth tested red, green and blue draws, and a draw with the program's straight alpha
// blending, into `depthTargets` and `blendTarget`.
static void recordPlainScene(PixelKiln &kiln, uint64_t depthProgram, uint64_t blendProgram,
                             const Targets &depthTargets, const Targets &blendTarget, const Mesh &full,
                             const Mesh &farHalf, const Mesh &nearCorner)
{
    kiln.record(drawCall(depthProgram, full, RED, depthTargets, true));
    kiln.record(drawCall(depthProgram, farHalf, GREEN, depthTargets, false));
    kiln.record(drawCall(depthProgram, nearCorner, BLUE, depthTargets, false));
    const float halfRed[4] = {1.0f, 0.0f, 0.0f, 0.5f};
    ProgramCall blended = drawCall(blendProgram, full, halfRed, blendTarget, true);
    blended.colorTargets[0].clearColor[2] = 1.0f;
    kiln.record(blended);
}

// One batch: calls setting every kind of draw state (on a depth program and a program without depth, with a compute
// call between them), then calls setting nothing. Those must draw exactly like the same calls in a kiln that never
// set any draw state.
TEST(draw_state_does_not_leak)
{
    std::vector<uint8_t> references[2];
    {
        PixelKiln kiln;
        RasterDrawProgram blended = solidProgram();
        blended.blendEnable = true;
        const uint64_t depthProgram = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
        const uint64_t blendProgram = kiln.loadRasterDrawProgram(blended);
        const Mesh full = createMesh(kiln, fullScreenTriangle(0.5f));
        const Mesh farHalf = createMesh(kiln, rectangle(-1.0f, -1.0f, 0.0f, 1.0f, 0.7f));
        const Mesh nearCorner = createMesh(kiln, rectangle(-0.5f, -0.5f, 0.5f, 0.5f, 0.3f));
        const Targets depthTargets = createTargets(kiln, true);
        const Targets blendTarget = createTargets(kiln);
        recordPlainScene(kiln, depthProgram, blendProgram, depthTargets, blendTarget, full, farHalf, nearCorner);
        kiln.flush();
        references[0] = downloadPixels(kiln, depthTargets.color, SIZE, SIZE);
        references[1] = downloadPixels(kiln, blendTarget.color, SIZE, SIZE);
    }

    PixelKiln kiln;
    RasterDrawProgram blended = solidProgram();
    blended.blendEnable = true;
    const uint64_t depthProgram = kiln.loadRasterDrawProgram(solidProgram(IMAGE_FORMAT_D32_FLOAT));
    const uint64_t blendProgram = kiln.loadRasterDrawProgram(blended);
    const uint64_t store = kiln.loadComputeProgram({shaderFrom(storeSpirv),
                                                    {UNIFORM_BINDING_TYPE_BUFFER, UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
    const Mesh full = createMesh(kiln, fullScreenTriangle(0.5f));
    const Mesh farHalf = createMesh(kiln, rectangle(-1.0f, -1.0f, 0.0f, 1.0f, 0.7f));
    const Mesh nearCorner = createMesh(kiln, rectangle(-0.5f, -0.5f, 0.5f, 0.5f, 0.3f));
    // Counter-clockwise, so front facing under the default front face and back facing under FRONT_FACE_CLOCKWISE.
    const Mesh counterClockwise = createMesh(kiln, {-1.0f, -1.0f, 0.5f, 1.0f, -1.0f, 3.0f, 0.5f, 1.0f,
                                                    3.0f, -1.0f, 0.5f, 1.0f});
    const uint64_t output = kiln.createBuffer(16);

    const Targets scratch = createTargets(kiln, true);
    ProgramCall everything = drawCall(depthProgram, counterClockwise, GREEN, scratch, true, 0.0f);
    everything.drawState = {PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, CULL_MODE_FRONT, FRONT_FACE_CLOCKWISE, true, false,
                            COMPARE_OP_GREATER, DepthBias{-4.0f, -1.0f, 0.0f}, true, BLEND_EQUATION_ADDITIVE,
                            COLOR_COMPONENT_R, false};
    everything.viewport = Viewport{0.0f, 0.0f, 32.0f, 64.0f, 0.25f, 0.75f};
    everything.scissor = Scissor{0, 0, 16, 64};
    everything.blendConstant[0] = 1.0f;
    kiln.record(everything);
    const Targets scratchColor = createTargets(kiln);
    ProgramCall depthless = drawCall(blendProgram, full, RED, scratchColor, true);
    depthless.drawState = {.cullMode = CULL_MODE_BACK, .blendEquation = BlendEquation{BLEND_FACTOR_ONE, BLEND_FACTOR_ONE,
                           BLEND_OP_MIN, BLEND_FACTOR_ONE, BLEND_FACTOR_ONE, BLEND_OP_MAX},
                           .colorWriteMask = COLOR_COMPONENT_G | COLOR_COMPONENT_A};
    depthless.viewport = Viewport{0.0f, float(SIZE), float(SIZE), -float(SIZE)};
    depthless.scissor = Scissor{8, 8, 8, 8};
    kiln.record(depthless);
    const uint32_t params[2] = {2, 42};
    ProgramCall compute{};
    compute.type = PROGRAM_TYPE_COMPUTE;
    compute.program = store;
    compute.bindings = {{.data = params, .size = sizeof(params)}, {.resource = output}};
    kiln.record(compute);

    const Targets depthTargets = createTargets(kiln, true);
    const Targets blendTarget = createTargets(kiln);
    recordPlainScene(kiln, depthProgram, blendProgram, depthTargets, blendTarget, full, farHalf, nearCorner);
    kiln.flush();

    CHECK(downloadPixels(kiln, depthTargets.color, SIZE, SIZE) == references[0]);
    CHECK(downloadPixels(kiln, blendTarget.color, SIZE, SIZE) == references[1]);
    CHECK_EQ(download<uint32_t>(kiln, output, 4)[2], 42u);
    // The scene itself: red with the green behind it hidden, blue in front in the middle; red at half alpha over blue.
    CHECK_EQ(pixelAt(references[0], SIZE, 4, 4), RED_PIXEL);
    CHECK_EQ(pixelAt(references[0], SIZE, 32, 32), BLUE_PIXEL);
    CHECK(nearRgba(pixelAt(references[1], SIZE, 32, 32), packRgba(128, 0, 128, 255)));
}
