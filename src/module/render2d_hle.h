// ColorsRecomp: high-level 2D rendering HLE.
//
// Replaces the game's GX immediate-mode 2D primitive/sprite batch helpers with
// native vertex formatting and one-shot GX FIFO staging.

#ifndef COLORS_RENDER2D_HLE_H
#define COLORS_RENDER2D_HLE_H

#include "hle_support.h"

__attribute__((visibility("hidden"))) bool colors_hle_render2d_8011cea8(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_render2d_80138280(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_render2d_802defb4(CPUState* cpu);

#endif
