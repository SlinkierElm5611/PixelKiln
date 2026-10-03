//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_SCISSOR_H
#define PIXELKILN_SCISSOR_H
#include <cstdint>

// A draw only changes the pixels inside this rectangle, in pixels from the targets' top left corner. It must lie
// within the targets; a width or height of 0 draws nothing. Clearing (ColorTarget::clear, DepthTarget::clear) still
// covers whole targets.
struct Scissor {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

#endif //PIXELKILN_SCISSOR_H
