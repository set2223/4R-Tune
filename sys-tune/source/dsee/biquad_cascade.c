/* Local experiment based on DSEE_HX_RE v1.1.3, 19ea23235ba21527ec580eed6d4250f0fd41332c.
   Keep the float state and rounding points in common/ext80/ext80.c. */
#include "band_frame.h"
#include "mem_io.h"

#include <float.h>

_Static_assert(FLT_RADIX == 2 && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024 &&
               sizeof(double) == 8, "IEEE 754 binary64 required");

void dsx_biquad_cascade(uint8_t *mem, uint32_t block, float *src, float *dst,
                        float *state)
{
    const float *cp = dsx_F(mem, *(uint32_t *)(mem + block));
    const double gain = *(float *)(mem + block + 4);
    const int n = (int)(*(uint32_t *)(mem + block + 12) << 7);
    const int sections = (int)(*(uint32_t *)(mem + block + 8) / 4);
    for (int i = 0; i < n; ++i)
        dst[i] = (float)((double)src[i] * gain);

    for (int s = 0; s < sections; ++s) {
        const double c0 = cp[4 * s], c1 = cp[4 * s + 1];
        const double c2 = cp[4 * s + 2], c3 = cp[4 * s + 3];
        float x1 = state[2 * s], x2 = state[2 * s + 1];
        for (int i = 0; i < n; ++i) {
            const double w = ((double)dst[i] - c2 * x1) - c3 * x2;
            float wf = (float)w;
            if ((double)wf > -1.0e-40 && (double)wf < 1.0e-40)
                wf = 0.f;
            dst[i] = (float)((c0 * x1 + (double)wf) + c1 * x2);
            x2 = x1;
            x1 = wf;
        }
        state[2 * s] = x1;
        state[2 * s + 1] = x2;
    }
}
