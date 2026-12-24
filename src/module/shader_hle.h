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

#include "core/cpu.h"

#include <stdbool.h>
#include <stdint.h>

__attribute__((visibility("hidden"))) bool colors_hle_shader_8058d400(CPUState* cpu);

// Helpers provided by batch_dispatch.c so the shader HLE shares guest-memory
// validation and the GX staging path used by the rest of the native module.
__attribute__((visibility("hidden"))) u8* colors_shader_guest_ptr(CPUState* cpu, u32 addr, u32 len);
__attribute__((visibility("hidden"))) bool colors_shader_gx_stream_ok(CPUState* cpu, u32* gx_out);
__attribute__((visibility("hidden"))) void colors_shader_gx_stage_bytes(CPUState* cpu, const u8* data, u32 len);

#endif
