//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_FRONTFACE_H
#define PIXELKILN_FRONTFACE_H

// The winding of a front facing triangle as it lands in the targets, first row at the top (clip space y = -1 is the
// top row with the default viewport). A viewport with a negative height mirrors the image, and with it every
// triangle's winding. Decides which triangles CullMode removes and gl_FrontFacing.
enum FrontFace {
    FRONT_FACE_COUNTER_CLOCKWISE,
    FRONT_FACE_CLOCKWISE,
    FRONT_FACE_COUNT
};

#endif //PIXELKILN_FRONTFACE_H
