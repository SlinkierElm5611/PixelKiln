//
// Created by Stefan Balta on 2026-09-28.
//

#ifndef PIXELKILN_COMPAREOP_H
#define PIXELKILN_COMPAREOP_H

// How a new value is compared with the stored one: the test passes when `new <op> stored`. For the depth test, a
// fragment's depth against the depth target's: COMPARE_OP_LESS keeps the nearest fragment, COMPARE_OP_GREATER with
// DepthTarget::clearDepth = 0 is reversed depth (near = 1).
enum CompareOp {
    COMPARE_OP_NEVER,
    COMPARE_OP_LESS,
    COMPARE_OP_EQUAL,
    COMPARE_OP_LESS_OR_EQUAL,
    COMPARE_OP_GREATER,
    COMPARE_OP_NOT_EQUAL,
    COMPARE_OP_GREATER_OR_EQUAL,
    COMPARE_OP_ALWAYS,
    COMPARE_OP_COUNT
};

#endif //PIXELKILN_COMPAREOP_H
