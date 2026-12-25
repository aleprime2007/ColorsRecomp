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

#endif
