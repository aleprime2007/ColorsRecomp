/* Guards the seam between moderngekko/cpu_state.h and GXRuntime's core/cpu.h.
 *
 * Both headers define `struct CPUState` behind the shared guard DOLRECOMP_CPU_H,
 * so a translation unit sees whichever one it included first and the other is
 * silently skipped. That makes drift between them invisible at build time: it
 * surfaces only when a recompiled module is rejected at load, or -- worse, if the
 * ABI version happens to agree -- as fields read at the wrong offsets.
 *
 * This translation unit deliberately includes ONLY the GXRuntime header, then
 * checks it against the version macro that moderngekko/cpu_state.h publishes
 * separately. The two cannot both be included here; that is the point.
 */
#include "moderngekko/cpu_abi_version.h"

#include <core/cpu.h>

#include <stddef.h>

_Static_assert(GXRUNTIME_CPU_ABI_VERSION == MODERNGEKKO_CPU_ABI_VERSION,
               "GXRuntime and ModernGekko disagree on the CPU ABI version; the "
               "vendor/dolphin pin and include/moderngekko/cpu_state.h must move "
               "together");

/* The tail layout of ABI v2: the DolRecomp prefix is mirrored exactly, then
 * GXRuntime adds external_pointer and the downcount guest-cycle accumulator.
 * Generated code subtracts each block's cost from downcount, so the field must
 * exist and stay 8 bytes wide; anything after it moves too. */
_Static_assert(offsetof(CPUState, external_pointer) > offsetof(CPUState, ram_size),
               "external_pointer must remain a tail extension");
_Static_assert(offsetof(CPUState, downcount) > offsetof(CPUState, external_pointer),
               "downcount must follow external_pointer");
_Static_assert(sizeof(((CPUState*)0)->downcount) == 8u,
               "downcount is s64 in DolRecomp's generated-code prefix");
_Static_assert(offsetof(CPUState, exram) > offsetof(CPUState, downcount),
               "exram must follow downcount");
_Static_assert(offsetof(CPUState, exram_size) > offsetof(CPUState, exram),
               "exram_size must follow exram");

/* The prefix generated code indexes directly. */
_Static_assert(offsetof(CPUState, gpr) == 0,
               "generated code expects CPUState.gpr at offset 0");
_Static_assert(offsetof(CPUState, fpr) > offsetof(CPUState, gpr),
               "CPUState register prefix order changed");

int main(void)
{
    /* Everything here is checked at compile time. */
    return 0;
}
