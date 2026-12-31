// ColorsRecomp: shared helpers for native high-level emulation modules.

#ifndef COLORS_HLE_SUPPORT_H
#define COLORS_HLE_SUPPORT_H

#include "core/cpu.h"

#include <stdbool.h>
#include <stdint.h>

__attribute__((visibility("hidden"))) u8* colors_hle_guest_ptr(CPUState* cpu, u32 addr, u32 len);
__attribute__((visibility("hidden"))) bool colors_hle_gx_stream_ok(CPUState* cpu, u32* gx_out);
__attribute__((visibility("hidden"))) void colors_hle_stage_gx_bytes(CPUState* cpu, const u8* data, u32 len);
__attribute__((visibility("hidden"))) u32 colors_hle_fpr_f32_bits(CPUState* cpu, u8 reg);
// Current presentation surface size from the host runtime (backbuffer pixels).
__attribute__((visibility("hidden"))) bool colors_hle_screen_size(u32* width, u32* height);

#endif
