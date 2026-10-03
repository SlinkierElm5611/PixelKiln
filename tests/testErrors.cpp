//
// Created by Stefan Balta on 2026-09-21.
//

// Misuse throws std::invalid_argument before any GPU work is recorded, and the kiln keeps working afterwards.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "testFramework.h"
#include "testUtil.h"

static const uint32_t storeSpirv[] =
#include "store.comp.h"
;
static const uint32_t positionVertSpirv[] =
#include "position.vert.h"
;
static const uint32_t solidFragSpirv[] =
#include "solid.frag.h"
;
static const uint32_t readbackSpirv[] =
#include "readback.comp.h"
;
static const uint32_t pushConstantSpirv[] =
#include "pushConstant.comp.h"
;
static const uint32_t uintValueFragSpirv[] =
#include "uintValue.frag.h"
;

TEST(errors_resources)
{
    PixelKiln kiln;
    uint64_t buffer = kiln.createBuffer(64);
    uint32_t data[32] = {};
    CHECK_THROWS_INVALID(kiln.createBuffer(0));
    CHECK_THROWS_INVALID(kiln.uploadBuffer(buffer, data, 128));
    CHECK_THROWS_INVALID(kiln.uploadBuffer(buffer, data, 8, 60));
    CHECK_THROWS_INVALID(kiln.uploadBuffer(buffer, nullptr, 8));
    CHECK_THROWS_INVALID(kiln.uploadBuffer(buffer, data, 0));
    CHECK_THROWS_INVALID(kiln.downloadBuffer(buffer, data, 8, UINT64_MAX));
    CHECK_THROWS_INVALID(kiln.uploadBuffer(12345, data, 8));
    CHECK_THROWS_INVALID(kiln.destroyBuffer(12345));

    CHECK_THROWS_INVALID(kiln.createImage({0, 4, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED}));
    CHECK_THROWS_INVALID(kiln.createImage({4, 4, IMAGE_FORMAT_UNDEFINED, IMAGE_USAGE_SAMPLED}));
    CHECK_THROWS_INVALID(kiln.createImage({4, 4, static_cast<ImageFormat>(99), IMAGE_USAGE_SAMPLED}));
    CHECK_THROWS_INVALID(kiln.createImage({4, 4, IMAGE_FORMAT_RGBA8_UNORM, 0}));
    CHECK_THROWS_INVALID(kiln.createImage({4, 4, IMAGE_FORMAT_RGBA8_UNORM, 1u << 10}));
    CHECK_THROWS_INVALID(kiln.createImage({4, 4, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_COLOR_TARGET}));
    CHECK_THROWS_INVALID(kiln.createImage({4, 4, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_DEPTH_TARGET}));
    CHECK_THROWS_INVALID(kiln.createImage({1u << 30, 4, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED}));

    uint64_t image = kiln.createImage({4, 4, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    uint64_t depth = kiln.createImage({4, 4, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});
    std::vector<uint8_t> pixels(64);
    CHECK_THROWS_INVALID(kiln.uploadImage(image, pixels.data(), 63));
    CHECK_THROWS_INVALID(kiln.uploadImage(image, nullptr, 64));
    CHECK_THROWS_INVALID(kiln.downloadImage(image, pixels.data(), 65));
    CHECK_THROWS_INVALID(kiln.uploadImage(depth, pixels.data(), 64));
    CHECK_THROWS_INVALID(kiln.downloadImage(depth, pixels.data(), 64));
    // Handles of one kind are never valid as another.
    CHECK_THROWS_INVALID(kiln.destroyBuffer(image));
    CHECK_THROWS_INVALID(kiln.destroyImage(buffer));

    CHECK_THROWS_INVALID(kiln.wait(1u << 30));

    // Still works.
    const uint32_t values[4] = {1, 2, 3, 4};
    kiln.uploadBuffer(buffer, values, sizeof(values));
    std::vector<uint32_t> result = download<uint32_t>(kiln, buffer, 4);
    CHECK_EQ(result[3], 4u);
    kiln.destroyBuffer(buffer);
    CHECK_THROWS_INVALID(kiln.destroyBuffer(buffer));
}

TEST(errors_programs)
{
    PixelKiln kiln;
    CHECK_THROWS_INVALID(kiln.loadComputeProgram({{storeSpirv, 3}, {}}));
    CHECK_THROWS_INVALID(kiln.loadComputeProgram({{nullptr, 64}, {}}));
    CHECK_THROWS_INVALID(kiln.loadComputeProgram({shaderFrom(storeSpirv), {static_cast<UniformBindingType>(77)}}));
    CHECK_THROWS_INVALID(kiln.unloadProgram(4242));

    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{16}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program)); // no targets

    program.colorFormats = {IMAGE_FORMAT_D32_FLOAT};
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    program.depthFormat = IMAGE_FORMAT_RGBA8_UNORM;
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.depthFormat = IMAGE_FORMAT_UNDEFINED;
    program.vertexLayout.attributes = {{0, 3, VERTEX_FORMAT_FLOAT4, 0}};
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.vertexLayout.attributes = {{0, 0, static_cast<VertexFormat>(99), 0}};
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.topology = static_cast<PrimitiveTopology>(42);
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.topology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    program.cullMode = static_cast<CullMode>(42);
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.cullMode = CULL_MODE_BACK;
    // The rest of the draw state too, also where it's unused: no depth target, blending off.
    program.frontFace = static_cast<FrontFace>(42);
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.frontFace = FRONT_FACE_CLOCKWISE;
    program.depthCompare = static_cast<CompareOp>(42);
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.depthCompare = COMPARE_OP_GREATER;
    program.blendEquation.srcColor = static_cast<BlendFactor>(99);
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.blendEquation.srcColor = BLEND_FACTOR_ONE;
    program.blendEquation.alphaOp = static_cast<BlendOp>(9);
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.blendEquation.alphaOp = BLEND_OP_MAX;
    program.colorWriteMask = 1u << 4;
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.colorWriteMask = COLOR_COMPONENT_R;
    program.depthBias.constant = NAN;
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.depthBias.constant = -1.0f;
    program.pushConstantSize = UINT32_MAX;
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    program.pushConstantSize = 0;
    uint64_t draw = kiln.loadRasterDrawProgram(program);
    kiln.unloadProgram(draw);
    CHECK_THROWS_INVALID(kiln.unloadProgram(draw));

    CHECK_THROWS_INVALID(kiln.loadComputeProgram({shaderFrom(storeSpirv),
                                                  {UNIFORM_BINDING_TYPE_BUFFER, UNIFORM_BINDING_TYPE_STORAGE_BUFFER},
                                                  UINT32_MAX}));
}

