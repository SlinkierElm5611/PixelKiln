//
// Created by Stefan Balta on 2026-10-02.
//

// Blend equations, blend constants and color write masks chosen per call, and set on programs. Each test records all
// its calls and flushes once, so state one call left in the command buffer would show in the next.

#include <cstdint>
#include <string>
#include <vector>

#include "testFramework.h"
#include "testUtil.h"

static const uint32_t positionVertSpirv[] =
#include "position.vert.h"
;
static const uint32_t solidFragSpirv[] =
#include "solid.frag.h"
;

static const uint32_t SIZE = 16;

// position.vert + solid.frag: vec4 positions from vertex buffer 0, color from uniform binding 0, one RGBA8 target.
static RasterDrawProgram solidProgram()
{
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{4 * sizeof(float)}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    return program;
}

static uint64_t fullScreenTriangle(PixelKiln &kiln)
{
    const float positions[] = {-1.0f, -1.0f, 0.0f, 1.0f, 3.0f, -1.0f, 0.0f, 1.0f, -1.0f, 3.0f, 0.0f, 1.0f};
    uint64_t buffer = kiln.createBuffer(sizeof(positions));
    kiln.uploadBuffer(buffer, positions, sizeof(positions));
    return buffer;
}

// One full screen draw of `src` into a new SIZE x SIZE target cleared to `dst` (all values in 0..1).
struct Case {
    float src[4];
    float dst[4];
    DrawState state;
    float blendConstant[4];
    uint32_t expected;
};

// Records every case (with `program`) and flushes once, then checks each target.
static void drawCases(PixelKiln &kiln, uint64_t program, const std::vector<Case> &cases)
{
    uint64_t triangle = fullScreenTriangle(kiln);
    std::vector<uint64_t> targets;
    for (const Case &c : cases) {
        targets.push_back(kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET}));
        ProgramCall call{};
        call.type = PROGRAM_TYPE_RASTER_DRAW;
        call.program = program;
        call.bindings = {{.data = c.src, .size = sizeof(c.src)}};
        call.colorTargets = {{targets.back(), true, {c.dst[0], c.dst[1], c.dst[2], c.dst[3]}}};
        call.vertexBuffers = {triangle};
        call.vertexCount = 3;
        call.drawState = c.state;
        for (int i = 0; i < 4; i++) {
            call.blendConstant[i] = c.blendConstant[i];
        }
        kiln.record(call);
    }
    kiln.flush();
    for (size_t i = 0; i < cases.size(); i++) {
        const uint32_t actual = pixelAt(downloadPixels(kiln, targets[i], SIZE, SIZE), SIZE, SIZE / 2, SIZE / 2);
        if (!nearRgba(actual, cases[i].expected)) {
            reportFailure(__FILE__, __LINE__, "case " + std::to_string(i) + ": got " + std::to_string(actual) +
                                                  ", expected " + std::to_string(cases[i].expected));
        }
    }
}

