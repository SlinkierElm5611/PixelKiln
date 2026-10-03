//
// Created by Stefan Balta on 2026-09-21.
//

#ifndef PIXELKILN_CULLMODE_H
#define PIXELKILN_CULLMODE_H

// Which faces are front is RasterDrawProgram::frontFace / DrawState::frontFace, counter-clockwise by default.
enum CullMode {
    CULL_MODE_NONE,
    CULL_MODE_BACK,
    CULL_MODE_FRONT,
    CULL_MODE_COUNT
};

#endif //PIXELKILN_CULLMODE_H