TEST(errors_compute_calls)
{
    PixelKiln kiln;
    uint64_t program = kiln.loadComputeProgram({shaderFrom(storeSpirv),
                                                {UNIFORM_BINDING_TYPE_BUFFER, UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
    uint64_t readback = kiln.loadComputeProgram({shaderFrom(readbackSpirv), {UNIFORM_BINDING_TYPE_SAMPLER,
                                                                             UNIFORM_BINDING_TYPE_STORAGE_BUFFER,
                                                                             UNIFORM_BINDING_TYPE_BUFFER}});
    uint64_t output = kiln.createBuffer(64);
    uint64_t storageOnly = kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_STORAGE});
    uint32_t params[2] = {3, 42};
    ProgramCall call{};
    call.type = PROGRAM_TYPE_COMPUTE;
    call.program = program;
    call.bindings = {{.data = params, .size = sizeof(params)}, {.resource = output}};

    auto broken = [&](auto change) {
        ProgramCall copy = call;
        change(copy);
        return copy;
    };
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.program = 9999; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.type = PROGRAM_TYPE_RASTER_DRAW; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.bindings.pop_back(); })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.bindings.push_back({}); })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.bindings[0].data = nullptr; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.bindings[0].size = 0; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.bindings[1].resource = 12345; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.bindings[1].resource = storageOnly; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.groupCountX = UINT32_MAX; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.dispatchIndirectBuffer = 12345; })));

    // A program with a push constant block needs call.pushConstants; the caller's memory may be reused right after.
    ComputeProgram pushProgramDesc{};
    pushProgramDesc.computeShader = shaderFrom(pushConstantSpirv);
    pushProgramDesc.uniformBindings = {UNIFORM_BINDING_TYPE_STORAGE_BUFFER};
    pushProgramDesc.pushConstantSize = 2 * sizeof(uint32_t);
    uint64_t pushProgram = kiln.loadComputeProgram(pushProgramDesc);
    ProgramCall pushCall{};
    pushCall.type = PROGRAM_TYPE_COMPUTE;
    pushCall.program = pushProgram;
    pushCall.bindings = {{.resource = output}};
    CHECK_THROWS_INVALID(kiln.call(pushCall));
    const uint32_t pushConstants[2] = {0, 7};
    pushCall.pushConstants = pushConstants;
    kiln.call(pushCall);
    CHECK_EQ(download<uint32_t>(kiln, output, 1)[0], 7u);

    // Sampling an image that wasn't created with IMAGE_USAGE_SAMPLED, or with an invalid sampler.
    uint32_t width = 8;
    ProgramCall sample{};
    sample.type = PROGRAM_TYPE_COMPUTE;
    sample.program = readback;
    sample.bindings = {{.resource = storageOnly}, {.resource = output}, {.data = &width, .size = sizeof(width)}};
    CHECK_THROWS_INVALID(kiln.call(sample));
    uint64_t sampled = kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    sample.bindings[0].resource = sampled;
    sample.bindings[0].sampler.filter = static_cast<SamplerFilter>(9);
    CHECK_THROWS_INVALID(kiln.call(sample));

    // Still works after all of that.
    kiln.call(call);
    CHECK_EQ(download<uint32_t>(kiln, output, 4)[3], 42u);
}

