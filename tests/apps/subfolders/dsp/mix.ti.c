/* Two loops for build_app.py --loops: one cl6x software-pipelines, one with a call it can't. */
#include <stdint.h>

float squash(float v);    /* dsp/gain.cpp: in another file, so the call stays in the loop */

void apply_gain(float *restrict x, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) x[i] *= 0.5f;
}

void apply_gain_calls(float *x, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) x[i] = squash(x[i]);
}
