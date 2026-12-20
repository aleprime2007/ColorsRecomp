#ifndef COLORS_CPK_HLE_H
#define COLORS_CPK_HLE_H

#include "core/cpu.h"

// Handle a cross-chunk guest call at `address` with high-level emulation.
// Returns true when the call was fully emulated.
bool colors_cpk_hle_handle(CPUState* cpu, u32 address);

#endif
