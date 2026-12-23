// ColorsRecomp: high-level emulation of the CRI Sofdec (SFD) movie player.
//
// Sonic Colors plays its opening/event movies through the statically
// recompiled CRI MWSFD/SFD middleware.  That middleware decodes MPEG-1 video
// and CRI ADX audio in guest code.  This layer intercepts the MWSFD calls made
// by CMoviePlayer, decodes the SFD video stream with a native MPEG-1 decoder,
// writes the frames directly into the game's GX RGBA8 texture buffer, and
// mixes the movie's ADX soundtrack into the existing native audio mixer.

#ifndef COLORS_MOVIE_HLE_H
#define COLORS_MOVIE_HLE_H

#include "core/cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

// Native movie audio hook called by audio_hle.c while generating the 48 kHz
// game mix.  Adds this slot's stereo samples into the float accumulator.
__attribute__((visibility("hidden"))) void colors_movie_hle_mix_audio(float* mix_l, float* mix_r, unsigned frames);

// MWSFD / SFD API entry points intercepted by the generated chunks.
__attribute__((visibility("hidden"))) bool colors_hle_movie_calc_work(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_create(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_destroy(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_set_sync_mode(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_set_audio_ch(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_set_out_vol(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_start_fname(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_pause(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_stop(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_get_stat(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_get_pa_stat(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_get_time(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_get_frame(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_set_out_size(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_convert_frame(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_rel_frame(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_init_fx(CPUState* cpu);
__attribute__((visibility("hidden"))) bool colors_hle_movie_finish_fx(CPUState* cpu);

#ifdef __cplusplus
}
#endif

#endif
