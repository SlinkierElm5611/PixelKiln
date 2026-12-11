# Turns the SPIR-V reflection of one shader (spirv-cross --reflect, JSON) into a C++ header describing it in PixelKiln's
# terms: a struct kilnShaders::<name> with the shader's SPIR-V as a Shader, its uniformBindings, uniform buffer sizes
# and pushConstantSize, plus localSize and a ComputeProgram for compute shaders and a packed vertex layout for vertex
# shaders (include/shaderReflection.h lists them all). Run by pixelkiln_add_shaders(... REFLECT ...), see
# pixelKilnShaders.cmake:
#
#   cmake -DREFLECTION=<name>.json -DHEADER=<name>.reflect.h -DSOURCE=<shader source> -P pixelKilnReflect.cmake
#
# The header includes <name>.h, glslc's -mfmt=c output, from the same directory. Shaders a PixelKiln program can't use
# (other stages, descriptor sets other than 0, descriptor arrays, separate images and samplers, non 2D images, vertex
# inputs no VertexFormat matches...) fail here, at build time, instead of when the program is loaded.
cmake_minimum_required(VERSION 3.28)

foreach(variable REFLECTION HEADER SOURCE)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "pixelKilnReflect.cmake: -D${variable}=... is missing")
    endif()
endforeach()
# A failed run must not leave the header of an earlier one behind.
file(REMOVE "${HEADER}")

get_filename_component(shaderName "${SOURCE}" NAME)
file(READ "${REFLECTION}" json)
string(JSON types ERROR_VARIABLE error GET "${json}" types)
if(error)
    set(types "{}")
endif()

function(fail)
    string(JOIN "" text ${ARGN})
    message(FATAL_ERROR "${SOURCE}: ${text}")
endfunction()

# Value at a path in the reflection (or in the JSON passed as `document`), empty when the path doesn't exist.
# Booleans come back as ON/OFF.
function(reflect_get out document)
    string(JSON value ERROR_VARIABLE error GET "${document}" ${ARGN})
    if(error)
        set(value "")
    endif()
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

# Number of entries of the array or object at a path, 0 when the path doesn't exist.
function(reflect_length out document)
    string(JSON value ERROR_VARIABLE error LENGTH "${document}" ${ARGN})
    if(error)
        set(value 0)
    endif()
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

# Bytes covered by a non struct, non array member: a scalar, vector or matrix as spirv-cross names them (float,
# uvec3, mat3x4, f16vec2, int64_t...). Matrices take matrixStride per column, or per row when row major.
function(reflect_plain_size out member)
    reflect_get(type "${member}" type)
    set(prefixes ";b;i;u;d;f16;i16;u16;i8;u8;i64;u64")
    set(widths "4;4;4;4;8;2;2;2;1;1;8;8")
    set(columns 1)
    if(type MATCHES "^(float|int|uint|bool)$")
        set(width 4)
        set(rows 1)
    elseif(type MATCHES "^(double|int64_t|uint64_t)$")
        set(width 8)
        set(rows 1)
    elseif(type MATCHES "^(float16_t|int16_t|uint16_t)$")
        set(width 2)
        set(rows 1)
    elseif(type MATCHES "^(int8_t|uint8_t)$")
        set(width 1)
        set(rows 1)
    elseif(type MATCHES "^(b|i|u|d|f16|i16|u16|i8|u8|i64|u64)?vec([234])$")
        list(FIND prefixes "${CMAKE_MATCH_1}" index)
        list(GET widths ${index} width)
        set(rows ${CMAKE_MATCH_2})
    elseif(type MATCHES "^(d|f16)?mat([234])(x([234]))?$")
        list(FIND prefixes "${CMAKE_MATCH_1}" index)
        list(GET widths ${index} width)
        set(columns ${CMAKE_MATCH_2})
        set(rows ${CMAKE_MATCH_2})
        if(CMAKE_MATCH_4)
            set(rows ${CMAKE_MATCH_4})
        endif()
    else()
        reflect_get(name "${member}" name)
        fail("can't tell the size of member '${name}' of type '${type}'")
    endif()
    if(columns EQUAL 1)
        math(EXPR size "${rows} * ${width}")
    else()
        reflect_get(matrixStride "${member}" matrix_stride)
        reflect_get(rowMajor "${member}" row_major)
        if(rowMajor)
            math(EXPR size "${rows} * ${matrixStride}")
        else()
            math(EXPR size "${columns} * ${matrixStride}")
        endif()
    endif()
    set(${out} ${size} PARENT_SCOPE)
