/* Fast-forward's sound at 2x: half the length, the same pitch, no step larger than the tone's own. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "ffsound.h"

int main(void)
{
    enum { RATE = 32768, CHUNK = 1098, SECONDS = 4 };  /* two runs of gpSP's sound */
    static int16_t in[CHUNK * 2], out[CHUNK * 2];
    double phase = 0, last = 0, biggest = 0;
    long total_in = 0, total_out = 0, crossings = 0;
    int k, i, fails = 0;
    px_ffs_reset();
    for (k = 0; k < SECONDS * RATE / CHUNK; k++) {
        size_t n;
        for (i = 0; i < CHUNK; i++) in[2 * i] = in[2 * i + 1] = (int16_t)(9000 * sin(phase += 2 * 3.14159265358979 * 440 / RATE));
        n = px_ffs_process(in, CHUNK, out, CHUNK);
        total_in += CHUNK;
        total_out += (long)n;
        for (i = 0; i < (int)n; i++) {
            const double v = out[2 * i];
            if (fabs(v - last) > biggest && total_out > 2048) biggest = fabs(v - last);
            if (last < 0 && v >= 0) crossings++;
            last = v;
        }
    }
    /* leaving: the next normal sound joins without a step */
    for (i = 0; i < CHUNK; i++) in[2 * i] = in[2 * i + 1] = (int16_t)(9000 * sin(phase += 2 * 3.14159265358979 * 440 / RATE));
    px_ffs_leave(in, CHUNK);
    for (i = 0; i < CHUNK; i++) {
        if (fabs(in[2 * i] - last) > biggest) biggest = fabs(in[2 * i] - last);
        last = in[2 * i];
    }
    printf("ffsound: %ld in, %ld out, %.0f Hz, largest step %.0f\n", total_in, total_out,
           crossings * (double)RATE / total_out, biggest);
    if (labs(total_out - total_in / 2) > 1024) fails++;
    if (fabs(crossings * (double)RATE / total_out - 440) > 6) fails++;
    if (biggest > 9000 * 2 * 3.14159265 * 440 / RATE * 2.0) fails++;
    printf(fails ? "ffsound: FAILED\n" : "ffsound: all passed\n");
    return fails;
}