TEST(errors_raster_calls)
{
    PixelKiln kiln;
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{16}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    program.depthFormat = IMAGE_FORMAT_D32_FLOAT;
    uint64_t draw = kiln.loadRasterDrawProgram(program);

    const float positions[] = {-1.0f, -1.0f, 0.5f, 1.0f, 3.0f, -1.0f, 0.5f, 1.0f, -1.0f, 3.0f, 0.5f, 1.0f};
    uint64_t triangle = kiln.createBuffer(sizeof(positions));
    kiln.uploadBuffer(triangle, positions, sizeof(positions));
    uint64_t color = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET | IMAGE_USAGE_SAMPLED});
    uint64_t otherSize = kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t otherFormat = kiln.createImage({16, 16, IMAGE_FORMAT_BGRA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t notTarget = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    uint64_t depth = kiln.createImage({16, 16, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});
    uint64_t smallDepth = kiln.createImage({8, 8, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});

    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = draw;
    call.bindings = {{.data = white, .size = sizeof(white)}};
    call.colorTargets = {{color}};
    call.depthTarget = {depth};
    call.vertexBuffers = {triangle};
    call.vertexCount = 3;

    auto broken = [&](auto change) {
        ProgramCall copy = call;
        change(copy);
        return copy;
    };
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.type = PROGRAM_TYPE_COMPUTE; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.colorTargets.clear(); })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets.push_back({color}); })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].image = otherSize; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].image = otherFormat; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].image = notTarget; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].image = depth; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.depthTarget.image = 0; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.depthTarget.image = smallDepth; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.depthTarget.image = color; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.vertexBuffers.clear(); })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.vertexBuffers = {777}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.indexType = INDEX_TYPE_UINT16; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) {
        c.indexType = static_cast<IndexType>(7);
        c.indexBuffer = triangle;
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawIndirectBuffer = 12345; })));

    // Still works.
    kiln.call(call);
    std::vector<uint8_t> pixels = downloadPixels(kiln, color, 16, 16);
    CHECK_EQ(pixelAt(pixels, 16, 8, 8), packRgba(255, 255, 255, 255));
}