endfunction()

# Bytes a struct type of the reflection covers: up to the end of its furthest member. This is how spirv-cross computes a
# uniform block's block_size, which it doesn't give for push constant blocks.
function(reflect_struct_size out typeId)
    reflect_length(memberCount "${types}" ${typeId} members)
    set(size 0)
    if(memberCount GREATER 0)
        math(EXPR last "${memberCount} - 1")
        foreach(m RANGE ${last})
            string(JSON member GET "${types}" ${typeId} members ${m})
            reflect_get(name "${member}" name)
            reflect_get(type "${member}" type)
            reflect_get(offset "${member}" offset)
            reflect_length(dimensions "${member}" array)
            string(JSON isStruct ERROR_VARIABLE notStruct TYPE "${types}" "${type}")
            if(dimensions GREATER 0)
                # array lists the dimensions innermost first, array_stride is the stride of the outermost one.
                math(EXPR outer "${dimensions} - 1")
                reflect_get(length "${member}" array ${outer})
                reflect_get(literal "${member}" array_size_is_literal ${outer})
                if(NOT literal)
                    fail("member '${name}' is an array sized by a specialization constant, "
                         "PixelKiln doesn't set specialization constants")
                endif()
                if(length EQUAL 0)
                    fail("member '${name}' is a runtime sized array, which a push constant block can't have")
                endif()
                reflect_get(stride "${member}" array_stride)
                math(EXPR memberSize "${stride} * ${length}")
            else()
                reflect_get(pointer "${member}" physical_pointer)
                if(pointer)
                    set(memberSize 8) # buffer_reference
                elseif(NOT notStruct)
                    reflect_struct_size(memberSize ${type})
                else()
                    reflect_plain_size(memberSize "${member}")
                endif()
            endif()
            math(EXPR end "${offset} + ${memberSize}")
            if(end GREATER size)
                set(size ${end})
            endif()
        endforeach()
    endif()
    set(${out} ${size} PARENT_SCOPE)
endfunction()

reflect_get(stage "${json}" entryPoints 0 mode)
set(stages vert frag comp)
set(stageEnums SHADER_STAGE_VERTEX SHADER_STAGE_FRAGMENT SHADER_STAGE_COMPUTE)
list(FIND stages "${stage}" stageIndex)
if(stageIndex EQUAL -1)
    fail("is a '${stage}' shader, PixelKiln programs have vertex, fragment and compute shaders")
endif()
list(GET stageEnums ${stageIndex} stageEnum)

# Descriptors: every entry of a top level array that has a binding. Index == binding number in set 0.
set(kinds ubos ssbos textures images)
set(bindingTypes UNIFORM_BINDING_TYPE_BUFFER UNIFORM_BINDING_TYPE_STORAGE_BUFFER UNIFORM_BINDING_TYPE_SAMPLER
                 UNIFORM_BINDING_TYPE_STORAGE_IMAGE)
