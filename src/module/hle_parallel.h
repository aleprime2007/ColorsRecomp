// ColorsRecomp: small persistent worker pool for compute-heavy HLE stages.
//
// Used by render HLE hashing and shader HLE vertex batches.  The pool is
// created lazily on the CPU thread and is only entered while the CPU thread is
// blocked inside an HLE call, so tasks may safely read guest memory and write
// disjoint output ranges.

#ifndef COLORS_HLE_PARALLEL_H
#define COLORS_HLE_PARALLEL_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*ColorsHleTaskFn)(void* user, uint32_t task_index,
                                uint32_t worker_index);

// Returns true when a worker pool is configured and available.
bool colors_hle_parallel_available(void);

// Run task_count tasks.  Small batches run inline; larger batches are split
// across the persistent workers and the caller.  Each task is executed once.
void colors_hle_parallel_tasks(uint32_t task_count, uint32_t min_parallel,
                               ColorsHleTaskFn fn, void* user);

#endif
