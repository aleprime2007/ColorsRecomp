// ColorsRecomp: high-level Rendering HLE.
//
// Intercepts the game's high-level NW4R/G3D model draw submission
// (`Draw1Mat1ShpDirectly`) and replaces repeated draws with compiled native
// draw records.  A draw record contains the exact GX FIFO command stream and
// the guest shadow-state updates produced by the first execution, plus the
// guest-cycle charge for timing.  Matching later draws replay those records
// directly from native code, bypassing the recompiled renderer.
#ifndef COLORS_RENDER_HLE_H
#define COLORS_RENDER_HLE_H

#define COLORS_RENDER_HLE_ENTRY 0x805AC270u

#include "generated.h"

#include <stdbool.h>
#include <stdint.h>

void colors_render_hle_init(int enabled);
void colors_render_hle_shutdown(void);

// Optimizer-injected call-site hooks around selected high-level renderer
// entries.
int colors_render_hle_try_call(CPUState* ctx, u32 address);
void colors_render_hle_guest_begin(CPUState* ctx, u32 address);
void colors_render_hle_guest_end(CPUState* ctx, u32 address, bool completed);
void colors_render_hle_poll(CPUState* ctx);
void colors_render_hle_sync(CPUState* ctx);

// Record guest writes performed by native HLE helpers (which bypass the
// generated memory-access journal) while a draw is being compiled.
void colors_render_hle_note_write(CPUState* ctx, u32 addr, u32 len);
void colors_render_hle_note_ptr(CPUState* ctx, const u8* p, u32 len);
void colors_render_hle_batch_end(CPUState* ctx);
void colors_render_hle_resume(CPUState* ctx, u32 address);


// GX staging hooks (batch_dispatch.c): capture guest GX output while a draw
// is being compiled and emit cached command streams during replay.
extern int colors_render_hle_capturing;
void colors_render_hle_gx_capture_bytes(const u8* data, u32 len);
void colors_render_hle_gx_capture_value(u32 value, u32 size);
void colors_render_hle_set_gx_emitter(void (*emit)(CPUState*, const u8*, u32));

int colors_render_hle_dispatch_enter(CPUState* ctx, u32 address);
#endif
