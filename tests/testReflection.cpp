// The reflection headers pixelkiln_add_shaders(... REFLECT ...) generates for the test shaders, checked against what
// the other tests describe by hand for the same shaders. Those descriptions are known to be right: the tests using them
// pass under the validation layer. Block sizes are checked against the shaders' declarations (std140), workgroup sizes
// against their local_size. Then PixelKiln::loadProgram, which loads programs from these headers, and the calls its
// programs set up. The shaders the generator must reject are tested by reflectionError.cmake.

#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

#include "pixelKiln.h"
#include "shaderReflection.h"
#include "testFramework.h"
#include "testUtil.h"

#include "background.vert.reflect.h"
#include "double.comp.reflect.h"
#include "gradient.comp.reflect.h"
#include "instanced.vert.reflect.h"
#include "msaaCoverage.comp.reflect.h"
#include "position.vert.reflect.h"
#include "pushConstant.comp.reflect.h"
#include "pushConstantColor.frag.reflect.h"
#include "readback.comp.reflect.h"
#include "scale.comp.reflect.h"
#include "solid.frag.reflect.h"
#include "store.comp.reflect.h"
#include "textured.frag.reflect.h"
#include "textured.vert.reflect.h"
#include "triangle.comp.reflect.h"
#include "twoTargets.frag.reflect.h"
#include "twoUniforms.comp.reflect.h"
#include "uintValue.frag.reflect.h"

using namespace kilnShaders;

static constexpr UniformBindingType buffer = UNIFORM_BINDING_TYPE_BUFFER;
static constexpr UniformBindingType storageBuffer = UNIFORM_BINDING_TYPE_STORAGE_BUFFER;
static constexpr UniformBindingType sampler = UNIFORM_BINDING_TYPE_SAMPLER;
static constexpr UniformBindingType storageImage = UNIFORM_BINDING_TYPE_STORAGE_IMAGE;
static constexpr UniformBindingType empty = UNIFORM_BINDING_TYPE_EMPTY;

template <typename T, std::size_t N>
static std::vector<T> toVector(const std::array<T, N> &values)
{
    return {values.begin(), values.end()};
}

static bool sameAttributes(const std::vector<VertexAttribute> &actual, const std::vector<VertexAttribute> &expected,
                           bool compareBuffersAndOffsets)
{
    if (actual.size() != expected.size()) {
        return false;
    }
    for (std::size_t i = 0; i < actual.size(); i++) {
        if (actual[i].location != expected[i].location || actual[i].format != expected[i].format) {
            return false;
        }
        if (compareBuffersAndOffsets &&
            (actual[i].buffer != expected[i].buffer || actual[i].offset != expected[i].offset)) {
            return false;
        }
    }
    return true;
}

template <typename Shader>
static bool isComputeProgram(const UniformBindings &bindings, uint32_t pushConstantSize)
{
    ComputeProgram program = Shader::program();
    return Shader::stage == SHADER_STAGE_COMPUTE && program.computeShader.spirv == Shader::spirv &&
           program.computeShader.spirvSize == sizeof(Shader::spirv) && program.uniformBindings == bindings &&
           program.pushConstantSize == pushConstantSize;
}

// The bindings and push constants testCompute.cpp, testRecord.cpp, testPipelining.cpp (scale.comp is its accumulate
// shader), testMsaa.cpp and testRaster.cpp load these shaders with.
TEST(reflection_compute_programs)
{
    CHECK((isComputeProgram<scaleComp>({buffer, storageBuffer, storageBuffer}, 0)));
    CHECK((isComputeProgram<doubleComp>({storageBuffer, storageBuffer}, 0)));
    CHECK((isComputeProgram<gradientComp>({empty, storageImage}, 0)));
    CHECK((isComputeProgram<twoUniformsComp>({buffer, buffer, storageBuffer}, 0)));
    CHECK((isComputeProgram<storeComp>({buffer, storageBuffer}, 0)));
    CHECK((isComputeProgram<pushConstantComp>({storageBuffer}, 2 * sizeof(uint32_t))));
    CHECK((isComputeProgram<triangleComp>({storageBuffer}, 0)));
    CHECK((isComputeProgram<readbackComp>({sampler, storageBuffer, buffer}, 0)));
    CHECK((isComputeProgram<msaaCoverageComp>({sampler, storageBuffer, buffer}, 0)));
}

