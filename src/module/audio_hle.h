#ifndef COLORS_AUDIO_HLE_H
#define COLORS_AUDIO_HLE_H

#include "core/cpu.h"

// Handle a CRI Audio / game-sound cross-chunk guest call with high-level
// emulation.  Returns true when the call was fully handled.
bool colors_audio_hle_handle(CPUState* cpu, u32 address);

// Advance the native mixer from the CPU timebase.  Called once per module
// dispatch so audio stays locked to emulated time.
void colors_audio_hle_tick(CPUState* cpu);

// Current emulated CPU/CoreTiming tick count used for pacing HLE consumers.
unsigned long long colors_audio_hle_current_ticks(void);

#endif
