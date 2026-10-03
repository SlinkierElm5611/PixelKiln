//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_DRAWSTATE_H
#define PIXELKILN_DRAWSTATE_H
#include <optional>

#include "blendEquation.h"
#include "colorComponent.h"
#include "compareOp.h"
#include "cullMode.h"
#include "depthBias.h"
#include "frontFace.h"
#include "primitiveTopology.h"

// A raster draw call's changes to its program's draw state (ProgramCall::drawState). Each field stands for the
// RasterDrawProgram field of the same name (see there for what it does): unset, the default, the call uses the
// program's value; set, it replaces it for this call only, the next call starts from the program's again. Designated
// initializers must name fields in this order: DrawState{.depthTest = false, .blendEnable = true}.
// A default DrawState draws exactly as the program was loaded. Set fields are always validated; depth fields are then
// ignored for programs without a depth target and blending for programs without color targets, like the program's own.
//
// (pipeline): compiled into the pipeline rather than set with the draw. The first call using a combination of these
// that its program hasn't drawn with yet compiles another pipeline (once, milliseconds or more on some drivers), kept
// until the program is unloaded. Set them on the program instead when most of its calls use them: the program's own
// combination is compiled when it is loaded. Changing any other field costs nothing.
struct DrawState {
    std::optional<PrimitiveTopology> topology = std::nullopt; // only within its kind: points, lines or triangles
    std::optional<CullMode> cullMode = std::nullopt;
    std::optional<FrontFace> frontFace = std::nullopt;
    std::optional<bool> depthTest = std::nullopt;
    std::optional<bool> depthWrite = std::nullopt;
    std::optional<CompareOp> depthCompare = std::nullopt;
    std::optional<DepthBias> depthBias = std::nullopt;
    std::optional<bool> blendEnable = std::nullopt; // (pipeline)
    std::optional<BlendEquation> blendEquation = std::nullopt; // (pipeline) only used while blending is on
    std::optional<ColorComponentFlags> colorWriteMask = std::nullopt; // (pipeline)
    std::optional<bool> alphaToCoverage = std::nullopt; // (pipeline)
};

#endif //PIXELKILN_DRAWSTATE_H