TEST(reflection_local_size)
{
    CHECK((scaleComp::localSize == std::array<uint32_t, 3>{64, 1, 1}));
    CHECK((doubleComp::localSize == std::array<uint32_t, 3>{64, 1, 1}));
    CHECK((gradientComp::localSize == std::array<uint32_t, 3>{8, 8, 1}));
    CHECK((twoUniformsComp::localSize == std::array<uint32_t, 3>{1, 1, 1}));
    CHECK((storeComp::localSize == std::array<uint32_t, 3>{1, 1, 1}));
    CHECK((pushConstantComp::localSize == std::array<uint32_t, 3>{1, 1, 1}));
    CHECK((triangleComp::localSize == std::array<uint32_t, 3>{3, 1, 1}));
    CHECK((readbackComp::localSize == std::array<uint32_t, 3>{8, 8, 1}));
    CHECK((msaaCoverageComp::localSize == std::array<uint32_t, 3>{8, 8, 1}));
}

TEST(reflection_uniform_buffer_sizes)
{
    CHECK(toVector(scaleComp::uniformBufferSizes) == (std::vector<uint32_t>{12, 0, 0})); // float, float, uint
    CHECK(toVector(twoUniformsComp::uniformBufferSizes) == (std::vector<uint32_t>{4, 12, 0})); // uint; uvec3
    CHECK(toVector(storeComp::uniformBufferSizes) == (std::vector<uint32_t>{8, 0})); // uint, uint
    CHECK(toVector(readbackComp::uniformBufferSizes) == (std::vector<uint32_t>{0, 0, 4})); // uint
    CHECK(toVector(msaaCoverageComp::uniformBufferSizes) == (std::vector<uint32_t>{0, 0, 8})); // uint, uint
    CHECK(toVector(gradientComp::uniformBufferSizes) == (std::vector<uint32_t>{0, 0}));
    CHECK(toVector(solidFrag::uniformBufferSizes) == (std::vector<uint32_t>{16})); // vec4
    CHECK(toVector(texturedFrag::uniformBufferSizes) == (std::vector<uint32_t>{16, 0})); // vec4
    CHECK(toVector(uintValueFrag::uniformBufferSizes) == (std::vector<uint32_t>{4})); // uint
    CHECK(toVector(positionVert::uniformBufferSizes).empty());
}

