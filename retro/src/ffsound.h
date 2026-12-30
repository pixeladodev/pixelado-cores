/* The sound of fast-forward at 2x (PA-EMU-028): the two runs' sound shortened to one run's length with its own pitch
 * (WSOLA: windows overlapped where they line up best), so nothing is chopped and nothing is raised an octave. */
#ifndef PX_FFSOUND_H
#define PX_FFSOUND_H
#include <stddef.h>
#include <stdint.h>

void px_ffs_reset(void);
/* takes |n| stereo frames and writes about n/2 into |out| (at most |cap|); returns how many */
size_t px_ffs_process(const int16_t *in, size_t n, int16_t *out, size_t cap);
/* leaving fast-forward: crossfades the stretch's tail into the first frames of |s| (silence for a plain fade out), in
 * place, and resets; frames not reached by the tail fade in from it */
void px_ffs_leave(int16_t *s, size_t n);
#endif
