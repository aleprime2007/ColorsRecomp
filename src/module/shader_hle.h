// ColorsRecomp: high-level Shaders/vertex-transform HLE.
//
// Sonic Colors' NW4R lighting/model code runs a large software vertex
// interpolation loop on the guest CPU for every character shape.  The hot
// kernel at 0x8058D400 blends three-vector transform records per vertex with
// paired-single loads and writes the resulting positions (and optional
// normalized parameters) straight to the GX FIFO.  This layer replaces that
// kernel with an equivalent native implementation and stages the exact GX
// bytes in one pass.

#ifndef COLORS_SHADER_HLE_H
#define COLORS_SHADER_HLE_H

#include "hle_support.h"

__attribute__((visibility("hidden"))) bool colors_hle_shader_8058d400(CPUState* cpu);

#endif