// The raster programs testRaster.cpp, testMsaa.cpp and the draw state tests build from these shader pairs.
TEST(reflection_raster_programs)
{
    using Solid = RasterDrawShaders<positionVert, solidFrag>;
    RasterDrawProgram solid = Solid::program();
    CHECK(solid.vertexShader.spirv == positionVert::spirv);
    CHECK(solid.fragmentShader.spirv == solidFrag::spirv);
    CHECK_EQ(solid.fragmentShader.spirvSize, uint32_t(sizeof(solidFrag::spirv)));
    CHECK(solid.uniformBindings == UniformBindings{buffer});
    CHECK_EQ(solid.pushConstantSize, 0u);
    CHECK_EQ(Solid::uniformBufferSizes[0], 16u);
    REQUIRE(solid.vertexLayout.buffers.size() == 1);
    CHECK_EQ(solid.vertexLayout.buffers[0].stride, uint32_t(4 * sizeof(float)));
    CHECK(!solid.vertexLayout.buffers[0].perInstance);
    CHECK(sameAttributes(solid.vertexLayout.attributes, {{0, 0, VERTEX_FORMAT_FLOAT4, 0}}, true));

    RasterDrawProgram textured = RasterDrawShaders<texturedVert, texturedFrag>::program();
    CHECK((textured.uniformBindings == UniformBindings{buffer, sampler}));
    REQUIRE(textured.vertexLayout.buffers.size() == 1);
    CHECK_EQ(textured.vertexLayout.buffers[0].stride, uint32_t(5 * sizeof(float)));
    CHECK(sameAttributes(textured.vertexLayout.attributes,
                         {{0, 0, VERTEX_FORMAT_FLOAT3, 0}, {1, 0, VERTEX_FORMAT_FLOAT2, 3 * sizeof(float)}}, true));

    RasterDrawProgram background = RasterDrawShaders<backgroundVert, solidFrag>::program();
    CHECK(background.uniformBindings == UniformBindings{buffer});
    CHECK(background.vertexLayout.buffers.empty());
    CHECK(background.vertexLayout.attributes.empty());

    RasterDrawProgram twoTargets = RasterDrawShaders<positionVert, twoTargetsFrag>::program();
    CHECK(twoTargets.uniformBindings == UniformBindings{buffer});

    RasterDrawProgram uintValue = RasterDrawShaders<positionVert, uintValueFrag>::program();
    CHECK(uintValue.uniformBindings == UniformBindings{buffer});

    RasterDrawProgram push = RasterDrawShaders<positionVert, pushConstantColorFrag>::program();
    CHECK(push.uniformBindings.empty());
    CHECK_EQ(push.pushConstantSize, uint32_t(4 * sizeof(float)));

    // testRaster.cpp feeds instanced.vert from two buffers, one per instance: only locations and formats agree with
    // the packed layout.
    RasterDrawProgram instanced = RasterDrawShaders<instancedVert, solidFrag>::program();
    CHECK(sameAttributes(instanced.vertexLayout.attributes,
                         {{0, 0, VERTEX_FORMAT_FLOAT2, 0}, {1, 1, VERTEX_FORMAT_FLOAT2, 0}}, false));
    CHECK_EQ(instancedVert::packedVertexStride, uint32_t(4 * sizeof(float)));
}

TEST(reflection_merge_bindings)
{
    constexpr std::array<UniformBindingType, 2> vertex{buffer, empty};
    constexpr std::array<UniformBindingType, 3> fragment{empty, sampler, storageImage};
    constexpr std::array<UniformBindingType, 0> none{};
    CHECK(uniformBindingsCompatible(vertex, fragment));
    CHECK(uniformBindingsCompatible(none, fragment));
    CHECK(uniformBindingsCompatible(vertex, std::array<UniformBindingType, 1>{buffer}));
    CHECK(!uniformBindingsCompatible(vertex, std::array<UniformBindingType, 1>{storageBuffer}));
    CHECK(!uniformBindingsCompatible(fragment, std::array<UniformBindingType, 2>{empty, storageImage}));

    CHECK((toVector(mergeUniformBindings(vertex, fragment)) == UniformBindings{buffer, sampler, storageImage}));
    CHECK((toVector(mergeUniformBindings(fragment, vertex)) == UniformBindings{buffer, sampler, storageImage}));
    CHECK(toVector(mergeUniformBindings(none, none)).empty());
    CHECK((toVector(mergeUniformBindings(std::array<UniformBindingType, 2>{empty, empty}, none)) ==
           UniformBindings{empty, empty}));

    CHECK((toVector(mergeUniformBufferSizes(std::array<uint32_t, 2>{16, 0}, std::array<uint32_t, 1>{64})) ==
           std::vector<uint32_t>{64, 0}));
    CHECK((toVector(mergeUniformBufferSizes(std::array<uint32_t, 1>{64}, std::array<uint32_t, 3>{16, 0, 8})) ==
           std::vector<uint32_t>{64, 0, 8}));

    // The merge happens at compile time.
    static_assert(mergeUniformBindings(vertex, fragment)[1] == sampler);
    static_assert(RasterDrawShaders<texturedVert, texturedFrag>::uniformBindings.size() == 2);
}

TEST(reflection_shader_spirv)
{
    const uint32_t spirvMagic = 0x07230203;
    CHECK_EQ(scaleComp::shader.spirv[0], spirvMagic);
    CHECK_EQ(scaleComp::shader.spirvSize, uint32_t(sizeof(scaleComp::spirv)));
    CHECK_EQ(solidFrag::shader.spirv[0], spirvMagic);
    CHECK_EQ(positionVert::shader.spirv[0], spirvMagic);
    CHECK(scaleComp::stage == SHADER_STAGE_COMPUTE);
    CHECK(positionVert::stage == SHADER_STAGE_VERTEX);
    CHECK(solidFrag::stage == SHADER_STAGE_FRAGMENT);
    CHECK(std::strcmp(scaleComp::name, "scale.comp") == 0);
    CHECK(std::strcmp(RasterDrawShaders<positionVert, solidFrag>::name, "position.vert + solid.frag") == 0);
}