// Invalid draw state, viewports and scissors, checked also where the program doesn't use them.
TEST(errors_draw_state)
{
    PixelKiln kiln;
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{16}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    program.depthFormat = IMAGE_FORMAT_D32_FLOAT;
    uint64_t draw = kiln.loadRasterDrawProgram(program);
    program.depthFormat = IMAGE_FORMAT_UNDEFINED;
    uint64_t depthless = kiln.loadRasterDrawProgram(program);

    const float positions[] = {-1.0f, -1.0f, 0.5f, 1.0f, 3.0f, -1.0f, 0.5f, 1.0f, -1.0f, 3.0f, 0.5f, 1.0f};
    uint64_t triangle = kiln.createBuffer(sizeof(positions));
    kiln.uploadBuffer(triangle, positions, sizeof(positions));
    uint64_t color = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t depth = kiln.createImage({16, 16, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});

    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = draw;
    call.bindings = {{.data = white, .size = sizeof(white)}};
    call.colorTargets = {{color}};
    call.depthTarget = {depth};
    call.vertexBuffers = {triangle};
    call.vertexCount = 3;

    auto broken = [&](auto change) {
        ProgramCall copy = call;
        change(copy);
        return copy;
    };
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.drawState.topology = static_cast<PrimitiveTopology>(42);
    })));
    // A triangle program can't draw lines or points.
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawState.topology = PRIMITIVE_TOPOLOGY_LINE_LIST; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawState.topology = PRIMITIVE_TOPOLOGY_POINT_LIST; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawState.cullMode = static_cast<CullMode>(42); })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawState.frontFace = static_cast<FrontFace>(42); })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.drawState.depthCompare = static_cast<CompareOp>(42);
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.drawState.blendEquation = BlendEquation{.srcColor = static_cast<BlendFactor>(99)};
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.drawState.blendEquation = BlendEquation{.colorOp = static_cast<BlendOp>(9)};
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { // blending off
        c.drawState.blendEnable = false;
        c.drawState.blendEquation = BlendEquation{.alphaOp = static_cast<BlendOp>(9)};
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawState.colorWriteMask = 1u << 4; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.drawState.depthBias = DepthBias{.constant = NAN}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.drawState.depthBias = DepthBias{.slope = INFINITY};
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.viewport = Viewport{0.0f, 0.0f, 0.0f, 16.0f}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.viewport = Viewport{0.0f, 0.0f, -16.0f, 16.0f}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.viewport = Viewport{0.0f, 0.0f, 1e9f, 16.0f}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.viewport = Viewport{0.0f, 0.0f, 16.0f, 0.0f}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.viewport = Viewport{1e9f, 0.0f, 16.0f, 16.0f}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.viewport = Viewport{NAN, 0.0f, 16.0f, 16.0f}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.viewport = Viewport{0.0f, 0.0f, 16.0f, 16.0f, -0.5f, 1.0f};
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) {
        c.viewport = Viewport{0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 2.0f};
    })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.scissor = Scissor{8, 0, 16, 16}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.scissor = Scissor{0, 0, 17, 16}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([](ProgramCall &c) { c.scissor = Scissor{UINT32_MAX, 0, 2, 2}; })));

    // Not errors: depth state for a program without a depth target is ignored, and compute calls ignore draw state.
    ProgramCall noDepth = call;
    noDepth.program = depthless;
    noDepth.depthTarget = {};
    noDepth.drawState.depthCompare = COMPARE_OP_NEVER;
    noDepth.drawState.depthBias = DepthBias{.constant = 4.0f};
    kiln.call(noDepth);
    CHECK_EQ(pixelAt(downloadPixels(kiln, color, 16, 16), 16, 8, 8), packRgba(255, 255, 255, 255));
    uint64_t store = kiln.loadComputeProgram({shaderFrom(storeSpirv),
                                              {UNIFORM_BINDING_TYPE_BUFFER, UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
    uint64_t output = kiln.createBuffer(16);
    const uint32_t params[2] = {1, 42};
    ProgramCall compute{};
    compute.type = PROGRAM_TYPE_COMPUTE;
    compute.program = store;
    compute.bindings = {{.data = params, .size = sizeof(params)}, {.resource = output}};
    compute.drawState.topology = static_cast<PrimitiveTopology>(42);
    compute.viewport = Viewport{};
    kiln.call(compute);
    CHECK_EQ(download<uint32_t>(kiln, output, 2)[1], 42u);

    // Blending a format that can't be blended is rejected the same way at load and per call: R32_UINT blends on some
    // drivers (KosmicKrisp) and not on others (MoltenVK).
    RasterDrawProgram uintProgram{};
    uintProgram.vertexShader = shaderFrom(positionVertSpirv);
    uintProgram.fragmentShader = shaderFrom(uintValueFragSpirv);
    uintProgram.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    uintProgram.vertexLayout.buffers = {{16}};
    uintProgram.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    uintProgram.colorFormats = {IMAGE_FORMAT_R32_UINT};
    uint64_t uintDraw = kiln.loadRasterDrawProgram(uintProgram);
    uintProgram.blendEnable = true;
    bool loadThrows = false;
    try {
        kiln.unloadProgram(kiln.loadRasterDrawProgram(uintProgram));
    } catch (const std::invalid_argument &) {
        loadThrows = true;
    }
    uint64_t uintTarget = kiln.createImage({16, 16, IMAGE_FORMAT_R32_UINT, IMAGE_USAGE_COLOR_TARGET});
    const uint32_t value = 7;
    ProgramCall uintCall{};
    uintCall.type = PROGRAM_TYPE_RASTER_DRAW;
    uintCall.program = uintDraw;
    uintCall.bindings = {{.data = &value, .size = sizeof(value)}};
    uintCall.colorTargets = {{uintTarget}};
    uintCall.vertexBuffers = {triangle};
    uintCall.vertexCount = 3;
    uintCall.drawState.blendEnable = true;
    bool callThrows = false;
    try {
        kiln.call(uintCall);
    } catch (const std::invalid_argument &) {
        callThrows = true;
    }
    CHECK_EQ(callThrows, loadThrows);

    // Still works.
    call.drawState.depthCompare = COMPARE_OP_ALWAYS;
    call.viewport = Viewport{0.0f, 0.0f, 16.0f, 16.0f};
    call.scissor = Scissor{0, 0, 16, 16};
    kiln.call(call);
    std::vector<uint8_t> pixels = downloadPixels(kiln, color, 16, 16);
    CHECK_EQ(pixelAt(pixels, 16, 8, 8), packRgba(255, 255, 255, 255));
}

// Argument checks that don't need a window system (runs on headless machines too).
TEST(errors_swapchain_arguments)
{
    PixelKiln kiln;
    void* notAWindow = reinterpret_cast<void*>(uintptr_t(0x1)); // never dereferenced: the checks come first
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_TYPE_COUNT, nullptr, notAWindow}, {}));
    CHECK_THROWS_INVALID(kiln.createSwapchain({static_cast<NativeWindowType>(77), nullptr, notAWindow}, {}));
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_COCOA_VIEW, nullptr, nullptr}, {}));
    SwapchainDesc desc{};
    desc.presentMode = static_cast<PresentMode>(42);
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_COCOA_VIEW, nullptr, notAWindow}, desc));
    desc = {};
    desc.usage = 0;
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_COCOA_VIEW, nullptr, notAWindow}, desc));
    desc.usage = IMAGE_USAGE_SAMPLED;
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_COCOA_VIEW, nullptr, notAWindow}, desc));
    desc = {};
    desc.format = static_cast<ImageFormat>(99);
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_COCOA_VIEW, nullptr, notAWindow}, desc));
    desc = {};
    desc.maxFramesInFlight = 0;
    CHECK_THROWS_INVALID(kiln.createSwapchain({NATIVE_WINDOW_COCOA_VIEW, nullptr, notAWindow}, desc));

    CHECK_THROWS_INVALID(kiln.destroySwapchain(999));
    CHECK_THROWS_INVALID(kiln.resizeSwapchain(999, 10, 10));
    CHECK_THROWS_INVALID(kiln.getSwapchainInfo(999));
    CHECK_THROWS_INVALID(kiln.acquireSwapchainImage(999));
    CHECK_THROWS_INVALID(kiln.present(999));
}

