#ifndef PIXELKILN_REFLECTEDPROGRAM_H
#define PIXELKILN_REFLECTEDPROGRAM_H
#include <cstdint>
#include <type_traits>

#include "computeProgram.h"
#include "programCall.h"
#include "programType.h"
#include "rasterDrawProgram.h"

namespace kilnShaders::detail {
// Reflected shaders a program loads from: those with a Program description, a reflected compute shader or a
// RasterDrawShaders<Vertex, Fragment> (shaderReflection.h).
template <typename Shaders, typename = void>
struct IsProgramShaders : std::false_type {};
template <typename Shaders>
struct IsProgramShaders<Shaders, std::void_t<typename Shaders::Program>> : std::true_type {};
// Stands in for shaders that aren't, so only the static_assert below reports them.
struct NotProgramShaders {
    using Program = ComputeProgram;
};
} // namespace kilnShaders::detail

// A program PixelKiln::loadProgram loaded from reflected shaders: its handle, and calls already set up for it.
template <typename Shaders>
struct ReflectedProgram {
    static_assert(kilnShaders::detail::IsProgramShaders<Shaders>::value,
                  "programs load from a reflected compute shader (kilnShaders::<name>Comp) or from "
                  "kilnShaders::RasterDrawShaders<Vertex, Fragment>");
    // ComputeProgram or RasterDrawProgram.
    using Description = typename std::conditional_t<kilnShaders::detail::IsProgramShaders<Shaders>::value, Shaders,
                                                    kilnShaders::detail::NotProgramShaders>::Program;
    static constexpr bool isCompute = std::is_same_v<Description, ComputeProgram>;

    uint64_t handle = 0;
    uint32_t colorTargetCount = 0; // raster programs: their colorFormats.size()
    uint32_t vertexBufferCount = 0; // raster programs: their vertexLayout.buffers.size()

    // A call of this program, set up but for what it runs on: type, program, debugLabel (the shaders' file names), a
    // default CallBinding per uniform binding, and for raster programs a default ColorTarget per color format and a 0
    // vertex buffer handle per vertex buffer. Fill in the bindings' data or resources, the targets' images, the vertex
    // buffers and, for raster programs, what to draw.
    ProgramCall call() const
    {
        ProgramCall call{};
        call.type = isCompute ? PROGRAM_TYPE_COMPUTE : PROGRAM_TYPE_RASTER_DRAW;
        call.program = handle;
        call.debugLabel = Shaders::name;
        call.bindings.resize(Shaders::uniformBindings.size());
        call.colorTargets.resize(colorTargetCount);
        call.vertexBuffers.resize(vertexBufferCount);
        return call;
    }

    // Compute programs: call() with the fewest workgroups of Shaders::localSize invocations covering width x height x
    // depth invocations. When a size isn't a multiple of the workgroup size, the shader must skip the invocations past
    // it.
    ProgramCall callCovering(uint32_t width, uint32_t height = 1, uint32_t depth = 1) const
    {
        static_assert(isCompute, "callCovering is for compute programs, workgroups are a compute shader's");
        ProgramCall call = this->call();
        if constexpr (isCompute) { // only the static_assert reports raster programs
            call.groupCountX = groupsCovering(width, Shaders::localSize[0]);
            call.groupCountY = groupsCovering(height, Shaders::localSize[1]);
            call.groupCountZ = groupsCovering(depth, Shaders::localSize[2]);
        }
        return call;
    }

private:
    static uint32_t groupsCovering(uint32_t size, uint32_t groupSize)
    {
        return uint32_t((uint64_t(size) + groupSize - 1) / groupSize);
    }
};

#endif //PIXELKILN_REFLECTEDPROGRAM_H
