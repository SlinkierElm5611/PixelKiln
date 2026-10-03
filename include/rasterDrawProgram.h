//
// Created by Stefan Balta on 2026-09-21.
//

#ifndef PIXELKILN_RASTERDRAWPROGRAM_H
#define PIXELKILN_RASTERDRAWPROGRAM_H
#include <vector>

#include "blendEquation.h"
#include "colorComponent.h"
#include "compareOp.h"
#include "cullMode.h"
#include "depthBias.h"
#include "frontFace.h"
#include "imageFormat.h"
#include "primitiveTopology.h"
#include "shader.h"
#include "uniformBindings.h"
#include "vertexLayout.h"

// Shaders, bindings, vertex layout and target formats/samples are what the program is. Its draw state (topology,
// cullMode, blendEnable, depthTest, depthWrite, alphaToCoverage, frontFace, depthCompare, depthBias, blendEquation,
// colorWriteMask) is the default of its calls: ProgramCall::drawState can change any of it for one call (see
// DrawState). The defaults are PixelKiln's behaviour from before draw state could be chosen.
struct RasterDrawProgram {
    Shader vertexShader;
    Shader fragmentShader;
    UniformBindings uniformBindings; // visible to the vertex and fragment stages
    uint32_t pushConstantSize = 0; // bytes visible to the vertex and fragment stages as a push_constant block
    VertexLayout vertexLayout;
    // Calls can switch to another topology of the same kind (points, lines or triangles), e.g. list <-> strip.
    // POINT_LIST needs a vertex shader writing gl_PointSize.
    PrimitiveTopology topology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    CullMode cullMode = CULL_MODE_NONE;
    // blendEquation on every color target, whose formats must all support blending on this device.
    bool blendEnable = false;
    std::vector<ImageFormat> colorFormats; // one per color target
    ImageFormat depthFormat = IMAGE_FORMAT_UNDEFINED; // UNDEFINED means no depth target
    bool depthTest = true; // compare op depthCompare, only used when depthFormat is set (like every depth field)
    bool depthWrite = true; // only where the depth test is on and passes: depthCompare ALWAYS writes everywhere
    uint32_t samples = 1; // samples per pixel of every target (ImageDesc::samples), more than 1 for MSAA
    bool alphaToCoverage = false; // the alpha of color output 0 decides how many samples a fragment covers
    FrontFace frontFace = FRONT_FACE_COUNTER_CLOCKWISE;
    CompareOp depthCompare = COMPARE_OP_LESS;
    DepthBias depthBias{}; // none
    BlendEquation blendEquation{}; // BLEND_EQUATION_ALPHA, only used while blending is on
    ColorComponentFlags colorWriteMask = COLOR_COMPONENT_ALL; // every color target
};

#endif //PIXELKILN_RASTERDRAWPROGRAM_H
