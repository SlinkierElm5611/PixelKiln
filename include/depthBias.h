//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_DEPTHBIAS_H
#define PIXELKILN_DEPTHBIAS_H

// Moves the depth of a draw's triangles before the depth test and write, e.g. so a decal doesn't fight with the
// surface it lies on (negative with COMPARE_OP_LESS: towards the viewer), or a shadow map doesn't shadow the surface
// it was rendered from (positive):
//   depth + constant * r + slope * m
// r is the smallest depth difference the depth format resolves (about 2^-16 for D16_UNORM, 2^(e - 23) for D32_FLOAT, e
// being the exponent of the triangle's largest depth), m the triangle's steepest depth change per pixel. The exact r
// differs a little between drivers, so leave some margin. A non-zero clamp limits the change to at most clamp (clamp
// > 0) or at least clamp (clamp < 0). All 0, the default, is no bias. Points and lines, and programs without a depth
// target, aren't biased.
struct DepthBias {
    float constant = 0.0f;
    float slope = 0.0f;
    float clamp = 0.0f; // non-zero needs the device's depthBiasClamp feature (every desktop and Apple GPU has it)
};

#endif //PIXELKILN_DEPTHBIAS_H