set(kindNames "uniform buffer" "storage buffer" "sampler" "storage image")
set(bindingCount 0)
string(JSON categoryCount LENGTH "${json}")
math(EXPR lastCategory "${categoryCount} - 1")
foreach(c RANGE ${lastCategory})
    string(JSON category MEMBER "${json}" ${c})
    string(JSON categoryType TYPE "${json}" ${category})
    if(NOT categoryType STREQUAL "ARRAY")
        continue()
    endif()
    reflect_length(count "${json}" ${category})
    if(count EQUAL 0)
        continue()
    endif()
    math(EXPR last "${count} - 1")
    foreach(i RANGE ${last})
        string(JSON resource GET "${json}" ${category} ${i})
        reflect_get(binding "${resource}" binding)
        if(binding STREQUAL "")
            continue() # stage inputs/outputs, push constants, specialization constants...
        endif()
        reflect_get(name "${resource}" name)
        reflect_get(type "${resource}" type)
        reflect_get(descriptorSet "${resource}" set)
        set(what "binding ${binding} ('${name}')")
        if(descriptorSet AND NOT descriptorSet EQUAL 0)
            fail("${what} is in descriptor set ${descriptorSet}, PixelKiln binds everything in set 0")
        endif()
        list(FIND kinds ${category} kind)
        if(category STREQUAL "separate_images" OR category STREQUAL "separate_samplers")
            fail("${what} is a separate ${type}, PixelKiln binds images with their sampler: use a combined sampler2D")
        elseif(kind EQUAL -1)
            fail("${what} is a '${category}' resource, which PixelKiln doesn't support")
        endif()
        reflect_length(arrayDimensions "${resource}" array)
        if(arrayDimensions GREATER 0)
            fail("${what} is an array of descriptors, PixelKiln binds one resource per binding")
        endif()
        # PixelKiln images are viewed as single layer 2D images (pixelKilnImplResources.cpp) and its samplers have no
        # compare mode (SamplerDesc), so only these image types match what gets bound. Storage images can't be
        # multisampled (ImageDesc::samples).
        if(category STREQUAL "textures" AND NOT type MATCHES "^[iu]?sampler2D(MS)?$")
            fail("${what} has type ${type}, PixelKiln samplers are sampler2D, isampler2D, usampler2D "
                 "or their MS variants")
        endif()
        if(category STREQUAL "images" AND NOT type MATCHES "^[iu]?image2D$")
            fail("${what} has type ${type}, PixelKiln storage images are image2D, iimage2D or uimage2D")
        endif()
        if(DEFINED bindingKind_${binding} AND NOT bindingKind_${binding} EQUAL kind)
            fail("binding ${binding} is declared as two different kinds of resources")
        endif()
        set(bindingKind_${binding} ${kind})
        set(bindingName_${binding} "${name}")
        set(bindingSize_${binding} 0)
        if(category STREQUAL "ubos")
            reflect_get(bindingSize_${binding} "${resource}" block_size)
        endif()
        if(binding GREATER_EQUAL bindingCount)
            math(EXPR bindingCount "${binding} + 1")
        endif()
    endforeach()
endforeach()

reflect_length(pushConstantBlocks "${json}" push_constants)
set(pushConstantSize 0)
if(pushConstantBlocks GREATER 1)
    fail("has ${pushConstantBlocks} push constant blocks, a shader stage can have one")
elseif(pushConstantBlocks EQUAL 1)
    reflect_get(pushConstantType "${json}" push_constants 0 type)
    reflect_struct_size(pushConstantSize ${pushConstantType})
endif()

# Workgroup size. One set from a specialization constant (local_size_x_id) is that constant's default value, the
# only one PixelKiln runs with.
if(stage STREQUAL "comp")
    set(localSize)
    reflect_length(specializationConstants "${json}" specialization_constants)
    foreach(axis 0 1 2)
        reflect_get(size "${json}" entryPoints 0 workgroup_size ${axis})
        reflect_get(isSpecializationConstant "${json}" entryPoints 0 workgroup_size_is_spec_constant_id ${axis})
        if(isSpecializationConstant)
            set(id ${size})
            set(matches 0)
            if(specializationConstants GREATER 0)
                math(EXPR last "${specializationConstants} - 1")
                foreach(i RANGE ${last})
                    reflect_get(constantId "${json}" specialization_constants ${i} id)
                    if(constantId EQUAL id)
                        reflect_get(size "${json}" specialization_constants ${i} default_value)
                        math(EXPR matches "${matches} + 1")
                    endif()
                endforeach()
            endif()
            if(NOT matches EQUAL 1)
                fail("workgroup size ${axis} comes from specialization constant ${id}, whose default value is unclear "
                     "(${matches} constants with that id)")
            endif()
        endif()
        list(APPEND localSize ${size})
    endforeach()
endif()

