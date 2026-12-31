// ColorsRecomp: native HLE for player physics, states and flag helpers.
//
// The player/state objects are C++ classes with a large number of tiny
// accessors and flag mutators called on every gameplay frame.  Replacing the
// hot self-contained ones (flag words, state/owner field reads, plain vector
// copies and setters) with native C avoids the generic block dispatch while
// keeping the guest object layout and all observable memory writes intact.

#ifndef COLORS_PLAYER_HLE_H
#define COLORS_PLAYER_HLE_H

#include "core/cpu.h"
#include <stdbool.h>

typedef bool (*ColorsPlayerHleHandler)(CPUState* cpu);

typedef struct ColorsPlayerHleEntry
{
  u32 address;
  ColorsPlayerHleHandler fn;
} ColorsPlayerHleEntry;

extern const ColorsPlayerHleEntry colors_player_hle_entries[];
extern const unsigned colors_player_hle_entry_count;

// Result-screen movement handling.  The result screen spawns its own player
// actor but should only allow 2D movement, so the player HLE records the
// stage-goal/result-actor lifecycle and blocks the forward/back input axis at
// the source, preserving screen left/right movement regardless of the
// diorama's world orientation.
void colors_player_hle_set_result_screen(bool active);
bool colors_player_hle_result_screen_active(void);

#endif
