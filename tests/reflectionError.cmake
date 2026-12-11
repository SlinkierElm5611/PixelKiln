# Checks that pixelKilnReflect.cmake rejects a shader a PixelKiln program can't use, with the error named on the
# shader's first line: "// Expected error: <text>". The shader itself must be valid, glslc compiles it.
# tests/CMakeLists.txt runs this once per shader in shaders/reflectionErrors:
#
#   cmake -DSHADER=<shader> -DGLSLC=<glslc> -DSPIRV_CROSS=<spirv-cross> -DGENERATOR=<pixelKilnReflect.cmake>
#         -DWORK_DIR=<directory for the intermediate files> -P reflectionError.cmake
cmake_minimum_required(VERSION 3.28)

foreach(variable SHADER GLSLC SPIRV_CROSS GENERATOR WORK_DIR)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "reflectionError.cmake: -D${variable}=... is missing")
    endif()
endforeach()

file(STRINGS "${SHADER}" expected LIMIT_COUNT 1 REGEX "^// Expected error: ")
if(NOT expected)
    message(FATAL_ERROR "${SHADER} must start with a line // Expected error: <text>")
endif()
string(REGEX REPLACE "^// Expected error: " "" expected "${expected}")

get_filename_component(name "${SHADER}" NAME)
file(MAKE_DIRECTORY "${WORK_DIR}")
set(spirv "${WORK_DIR}/${name}.spv")
set(reflection "${WORK_DIR}/${name}.json")
set(header "${WORK_DIR}/${name}.reflect.h")

execute_process(COMMAND "${GLSLC}" -o "${spirv}" "${SHADER}" RESULT_VARIABLE result ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "glslc rejects ${name}, the test needs a valid shader:\n${output}")
endif()
execute_process(COMMAND "${SPIRV_CROSS}" "${spirv}" --reflect --output "${reflection}"
                RESULT_VARIABLE result ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "spirv-cross failed on ${name}:\n${output}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -DREFLECTION=${reflection} -DHEADER=${header} -DSOURCE=${SHADER}
                        -P "${GENERATOR}"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(result EQUAL 0)
    message(FATAL_ERROR "the generator accepted ${name}, expected it to fail with: ${expected}")
endif()
if(EXISTS "${header}")
    message(FATAL_ERROR "the generator failed on ${name} but left ${header} behind")
endif()
# CMake wraps long messages over indented lines.
string(REGEX REPLACE "[ \t\r\n]+" " " flatOutput "${output}")
string(FIND "${flatOutput}" "${expected}" found)
if(found EQUAL -1)
    message(FATAL_ERROR "the generator rejected ${name} with another error than expected (${expected}):\n${output}")
endif()
message(STATUS "${name} rejected as expected: ${expected}")
