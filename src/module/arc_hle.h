// ColorsRecomp: native HLE for the NW4R ARC archive filesystem.
//
// The game's resource accessors read files and enumerate directories out of
// in-memory U8 archives through NintendoWare's ARC library.  The archive data
// itself stays in guest memory; these handlers replace the path traversal,
// directory iteration and file-info helpers with equivalent native C.

#ifndef COLORS_ARC_HLE_H
#define COLORS_ARC_HLE_H

#include "core/cpu.h"
#include <stdbool.h>

typedef bool (*ColorsArcHleHandler)(CPUState* cpu);

typedef struct ColorsArcHleEntry
{
  u32 address;
  ColorsArcHleHandler fn;
} ColorsArcHleEntry;

extern const ColorsArcHleEntry colors_arc_hle_entries[];
extern const unsigned colors_arc_hle_entry_count;

#endif