// Every blend op, the presets, constant and saturate factors and separate alpha, on a program without blending. A
// blend equation alone doesn't turn blending on, and the call after the others draws like the program again.
TEST(draw_state_blend_equations)
{
    PixelKiln kiln;
    uint64_t program = kiln.loadRasterDrawProgram(solidProgram());
    const BlendEquation reverseSubtract{BLEND_FACTOR_ONE, BLEND_FACTOR_ONE, BLEND_OP_REVERSE_SUBTRACT,
                                        BLEND_FACTOR_ZERO, BLEND_FACTOR_ONE, BLEND_OP_ADD};
    const BlendEquation subtract{BLEND_FACTOR_ONE, BLEND_FACTOR_ONE, BLEND_OP_SUBTRACT,
                                 BLEND_FACTOR_ZERO, BLEND_FACTOR_ONE, BLEND_OP_ADD};
    // The factors are ignored by MIN and MAX.
    const BlendEquation min{BLEND_FACTOR_ZERO, BLEND_FACTOR_ZERO, BLEND_OP_MIN,
                            BLEND_FACTOR_ZERO, BLEND_FACTOR_ZERO, BLEND_OP_MIN};
    const BlendEquation max{BLEND_FACTOR_ZERO, BLEND_FACTOR_ZERO, BLEND_OP_MAX,
                            BLEND_FACTOR_ZERO, BLEND_FACTOR_ZERO, BLEND_OP_MAX};
    const BlendEquation constantMix{BLEND_FACTOR_CONSTANT, BLEND_FACTOR_ONE_MINUS_CONSTANT, BLEND_OP_ADD,
                                    BLEND_FACTOR_ONE, BLEND_FACTOR_ZERO, BLEND_OP_ADD};
    const BlendEquation constantColor{BLEND_FACTOR_CONSTANT, BLEND_FACTOR_ZERO, BLEND_OP_ADD,
                                      BLEND_FACTOR_ONE, BLEND_FACTOR_ZERO, BLEND_OP_ADD};
    const BlendEquation constantAlpha{BLEND_FACTOR_ONE, BLEND_FACTOR_ZERO, BLEND_OP_ADD,
                                      BLEND_FACTOR_CONSTANT, BLEND_FACTOR_ZERO, BLEND_OP_ADD};
    const BlendEquation saturate{BLEND_FACTOR_SRC_ALPHA_SATURATE, BLEND_FACTOR_ZERO, BLEND_OP_ADD,
                                 BLEND_FACTOR_ONE, BLEND_FACTOR_ZERO, BLEND_OP_ADD};
    const BlendEquation separateAlpha{BLEND_FACTOR_ONE, BLEND_FACTOR_ZERO, BLEND_OP_ADD,
                                      BLEND_FACTOR_ZERO, BLEND_FACTOR_ONE, BLEND_OP_ADD};
    auto blend = [](const BlendEquation &equation) {
        return DrawState{.blendEnable = true, .blendEquation = equation};
    };
    const std::vector<Case> cases = {
        // The default equation, straight alpha over: what blendEnable always did.
        {{1.0f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, {.blendEnable = true}, {}, packRgba(128, 0, 128, 255)},
        {{1.0f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, blend(BLEND_EQUATION_ALPHA), {}, packRgba(128, 0, 128, 255)},
        {{0.25f, 0.5f, 0.0f, 0.5f}, {0.5f, 0.25f, 0.25f, 0.5f}, blend(BLEND_EQUATION_ADDITIVE), {},
         packRgba(192, 191, 64, 255)},
        {{0.25f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, blend(BLEND_EQUATION_PREMULTIPLIED_ALPHA), {},
         packRgba(64, 0, 128, 255)},
        {{0.5f, 0.5f, 1.0f, 1.0f}, {1.0f, 0.5f, 0.5f, 1.0f}, blend(BLEND_EQUATION_MULTIPLY), {},
         packRgba(128, 64, 128, 255)},
        {{0.25f, 0.25f, 0.5f, 1.0f}, {0.75f, 0.5f, 0.25f, 1.0f}, blend(reverseSubtract), {}, packRgba(128, 64, 0, 255)},
        {{0.75f, 0.5f, 0.25f, 1.0f}, {0.25f, 0.5f, 0.5f, 1.0f}, blend(subtract), {}, packRgba(128, 0, 0, 255)},
        {{0.25f, 0.75f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f, 1.0f}, blend(min), {}, packRgba(64, 128, 128, 128)},
        {{0.25f, 0.75f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f, 1.0f}, blend(max), {}, packRgba(128, 191, 128, 255)},
        // The constant's rgb scales the color, its alpha scales alpha.
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, blend(constantMix), {0.25f, 0.25f, 0.25f, 0.25f},
         packRgba(64, 64, 64, 255)},
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, blend(constantColor), {1.0f, 0.5f, 0.25f, 0.0f},
         packRgba(255, 128, 64, 255)},
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, blend(constantAlpha), {0.0f, 0.0f, 0.0f, 0.5f},
         packRgba(255, 255, 255, 128)},
        // min(src alpha 0.75, 1 - dst alpha 0.5) for the color, 1 for alpha.
        {{1.0f, 1.0f, 1.0f, 0.75f}, {0.0f, 0.0f, 0.0f, 0.5f}, blend(saturate), {}, packRgba(127, 127, 127, 191)},
        {{1.0f, 0.0f, 0.0f, 0.25f}, {0.0f, 0.0f, 1.0f, 0.75f}, blend(separateAlpha), {}, packRgba(255, 0, 0, 191)},
        // An equation without blendEnable, and then nothing set: the program's no blending.
        {{1.0f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, {.blendEquation = BLEND_EQUATION_ADDITIVE}, {},
         packRgba(255, 0, 0, 128)},
        {{1.0f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, {}, {}, packRgba(255, 0, 0, 128)},
    };
    drawCases(kiln, program, cases);

    // A program blending additively by default: its calls blend that way unless they turn blending off or choose
    // another equation.
    RasterDrawProgram additive = solidProgram();
    additive.blendEnable = true;
    additive.blendEquation = BLEND_EQUATION_ADDITIVE;
    uint64_t additiveProgram = kiln.loadRasterDrawProgram(additive);
    const std::vector<Case> additiveCases = {
        {{0.25f, 0.5f, 0.0f, 0.5f}, {0.5f, 0.25f, 0.25f, 0.5f}, {}, {}, packRgba(192, 191, 64, 255)},
        {{0.25f, 0.5f, 0.0f, 0.5f}, {0.5f, 0.25f, 0.25f, 0.5f}, {.blendEnable = false}, {}, packRgba(64, 128, 0, 128)},
        {{0.25f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, {.blendEquation = BLEND_EQUATION_PREMULTIPLIED_ALPHA}, {},
         packRgba(64, 0, 128, 255)},
        {{0.25f, 0.5f, 0.0f, 0.5f}, {0.5f, 0.25f, 0.25f, 0.5f}, {}, {}, packRgba(192, 191, 64, 255)},
    };
    drawCases(kiln, additiveProgram, additiveCases);
}

// The channels a draw writes, with and without blending. Clearing a target writes every channel whatever the mask.
TEST(draw_state_color_write_mask)
{
    PixelKiln kiln;
    uint64_t program = kiln.loadRasterDrawProgram(solidProgram());
    auto mask = [](ColorComponentFlags channels) { return DrawState{.colorWriteMask = channels}; };
    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    const std::vector<Case> cases = {
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, mask(COLOR_COMPONENT_R | COLOR_COMPONENT_A), {},
         packRgba(255, 0, 255, 255)},
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, mask(0), {}, packRgba(0, 0, 255, 255)},
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, mask(COLOR_COMPONENT_G | COLOR_COMPONENT_B), {},
         packRgba(0, 255, 255, 255)},
        {{1.0f, 1.0f, 1.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}, mask(COLOR_COMPONENT_A), {}, packRgba(0, 0, 255, 128)},
        {{0.5f, 0.5f, 0.5f, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f},
         {.blendEnable = true, .blendEquation = BLEND_EQUATION_ADDITIVE, .colorWriteMask = COLOR_COMPONENT_G}, {},
         packRgba(0, 128, 255, 255)},
        {{1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, {}, {}, packRgba(255, 255, 255, 255)},
    };
    drawCases(kiln, program, cases);

    // Cleared to white with nothing written, then cleared to blue with nothing written: both clears land.
    uint64_t triangle = fullScreenTriangle(kiln);
    uint64_t target = kiln.createImage({SIZE, SIZE, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = program;
    call.bindings = {{.data = white, .size = sizeof(white)}};
    call.vertexBuffers = {triangle};
    call.vertexCount = 3;
    call.drawState.colorWriteMask = 0;
    call.colorTargets = {{target, true, {1.0f, 1.0f, 1.0f, 1.0f}}};
    kiln.call(call);
    CHECK_EQ(pixelAt(downloadPixels(kiln, target, SIZE, SIZE), SIZE, 8, 8), packRgba(255, 255, 255, 255));
    call.colorTargets = {{target, true, {blue[0], blue[1], blue[2], blue[3]}}};
    kiln.call(call);
    CHECK_EQ(pixelAt(downloadPixels(kiln, target, SIZE, SIZE), SIZE, 8, 8), packRgba(0, 0, 255, 255));
}