// Programs straight from reflection load: PixelKiln accepts every description the headers produce.
TEST(reflection_programs_load)
{
    PixelKiln kiln;
    std::vector<uint64_t> programs = {
        kiln.loadComputeProgram(scaleComp::program()),
        kiln.loadComputeProgram(gradientComp::program()),
        kiln.loadComputeProgram(pushConstantComp::program()),
        kiln.loadComputeProgram(readbackComp::program()),
    };
    RasterDrawProgram solid = RasterDrawShaders<positionVert, solidFrag>::program();
    solid.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    programs.push_back(kiln.loadRasterDrawProgram(solid));
    RasterDrawProgram textured = RasterDrawShaders<texturedVert, texturedFrag>::program();
    textured.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    textured.depthFormat = IMAGE_FORMAT_D32_FLOAT;
    programs.push_back(kiln.loadRasterDrawProgram(textured));
    RasterDrawProgram push = RasterDrawShaders<positionVert, pushConstantColorFrag>::program();
    push.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    programs.push_back(kiln.loadRasterDrawProgram(push));
    for (uint64_t program : programs) {
        CHECK(program != 0);
        kiln.unloadProgram(program);
    }
}

// What loadProgram loads and the calls its programs set up.
TEST(reflection_load_program_calls)
{
    PixelKiln kiln;
    auto scale = kiln.loadProgram<scaleComp>();
    REQUIRE(scale.handle != 0);
    ProgramCall call = scale.call();
    CHECK(call.type == PROGRAM_TYPE_COMPUTE);
    CHECK_EQ(call.program, scale.handle);
    CHECK(call.debugLabel && std::strcmp(call.debugLabel, "scale.comp") == 0);
    CHECK_EQ(call.bindings.size(), size_t(3));
    CHECK(call.colorTargets.empty());
    CHECK(call.vertexBuffers.empty());

    // scale.comp has workgroups of 64, gradient.comp of 8 x 8.
    ProgramCall covering = scale.callCovering(1000);
    CHECK_EQ(covering.program, scale.handle);
    CHECK_EQ(covering.bindings.size(), size_t(3));
    CHECK_EQ(covering.groupCountX, 16u);
    CHECK_EQ(covering.groupCountY, 1u);
    CHECK_EQ(covering.groupCountZ, 1u);
    CHECK_EQ(scale.callCovering(64).groupCountX, 1u);
    CHECK_EQ(scale.callCovering(65).groupCountX, 2u);
    CHECK_EQ(scale.callCovering(UINT32_MAX).groupCountX, uint32_t((uint64_t(UINT32_MAX) + 63) / 64));
    auto gradient = kiln.loadProgram<gradientComp>(nullptr, "named gradient");
    ProgramCall gradientCall = gradient.callCovering(30, 17);
    CHECK_EQ(gradientCall.groupCountX, 4u);
    CHECK_EQ(gradientCall.groupCountY, 3u);
    CHECK_EQ(gradientCall.groupCountZ, 1u);
    CHECK_EQ(gradientCall.bindings.size(), size_t(2));

    // configure changes the reflected description before it is loaded.
    using Textured = RasterDrawShaders<texturedVert, texturedFrag>;
    bool configured = false;
    auto textured = kiln.loadProgram<Textured>([&](RasterDrawProgram &program) {
        configured = true;
        CHECK(program.vertexShader.spirv == texturedVert::spirv);
        CHECK((program.uniformBindings == UniformBindings{buffer, sampler}));
        CHECK_EQ(program.vertexLayout.buffers.size(), size_t(1));
        program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
        program.depthFormat = IMAGE_FORMAT_D32_FLOAT;
    });
    CHECK(configured);
    CHECK_EQ(textured.colorTargetCount, 1u);
    CHECK_EQ(textured.vertexBufferCount, 1u);
    ProgramCall draw = textured.call();
    CHECK(draw.type == PROGRAM_TYPE_RASTER_DRAW);
    CHECK_EQ(draw.program, textured.handle);
    CHECK(draw.debugLabel && std::strcmp(draw.debugLabel, "textured.vert + textured.frag") == 0);
    CHECK_EQ(draw.bindings.size(), size_t(2));
    CHECK_EQ(draw.colorTargets.size(), size_t(1));
    CHECK_EQ(draw.vertexBuffers.size(), size_t(1));

    auto background = kiln.loadProgram<RasterDrawShaders<backgroundVert, solidFrag>>([](RasterDrawProgram &program) {
        program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM, IMAGE_FORMAT_RGBA8_UNORM};
    });
    CHECK_EQ(background.call().colorTargets.size(), size_t(2));
    CHECK(background.call().vertexBuffers.empty());

    kiln.unloadProgram(background);
    kiln.unloadProgram(textured);
    kiln.unloadProgram(gradient);
    kiln.unloadProgram(scale);
}