# Vertex inputs as VertexAttributes in vertex buffer 0, in location order and tightly packed. A matrix takes one
# location per column and an array one per element, as in GLSL. Entries are "location:format:size:label" to sort.
set(vertexInputs)
if(stage STREQUAL "vert")
    reflect_length(inputCount "${json}" inputs)
    if(inputCount GREATER 0)
        math(EXPR last "${inputCount} - 1")
        foreach(i RANGE ${last})
            string(JSON input GET "${json}" inputs ${i})
            reflect_get(name "${input}" name)
            reflect_get(type "${input}" type)
            reflect_get(location "${input}" location)
            if(location STREQUAL "")
                fail("vertex input '${name}' has no location")
            endif()
            set(columns 1)
            if(type MATCHES "^(float|int|uint)$")
                string(TOUPPER "${type}" format)
                set(components 1)
            elseif(type MATCHES "^(|i|u)vec([234])$")
                if(CMAKE_MATCH_1 STREQUAL "i")
                    set(format INT)
                elseif(CMAKE_MATCH_1 STREQUAL "u")
                    set(format UINT)
                else()
                    set(format FLOAT)
                endif()
                set(components ${CMAKE_MATCH_2})
            elseif(type MATCHES "^mat([234])(x([234]))?$")
                set(format FLOAT)
                set(columns ${CMAKE_MATCH_1})
                set(components ${CMAKE_MATCH_1})
                if(CMAKE_MATCH_3)
                    set(components ${CMAKE_MATCH_3})
                endif()
            else()
                fail("vertex input '${name}' has type ${type}, which no VertexFormat matches: vertex inputs are float, "
                     "int or uint scalars, vectors or (float) matrices")
            endif()
            if(components GREATER 1)
                string(APPEND format ${components})
            endif()
            math(EXPR size "4 * ${components}")
            set(elements 1)
            reflect_length(dimensions "${input}" array)
            if(dimensions GREATER 0)
                math(EXPR lastDimension "${dimensions} - 1")
                foreach(d RANGE ${lastDimension})
                    reflect_get(length "${input}" array ${d})
                    math(EXPR elements "${elements} * ${length}")
                endforeach()
            endif()
            math(EXPR lastElement "${elements} - 1")
            math(EXPR lastColumn "${columns} - 1")
            foreach(e RANGE ${lastElement})
                foreach(c RANGE ${lastColumn})
                    math(EXPR attributeLocation "${location} + ${e} * ${columns} + ${c}")
                    set(label "${name}")
                    if(dimensions GREATER 0)
                        string(APPEND label "[${e}]")
                    endif()
                    if(columns GREATER 1)
                        string(APPEND label "[${c}]")
                    endif()
                    list(APPEND vertexInputs "${attributeLocation}:VERTEX_FORMAT_${format}:${size}:${label}")
                endforeach()
            endforeach()
        endforeach()
    endif()
    list(SORT vertexInputs COMPARE NATURAL)
endif()

# C++ names: simulate.comp -> kilnShaders::simulateComp, guard PIXELKILN_SHADER_SIMULATE_COMP_REFLECT_H.
string(MAKE_C_IDENTIFIER "${shaderName}" cName)
string(REPLACE "_" ";" pieces "${cName}")
set(identifier "")
foreach(piece IN LISTS pieces)
    if(piece STREQUAL "")
        continue()
    endif()
    if(identifier STREQUAL "")
        set(identifier "${piece}")
    else()
        string(SUBSTRING "${piece}" 0 1 first)
        string(SUBSTRING "${piece}" 1 -1 rest)
        string(TOUPPER "${first}" first)
        string(APPEND identifier "${first}${rest}")
    endif()
endforeach()
if(identifier MATCHES "^[0-9]")
    set(identifier "_${identifier}")
endif()
string(TOUPPER "PIXELKILN_SHADER_${cName}_REFLECT_H" guard)
# The file name as a C++ string literal.
string(REPLACE "\\" "\\\\" nameLiteral "${shaderName}")
string(REPLACE "\"" "\\\"" nameLiteral "${nameLiteral}")

set(bindingLines "")
set(sizeValues "")
if(bindingCount GREATER 0)
    math(EXPR last "${bindingCount} - 1")
    foreach(binding RANGE ${last})
        if(DEFINED bindingKind_${binding})
            list(GET bindingTypes ${bindingKind_${binding}} bindingType)
            list(GET kindNames ${bindingKind_${binding}} kindName)
            set(description "${bindingName_${binding}} (${kindName})")
        else()
            set(bindingType UNIFORM_BINDING_TYPE_EMPTY)
            set(description "unused")
        endif()
        # Comments line up after the longest type, UNIFORM_BINDING_TYPE_STORAGE_BUFFER.
        string(LENGTH "${bindingType}" length)
        math(EXPR padding "36 - ${length}")
        string(REPEAT " " ${padding} pad)
        string(APPEND bindingLines "        ${bindingType},${pad}// ${binding}: ${description}\n")
        if(DEFINED bindingSize_${binding})
            list(APPEND sizeValues ${bindingSize_${binding}})
        else()
            list(APPEND sizeValues 0)
        endif()
    endforeach()
    set(bindingsInitializer "{\n${bindingLines}    }")
