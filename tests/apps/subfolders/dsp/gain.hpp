#pragma once
#include <stdint.h>

#define GAIN_EXPECTED 3    // enaga-app.json gives dsp/gain.cpp -DGAIN=3

int gain_factor();
extern "C" void apply_gain(float *x, uint32_t n);         // dsp/mix.ti.c
extern "C" void apply_gain_calls(float *x, uint32_t n);   // its loop with a call in it: never pipelined