TEST(errors_msaa)
{
    PixelKiln kiln;
    CHECK_THROWS_INVALID(kiln.getSupportedSampleCounts(IMAGE_FORMAT_UNDEFINED));
    CHECK_THROWS_INVALID(kiln.getSupportedSampleCounts(static_cast<ImageFormat>(99)));
    CHECK(kiln.getSupportedSampleCounts(IMAGE_FORMAT_RGBA8_UNORM) & 1);
    CHECK_THROWS_INVALID(kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET, 0}));
    CHECK_THROWS_INVALID(kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET, 3}));
    CHECK_THROWS_INVALID(kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET, 128}));
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{16}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    program.depthFormat = IMAGE_FORMAT_D32_FLOAT;
    program.samples = 3;
    CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    if (!(kiln.getSupportedSampleCounts(IMAGE_FORMAT_RGBA8_UNORM) & 64)) {
        program.samples = 64;
        CHECK_THROWS_INVALID(kiln.loadRasterDrawProgram(program));
    }
    const uint32_t counts = kiln.getSupportedSampleCounts(IMAGE_FORMAT_RGBA8_UNORM) &
                            kiln.getSupportedSampleCounts(IMAGE_FORMAT_D32_FLOAT);
    if (!(counts & 4)) {
        std::printf("  skipped: no 4x multisampling\n");
        return;
    }
    CHECK_THROWS_INVALID(kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM,
                                           IMAGE_USAGE_COLOR_TARGET | IMAGE_USAGE_STORAGE, 4}));
    CHECK_THROWS_INVALID(kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED, 4}));
    program.samples = 4;
    uint64_t msaa = kiln.loadRasterDrawProgram(program);
    program.samples = 1;
    uint64_t single = kiln.loadRasterDrawProgram(program);

    const float positions[] = {-1.0f, -1.0f, 0.5f, 1.0f, 3.0f, -1.0f, 0.5f, 1.0f, -1.0f, 3.0f, 0.5f, 1.0f};
    uint64_t triangle = kiln.createBuffer(sizeof(positions));
    kiln.uploadBuffer(triangle, positions, sizeof(positions));
    uint64_t color4 = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET, 4});
    uint64_t depth4 = kiln.createImage({16, 16, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET, 4});
    uint64_t color1 = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t depth1 = kiln.createImage({16, 16, IMAGE_FORMAT_D32_FLOAT, IMAGE_USAGE_DEPTH_TARGET});
    uint64_t otherFormat = kiln.createImage({16, 16, IMAGE_FORMAT_BGRA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t otherSize = kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t notTarget = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    std::vector<uint8_t> pixels(16 * 16 * 4);
    CHECK_THROWS_INVALID(kiln.uploadImage(color4, pixels.data(), pixels.size()));
    CHECK_THROWS_INVALID(kiln.downloadImage(color4, pixels.data(), pixels.size()));

    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = msaa;
    call.bindings = {{.data = white, .size = sizeof(white)}};
    call.colorTargets = {{.image = color4, .resolveImage = color1}};
    call.depthTarget = {depth4};
    call.vertexBuffers = {triangle};
    call.vertexCount = 3;
    auto broken = [&](auto change) {
        ProgramCall copy = call;
        change(copy);
        return copy;
    };
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0] = {.image = color1}; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.depthTarget.image = depth1; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.program = single; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].resolveImage = color4; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].resolveImage = otherFormat; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].resolveImage = otherSize; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].resolveImage = notTarget; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) { c.colorTargets[0].resolveImage = 12345; })));
    CHECK_THROWS_INVALID(kiln.call(broken([&](ProgramCall &c) {
        c.program = single;
        c.colorTargets[0] = {.image = color1, .resolveImage = otherFormat}; // nothing to resolve
        c.depthTarget.image = depth1;
    })));

    // Still works.
    kiln.call(call);
    pixels = downloadPixels(kiln, color1, 16, 16);
    CHECK_EQ(pixelAt(pixels, 16, 8, 8), packRgba(255, 255, 255, 255));
}