else()
    set(bindingsInitializer "{}")
endif()
string(JOIN ", " sizeInitializer ${sizeValues})

set(header "// Generated by pixelkiln_add_shaders(... REFLECT ...) from ${shaderName}, do not edit.
// shaderReflection.h describes what it defines.
#ifndef ${guard}
#define ${guard}
#include <array>
#include <cstdint>

#include \"shaderReflection.h\"

namespace kilnShaders {

struct ${identifier} {
    static constexpr char name[] = \"${nameLiteral}\";
    static constexpr ShaderStage stage = ${stageEnum};

    static constexpr uint32_t spirv[] =
#include \"${shaderName}.h\"
    ;
    static constexpr Shader shader{spirv, sizeof(spirv)};

    // Index == binding number in descriptor set 0.
    static constexpr std::array<UniformBindingType, ${bindingCount}> uniformBindings${bindingsInitializer};
    // Bytes of the uniform block at each binding, as the shader declares it (std140), 0 for other bindings. The
    // CallBinding::size a call passes for it should be at least this.
    static constexpr std::array<uint32_t, ${bindingCount}> uniformBufferSizes{${sizeInitializer}};
    // Bytes the push_constant block covers, 0 without one.
    static constexpr uint32_t pushConstantSize = ${pushConstantSize};
")

if(stage STREQUAL "comp")
    string(JOIN ", " localSizeInitializer ${localSize})
    string(APPEND header "
    // local_size_x/y/z: invocations per workgroup, e.g. groupCountX = (width + localSize[0] - 1) / localSize[0].
    static constexpr std::array<uint32_t, 3> localSize{${localSizeInitializer}};

    using Program = ComputeProgram;
    static ComputeProgram program()
    {
        return {shader, UniformBindings(uniformBindings.begin(), uniformBindings.end()), pushConstantSize};
    }
")
endif()

if(stage STREQUAL "vert")
    list(LENGTH vertexInputs attributeCount)
    set(attributeLines "")
    set(offset 0)
    set(previousLocation -1)
    foreach(entry IN LISTS vertexInputs)
        string(REGEX MATCH "^([0-9]+):([A-Z0-9_]+):([0-9]+):(.*)$" unused "${entry}")
        set(location ${CMAKE_MATCH_1})
        set(format ${CMAKE_MATCH_2})
        set(size ${CMAKE_MATCH_3})
        set(label "${CMAKE_MATCH_4}")
        if(location EQUAL previousLocation)
            fail("vertex inputs share location ${location}, PixelKiln feeds one input per location")
        endif()
        set(previousLocation ${location})
        set(attribute "{${location}, 0, ${format}, ${offset}},")
        string(LENGTH "${attribute}" length)
        math(EXPR padding "36 - ${length}")
        if(padding LESS 1)
            set(padding 1)
        endif()
        string(REPEAT " " ${padding} pad)
        string(APPEND attributeLines "        ${attribute}${pad}// ${label}\n")
        math(EXPR offset "${offset} + ${size}")
    endforeach()
    if(attributeCount GREATER 0)
        set(attributesInitializer "{{\n${attributeLines}    }}")
        set(layoutBody "        VertexLayout layout;
        layout.buffers = {VertexBufferLayout{packedVertexStride}};
        layout.attributes.assign(packedVertexAttributes.begin(), packedVertexAttributes.end());
        return layout;")
    else()
        set(attributesInitializer "{}")
        set(layoutBody "        return {}; // no inputs, no vertex buffers")
    endif()
    string(APPEND header "
    // The inputs in location order, interleaved in vertex buffer 0 and tightly packed, in the format matching each
    // input's type. Vertex data laid out differently needs its own VertexLayout, e.g. per instance data in a buffer of
    // its own or a vec4 input fed VERTEX_FORMAT_UNORM8X4 data.
    static constexpr std::array<VertexAttribute, ${attributeCount}> packedVertexAttributes${attributesInitializer};
    static constexpr uint32_t packedVertexStride = ${offset};

    static VertexLayout packedVertexLayout()
    {
${layoutBody}
    }
")
endif()

string(APPEND header "};

} // namespace kilnShaders

#endif // ${guard}
")

file(WRITE "${HEADER}" "${header}")