// Programs from loadProgram run with nothing but their resources filled into the calls they set up.
TEST(reflection_load_program_runs)
{
    PixelKiln kiln;

    // scale.comp: output[i] = input[i] * scale + bias, over more values than one workgroup.
    auto scale = kiln.loadProgram<scaleComp>();
    const uint32_t count = 1000;
    std::vector<float> input(count);
    for (uint32_t i = 0; i < count; i++) {
        input[i] = float(i);
    }
    uint64_t inputBuffer = kiln.createBuffer(count * sizeof(float));
    uint64_t outputBuffer = kiln.createBuffer(count * sizeof(float));
    kiln.uploadBuffer(inputBuffer, input.data(), count * sizeof(float));
    struct {
        float scale, bias;
        uint32_t count;
    } params{2.0f, 1.0f, count};
    static_assert(sizeof(params) == scaleComp::uniformBufferSizes[0]);
    ProgramCall scaleCall = scale.callCovering(count);
    scaleCall.bindings[0] = {.data = &params, .size = sizeof(params)};
    scaleCall.bindings[1].resource = inputBuffer;
    scaleCall.bindings[2].resource = outputBuffer;
    kiln.call(scaleCall);
    std::vector<float> output = download<float>(kiln, outputBuffer, count);
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < count; i++) {
        wrong += output[i] != input[i] * 2.0f + 1.0f;
    }
    CHECK_EQ(wrong, 0u);

    // position.vert + solid.frag: a triangle covering the whole target, in the uniform color.
    auto solid = kiln.loadProgram<RasterDrawShaders<positionVert, solidFrag>>([](RasterDrawProgram &program) {
        program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    });
    const float positions[] = {-1.0f, -1.0f, 0.0f, 1.0f, 3.0f, -1.0f, 0.0f, 1.0f, -1.0f, 3.0f, 0.0f, 1.0f};
    uint64_t triangle = kiln.createBuffer(sizeof(positions));
    kiln.uploadBuffer(triangle, positions, sizeof(positions));
    const uint32_t size = 16;
    uint64_t color = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    ProgramCall draw = solid.call();
    draw.bindings[0] = {.data = green, .size = sizeof(green)};
    draw.colorTargets[0].image = color;
    draw.vertexBuffers[0] = triangle;
    draw.vertexCount = 3;
    kiln.call(draw);
    std::vector<uint8_t> pixels = downloadPixels(kiln, color, size, size);
    CHECK_EQ(pixelAt(pixels, size, 0, 0), packRgba(0, 255, 0, 255));
    CHECK_EQ(pixelAt(pixels, size, size / 2, size / 2), packRgba(0, 255, 0, 255));
    CHECK_EQ(pixelAt(pixels, size, size - 1, size - 1), packRgba(0, 255, 0, 255));

    kiln.destroyImage(color);
    kiln.destroyBuffer(triangle);
    kiln.destroyBuffer(outputBuffer);
    kiln.destroyBuffer(inputBuffer);
    kiln.unloadProgram(solid);
    kiln.unloadProgram(scale);
}
