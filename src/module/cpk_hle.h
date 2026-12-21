#ifndef COLORS_CPK_HLE_H
#define COLORS_CPK_HLE_H

#include "core/cpu.h"
#include <stdint.h>

// Handle a cross-chunk guest call at `address` with high-level emulation.
// Returns true when the call was fully emulated.
bool colors_cpk_hle_handle(CPUState* cpu, u32 address);

// Host-side helpers used by the game-audio HLE layer to read files from the
// game's CPK/loose tree and enumerate cue-sheet paths.
#ifdef __cplusplus
extern "C" {
#endif
bool colors_cpk_hle_read_file(const char* path, uint8_t** out_data, uint32_t* out_len);
uint32_t colors_cpk_hle_list_files(const char* suffix, char* out_names, uint32_t cap);
#ifdef __cplusplus
}
#endif

#endif
