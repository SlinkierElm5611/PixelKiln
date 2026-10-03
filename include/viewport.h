//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_VIEWPORT_H
#define PIXELKILN_VIEWPORT_H

// Where a draw lands in its targets, in pixels from their top left corner: clip space x -1..1 maps to x..x + width,
// y -1..1 to y..y + height (+y is down) and depth 0..1 to minDepth..maxDepth. It may reach past the targets, the part
// outside isn't drawn. A negative height flips the draw vertically, y then being its bottom edge: {0, h, w, -h} covers
// a w x h target with +y up (and mirrors every triangle's winding, see FrontFace). maxDepth < minDepth reverses depth.
// width > 0, height != 0, both at most the device's limit (at least 4096); minDepth and maxDepth within 0..1. Whole
// pixel coordinates are portable, some drivers (MoltenVK) round fractional ones.
struct Viewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float minDepth = 0.0f;
    float maxDepth = 1.0f;
};

#endif //PIXELKILN_VIEWPORT_H
