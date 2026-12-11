#ifndef PIXELKILN_SHADERREFLECTION_H
#define PIXELKILN_SHADERREFLECTION_H
#include <array>
#include <cstddef>
#include <cstdint>

#include "computeProgram.h"
#include "rasterDrawProgram.h"
#include "shader.h"
#include "uniformBindings.h"
#include "vertexLayout.h"

// pixelkiln_add_shaders(<target> REFLECT <shader>...) generates <shader>.reflect.h for each shader, defining a struct
// that describes it from its SPIR-V: simulate.comp becomes kilnShaders::simulateComp, with
//   name                    the shader's file name, "simulate.comp"
//   stage                   the ShaderStage
//   shader                  the SPIR-V as a Shader
//   uniformBindings         std::array of UniformBindingType, index == binding number in set 0
//   uniformBufferSizes      std::array, bytes of the uniform block at each binding (std140), 0 for other bindings
//   pushConstantSize        bytes the push_constant block covers, 0 without one
// compute shaders also have
//   localSize               std::array of the workgroup size (local_size_x/y/z)
//   Program                 ComputeProgram, the type of their description
//   program()               the ComputeProgram
// and vertex shaders
//   packedVertexAttributes  std::array of VertexAttribute: the inputs in location order, interleaved in vertex buffer 0
//                           and tightly packed, in the format matching each input's type
//   packedVertexStride      bytes per vertex of that layout
//   packedVertexLayout()    the VertexLayout of that layout, empty without inputs
// Shaders a PixelKiln program can't use (descriptor sets other than 0, descriptor arrays, non 2D images, inputs no
// VertexFormat matches...) fail the build. RasterDrawShaders below combines a vertex and a fragment shader.
// PixelKiln::loadProgram loads a reflected compute shader or RasterDrawShaders in one call.

// The stage a reflected shader is for.
enum ShaderStage {
    SHADER_STAGE_VERTEX,
    SHADER_STAGE_FRAGMENT,
    SHADER_STAGE_COMPUTE,
    SHADER_STAGE_COUNT
};

namespace kilnShaders {

// Whether two stages can share one set of uniform bindings: no binding used by both as different types.
// UNIFORM_BINDING_TYPE_EMPTY (unused) goes with anything.
template <std::size_t A, std::size_t B>
constexpr bool uniformBindingsCompatible(const std::array<UniformBindingType, A> &a,
                                         const std::array<UniformBindingType, B> &b)
{
    for (std::size_t i = 0; i < A && i < B; i++) {
        if (a[i] != UNIFORM_BINDING_TYPE_EMPTY && b[i] != UNIFORM_BINDING_TYPE_EMPTY && a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

// The bindings of two stages combined: each binding is whatever one of them uses it as (see
// uniformBindingsCompatible), UNIFORM_BINDING_TYPE_EMPTY where neither does.
template <std::size_t A, std::size_t B>
constexpr std::array<UniformBindingType, (A > B ? A : B)> mergeUniformBindings(
    const std::array<UniformBindingType, A> &a, const std::array<UniformBindingType, B> &b)
{
    std::array<UniformBindingType, (A > B ? A : B)> merged{};
    for (std::size_t i = 0; i < merged.size(); i++) {
        UniformBindingType fromA = i < A ? a[i] : UNIFORM_BINDING_TYPE_EMPTY;
        UniformBindingType fromB = i < B ? b[i] : UNIFORM_BINDING_TYPE_EMPTY;
        merged[i] = fromA != UNIFORM_BINDING_TYPE_EMPTY ? fromA : fromB;
    }
    return merged;
}

// Uniform block sizes of two stages combined: the larger one at each binding, as a stage may declare only the start of
// a block the other stage reads more of.
template <std::size_t A, std::size_t B>
constexpr std::array<uint32_t, (A > B ? A : B)> mergeUniformBufferSizes(const std::array<uint32_t, A> &a,
                                                                       const std::array<uint32_t, B> &b)
{
    std::array<uint32_t, (A > B ? A : B)> merged{};
    for (std::size_t i = 0; i < merged.size(); i++) {
        uint32_t fromA = i < A ? a[i] : 0;
        uint32_t fromB = i < B ? b[i] : 0;
        merged[i] = fromA > fromB ? fromA : fromB;
    }
    return merged;
}

// "a + b" from two names, as a null terminated array.
template <std::size_t A, std::size_t B>
constexpr std::array<char, A + B + 2> joinNames(const char (&a)[A], const char (&b)[B])
{
    std::array<char, A + B + 2> joined{};
    std::size_t length = 0;
    for (std::size_t i = 0; i + 1 < A; i++) {
        joined[length++] = a[i];
    }
    for (char c : {' ', '+', ' '}) {
        joined[length++] = c;
    }
    for (std::size_t i = 0; i < B; i++) {
        joined[length++] = b[i];
    }
    return joined;
}

// A raster draw program's two reflected shaders together, e.g.
//   using Points = kilnShaders::RasterDrawShaders<kilnShaders::pointsVert, kilnShaders::pointsFrag>;
//   RasterDrawProgram program = Points::program();
//   program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
// The members match the shaders': uniformBindings, uniformBufferSizes and pushConstantSize cover both stages, as the
// program's do.
template <typename VertexShader, typename FragmentShader>
struct RasterDrawShaders {
    static_assert(VertexShader::stage == SHADER_STAGE_VERTEX, "the first shader must be a vertex shader");
    static_assert(FragmentShader::stage == SHADER_STAGE_FRAGMENT, "the second shader must be a fragment shader");
    static_assert(uniformBindingsCompatible(VertexShader::uniformBindings, FragmentShader::uniformBindings),
                  "the vertex and fragment shaders use a binding for different types of resources");

    using Program = RasterDrawProgram;
    // "<vertex shader file> + <fragment shader file>", e.g. "points.vert + points.frag".
    static constexpr auto nameStorage = joinNames(VertexShader::name, FragmentShader::name);
    static constexpr const char* name = nameStorage.data();

    static constexpr auto uniformBindings =
        mergeUniformBindings(VertexShader::uniformBindings, FragmentShader::uniformBindings);
    static constexpr auto uniformBufferSizes =
        mergeUniformBufferSizes(VertexShader::uniformBufferSizes, FragmentShader::uniformBufferSizes);
    static constexpr uint32_t pushConstantSize = VertexShader::pushConstantSize > FragmentShader::pushConstantSize
                                                     ? VertexShader::pushConstantSize
                                                     : FragmentShader::pushConstantSize;

    // The shaders, uniformBindings, pushConstantSize and the vertex shader's packedVertexLayout(), everything else
    // default. Replace vertexLayout when the vertex data is laid out differently, e.g. per instance data in a buffer of
    // its own or a vec4 input fed VERTEX_FORMAT_UNORM8X4 data.
    static RasterDrawProgram program()
    {
        RasterDrawProgram program{};
        program.vertexShader = VertexShader::shader;
        program.fragmentShader = FragmentShader::shader;
        program.uniformBindings = UniformBindings(uniformBindings.begin(), uniformBindings.end());
        program.pushConstantSize = pushConstantSize;
        program.vertexLayout = VertexShader::packedVertexLayout();
        return program;
    }
};

} // namespace kilnShaders

#endif //PIXELKILN_SHADERREFLECTION_H
