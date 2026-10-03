//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_COLORCOMPONENT_H
#define PIXELKILN_COLORCOMPONENT_H
#include <cstdint>

// Channels of a color target, combined into a ColorComponentFlags write mask: a draw only writes the channels in its
// colorWriteMask, the others keep their contents (0 writes none). Channels a format doesn't have are ignored. Clearing
// (ColorTarget::clear) always writes every channel.
enum ColorComponent {
    COLOR_COMPONENT_R = 1 << 0,
    COLOR_COMPONENT_G = 1 << 1,
    COLOR_COMPONENT_B = 1 << 2,
    COLOR_COMPONENT_A = 1 << 3,
    COLOR_COMPONENT_ALL = COLOR_COMPONENT_R | COLOR_COMPONENT_G | COLOR_COMPONENT_B | COLOR_COMPONENT_A
};

typedef uint32_t ColorComponentFlags;

#endif //PIXELKILN_COLORCOMPONENT_H
