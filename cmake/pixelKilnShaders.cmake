# pixelkiln_add_shaders(<target> [REFLECT] <shader>...)
#
# Compiles GLSL shaders into SPIR-V C arrays (glslc -mfmt=c) that can be #included as an array initializer:
#   static const uint32_t spirv[] =
#   #include "name.comp.h"
#   ;
#
# REFLECT also generates name.comp.reflect.h from the shader's SPIR-V reflection (spirv-cross, part of the Vulkan SDK,
# see pixelKilnReflect.cmake): a struct kilnShaders::nameComp with the shader, its uniformBindings, uniform buffer
# sizes, pushConstantSize, and for compute shaders a ready ComputeProgram, for vertex shaders a packed vertex layout.
# kilnShaders::RasterDrawShaders combines a vertex and a fragment shader into a RasterDrawProgram. include/
# shaderReflection.h describes them. Shaders a PixelKiln program can't use (descriptor sets other than 0, descriptor
# arrays, non 2D images...) fail the build.

# The Vulkan SDK puts spirv-cross next to glslc.
get_filename_component(PIXELKILN_GLSLC_DIRECTORY "${Vulkan_GLSLC_EXECUTABLE}" DIRECTORY)
find_program(PIXELKILN_SPIRV_CROSS spirv-cross HINTS "${PIXELKILN_GLSLC_DIRECTORY}" "$ENV{VULKAN_SDK}/bin"
             DOC "spirv-cross, used by pixelkiln_add_shaders(... REFLECT ...)")
unset(PIXELKILN_GLSLC_DIRECTORY)

function(pixelkiln_add_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "REFLECT" "" "")
    if(arg_REFLECT AND NOT PIXELKILN_SPIRV_CROSS)
        message(FATAL_ERROR "pixelkiln_add_shaders(${target} REFLECT ...) needs spirv-cross, which comes with the "
                            "Vulkan SDK: set PIXELKILN_SPIRV_CROSS to its path")
    endif()
    set(reflectScript ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/pixelKilnReflect.cmake)
    set(outputDir ${CMAKE_CURRENT_BINARY_DIR}/shaders)
    file(MAKE_DIRECTORY ${outputDir})
    foreach(shader ${arg_UNPARSED_ARGUMENTS})
        get_filename_component(name ${shader} NAME)
        set(source ${CMAKE_CURRENT_SOURCE_DIR}/${shader})
        set(output ${outputDir}/${name}.h)
        # Targets of one directory can share shaders, with or without REFLECT: the C array rule is the same for all of
        # them, and reflection is a rule of its own.
        add_custom_command(
            OUTPUT ${output}
            COMMAND Vulkan::glslc -mfmt=c -o ${output} ${source}
            DEPENDS ${source}
            VERBATIM)
        target_sources(${target} PRIVATE ${output})
        if(arg_REFLECT)
            set(spirv ${outputDir}/${name}.spv)
            set(reflection ${outputDir}/${name}.json)
            set(reflectHeader ${outputDir}/${name}.reflect.h)
            add_custom_command(
                OUTPUT ${reflectHeader} ${spirv} ${reflection}
                COMMAND Vulkan::glslc -o ${spirv} ${source}
                COMMAND ${PIXELKILN_SPIRV_CROSS} ${spirv} --reflect --output ${reflection}
                COMMAND ${CMAKE_COMMAND} -DREFLECTION=${reflection} -DHEADER=${reflectHeader} -DSOURCE=${source}
                        -P ${reflectScript}
                DEPENDS ${source} ${reflectScript}
                VERBATIM)
            target_sources(${target} PRIVATE ${reflectHeader})
        endif()
    endforeach()
    target_include_directories(${target} PRIVATE ${outputDir})
endfunction()
