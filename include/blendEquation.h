//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_BLENDEQUATION_H
#define PIXELKILN_BLENDEQUATION_H

// Scales the fragment shader's output (src) or the color target's current contents (dst) before BlendOp combines them.
enum BlendFactor {
    BLEND_FACTOR_ZERO,
    BLEND_FACTOR_ONE,
    BLEND_FACTOR_SRC_COLOR,
    BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
    BLEND_FACTOR_DST_COLOR,
    BLEND_FACTOR_ONE_MINUS_DST_COLOR,
    BLEND_FACTOR_SRC_ALPHA,
    BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
    BLEND_FACTOR_DST_ALPHA,           // 1 for formats without alpha
    BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
    BLEND_FACTOR_CONSTANT,            // ProgramCall::blendConstant: its rgb for the color factors, its a for alpha
    BLEND_FACTOR_ONE_MINUS_CONSTANT,
    BLEND_FACTOR_SRC_ALPHA_SATURATE,  // min(src alpha, 1 - dst alpha) for the color factors, 1 for alpha
    BLEND_FACTOR_COUNT
};

enum BlendOp {
    BLEND_OP_ADD,              // src * srcFactor + dst * dstFactor
    BLEND_OP_SUBTRACT,         // src * srcFactor - dst * dstFactor
    BLEND_OP_REVERSE_SUBTRACT, // dst * dstFactor - src * srcFactor
    BLEND_OP_MIN,              // min(src, dst), the factors are ignored
    BLEND_OP_MAX,              // max(src, dst), the factors are ignored
    BLEND_OP_COUNT
};

// How blending combines a draw's color with a color target's contents, while blending is on (blendEnable):
//   result.rgb = colorOp(src.rgb * srcColor, dst.rgb * dstColor)
//   result.a   = alphaOp(src.a * srcAlpha, dst.a * dstAlpha)
// UNORM and SRGB targets clamp to 0..1 (SRGB blends in linear space), float targets don't clamp. Integer targets
// (R32_UINT) aren't blended. The default is straight (not premultiplied) alpha "over", PixelKiln's only blending before
// blend equations could be chosen.
struct BlendEquation {
    BlendFactor srcColor = BLEND_FACTOR_SRC_ALPHA;
    BlendFactor dstColor = BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    BlendOp colorOp = BLEND_OP_ADD;
    BlendFactor srcAlpha = BLEND_FACTOR_ONE;
    BlendFactor dstAlpha = BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    BlendOp alphaOp = BLEND_OP_ADD;
};

// Common equations. ALPHA is the default; PREMULTIPLIED_ALPHA is "over" for colors already multiplied by their alpha;
// ADDITIVE adds src to dst (glow, particles), BlendEquation{BLEND_FACTOR_SRC_ALPHA, BLEND_FACTOR_ONE} weights src by
// its alpha first; MULTIPLY darkens dst by src (tinting, shadows).
inline constexpr BlendEquation BLEND_EQUATION_ALPHA{};
inline constexpr BlendEquation BLEND_EQUATION_PREMULTIPLIED_ALPHA{BLEND_FACTOR_ONE, BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                                                  BLEND_OP_ADD, BLEND_FACTOR_ONE,
                                                                  BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, BLEND_OP_ADD};
inline constexpr BlendEquation BLEND_EQUATION_ADDITIVE{BLEND_FACTOR_ONE, BLEND_FACTOR_ONE, BLEND_OP_ADD,
                                                       BLEND_FACTOR_ONE, BLEND_FACTOR_ONE, BLEND_OP_ADD};
inline constexpr BlendEquation BLEND_EQUATION_MULTIPLY{BLEND_FACTOR_DST_COLOR, BLEND_FACTOR_ZERO, BLEND_OP_ADD,
                                                       BLEND_FACTOR_ZERO, BLEND_FACTOR_ONE, BLEND_OP_ADD};

#endif //PIXELKILN_BLENDEQUATION_H
