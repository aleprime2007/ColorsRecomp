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

// Widescreen UI/HUD hooks for the queued quad renderer at 0x805EC784 /
// 0x805EC964.  They are only registered when the runtime enables the
// widescreen hack, and rewrite queued quad positions in place before the
// guest flushes them.
__attribute__((visibility("hidden"))) bool colors_hle_render2d_widescreen_enabled(void);
__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec60c(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec854(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec784(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec964(CPUState* cpu);

#endif
