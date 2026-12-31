// ColorsRecomp: native HLE for the NW4R EF particle/effect runtime.
//
// Sonic Colors renders its effects through NintendoWare's EF library.  The
// particle draw path spends a large amount of guest CPU time updating TEV
// color registers, evaluating particle color curves and blending particle
// color pairs for every particle.  These hot kernels are self-contained
// enough to replace with native C while preserving the exact guest memory and
// GX FIFO output.

#ifndef COLORS_PARTICLE_HLE_H
#define COLORS_PARTICLE_HLE_H

#include "core/cpu.h"
#include <stdbool.h>

typedef bool (*ColorsParticleHleHandler)(CPUState* cpu);

typedef struct ColorsParticleHleEntry
{
  u32 address;
  ColorsParticleHleHandler fn;
} ColorsParticleHleEntry;

extern const ColorsParticleHleEntry colors_particle_hle_entries[];
extern const unsigned colors_particle_hle_entry_count;

#endif
