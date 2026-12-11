/* SPDX-License-Identifier: MIT */
/* The FFT: a real transform of size N done as a complex one of N / 2 (the even samples as real parts, the odd as
 * imaginary), then split into the real transform's bins. The complex transform is radix 2, decimation in time,
 * in place on interleaved re, im pairs; the table holds e^(-2 pi i k / N) for k < N / 2, which serves both: the
 * complex transform's twiddles are its even entries. The bit-reversed order of N / 2 points is kept too. */
#include <enaga/dsp.h>

int enaga_fft_init(enaga_fft *f, float *memory, int size) {
    const int m = size / 2;
    int k, bits = 0;
    if (size < ENAGA_FFT_MIN || size > ENAGA_FFT_MAX || (size & (size - 1))) return -1;
    f->table = memory;
    f->order = (uint16_t *)(memory + size);
    f->size = size;
    for (k = 0; k < m; k++) {
        const float t = (float)k / (float)size;
        memory[2 * k] = enaga_cos_turns(t);
        memory[2 * k + 1] = -enaga_sin_turns(t);
    }
    while ((1 << bits) < m) bits++;
    for (k = 0; k < m; k++) {
        int r = 0, b;
        for (b = 0; b < bits; b++) r |= ((k >> b) & 1) << (bits - 1 - b);
        f->order[k] = (uint16_t)r;
    }
    return 0;
}

/* The complex transform of m points in place, forward (e^-i). The table's twiddles for m points are every
 * second entry. Each stage runs its butterflies in whichever loop is longer, over the twiddles or over the
 * groups, so cl6x's pipelined loops are long enough to pay. */
static void complex_fft(float *restrict z, int m, const float *restrict table, const uint16_t *restrict order) {
    int i, len;
    for (i = 0; i < m; i++) {                   /* bit-reversed order */
        const int j = order[i];
        if (i < j) {
            const float re = z[2 * i], im = z[2 * i + 1];
            z[2 * i] = z[2 * j];
            z[2 * i + 1] = z[2 * j + 1];
            z[2 * j] = re;
            z[2 * j + 1] = im;
        }
    }
    for (len = 2; len <= m; len <<= 1) {
        const int half = len >> 1, groups = m / len, step = 2 * 2 * groups;   /* floats between its twiddles */
        int j, g;
        if (half >= groups) {
            for (g = 0; g < m; g += len) {
                float *restrict a = z + 2 * g, *restrict b = z + 2 * (g + half);
                for (j = 0; j < half; j++) {
                    const float wr = table[j * step], wi = table[j * step + 1];
                    const float br = b[2 * j] * wr - b[2 * j + 1] * wi, bi = b[2 * j] * wi + b[2 * j + 1] * wr;
                    const float ar = a[2 * j], ai = a[2 * j + 1];
                    a[2 * j] = ar + br;
                    a[2 * j + 1] = ai + bi;
                    b[2 * j] = ar - br;
                    b[2 * j + 1] = ai - bi;
                }
            }
        } else {
            for (j = 0; j < half; j++) {
                const float wr = table[j * step], wi = table[j * step + 1];
                float *restrict a = z + 2 * j, *restrict b = z + 2 * (j + half);
                for (g = 0; g < groups; g++) {
                    const int at = 2 * g * len;
                    const float br = b[at] * wr - b[at + 1] * wi, bi = b[at] * wi + b[at + 1] * wr;
                    const float ar = a[at], ai = a[at + 1];
                    a[at] = ar + br;
                    a[at + 1] = ai + bi;
                    b[at] = ar - br;
                    b[at + 1] = ai - bi;
                }
            }
        }
    }
}

void enaga_fft_forward(const enaga_fft *f, const float *in, float *out) {
    const int n = f->size, m = n / 2;
    const float *table = f->table;
    int k;
    if (out != in)
        for (k = 0; k < n; k++) out[k] = in[k];
    complex_fft(out, m, table, f->order);
    {                                           /* bins 0 and m from Z[0] */
        const float re = out[0], im = out[1];
        out[0] = re + im;
        out[1] = re - im;
    }
    /* X[k] = E + W^k O, with E = (Z[k] + conj Z[m - k]) / 2 and O = (Z[k] - conj Z[m - k]) / 2i; k and m - k in
     * one step, since each needs the other's Z. up walks k upwards, down m - k downwards: they never meet below
     * m / 2, so they can be restrict and the loop pipelines. Bin m / 2 is conj Z[m / 2]. */
    {
        float *restrict up = out + 2, *restrict down = out + 2 * (m - 1);
        const float *restrict w = table + 2;
        for (k = 1; k < m / 2; k++) {
            const float zr = up[0], zi = up[1], yr = down[0], yi = down[1];
            const float er = 0.5f * (zr + yr), ei = 0.5f * (zi - yi);
            const float or_ = 0.5f * (zi + yi), oi = -0.5f * (zr - yr);
            const float wr = w[0], wi = w[1];
            const float tr = wr * or_ - wi * oi, ti = wr * oi + wi * or_;
            up[0] = er + tr;
            up[1] = ei + ti;
            down[0] = er - tr;                  /* bin m - k: E and O conjugated, W^(m-k) = -conj W^k */
            down[1] = -ei + ti;
            up += 2;
            down -= 2;
            w += 2;
        }
        out[m + 1] = -out[m + 1];
    }
}

void enaga_fft_inverse(const enaga_fft *f, const float *in, float *out) {
    const int n = f->size, m = n / 2;
    const float *table = f->table;
    const float scale = 1.0f / (float)m;
    int k;
    if (out != in)
        for (k = 0; k < n; k++) out[k] = in[k];
    {
        const float x0 = out[0], xm = out[1];
        out[0] = 0.5f * (x0 + xm);
        out[1] = 0.5f * (x0 - xm);
    }
    /* Z[k] = E + i O, with E = (X[k] + conj X[m - k]) / 2 and O = (X[k] - conj X[m - k]) / 2 x conj W^k; as the
     * forward one, two pointers, and Z[m / 2] = conj X[m / 2]. */
    {
        float *restrict up = out + 2, *restrict down = out + 2 * (m - 1);
        const float *restrict w = table + 2;
        for (k = 1; k < m / 2; k++) {
            const float xr = up[0], xi = up[1], yr = down[0], yi = down[1];
            const float er = 0.5f * (xr + yr), ei = 0.5f * (xi - yi);
            const float dr = 0.5f * (xr - yr), di = 0.5f * (xi + yi);
            const float wr = w[0], wi = -w[1];
            const float or_ = dr * wr - di * wi, oi = dr * wi + di * wr;
            up[0] = er - oi;
            up[1] = ei + or_;
            down[0] = er + oi;                  /* Z[m - k]: E[m - k] = conj E[k], O[m - k] = conj O[k] */
            down[1] = -ei + or_;
            up += 2;
            down -= 2;
            w += 2;
        }
        out[m + 1] = -out[m + 1];
    }
    for (k = 0; k < m; k++) out[2 * k + 1] = -out[2 * k + 1];   /* the inverse as a forward one of the conjugate */
    complex_fft(out, m, table, f->order);
    for (k = 0; k < m; k++) {
        out[2 * k] *= scale;
        out[2 * k + 1] *= -scale;
    }
}

void enaga_fft_magnitudes(const float *spectrum, float *out, int size) {
    const int m = size / 2;
    int k;
    out[0] = enaga_abs(spectrum[0]);
    out[m] = enaga_abs(spectrum[1]);
    for (k = 1; k < m; k++) {
        const float re = spectrum[2 * k], im = spectrum[2 * k + 1];
        out[k] = enaga_sqrt(re * re + im * im);
    }
}

void enaga_hann_window(float *w, int n) {
    const float inv = enaga_reciprocal((float)n);
    int i;
    for (i = 0; i < n; i++) w[i] = 0.5f - 0.5f * enaga_cos_turns((float)i * inv);
}
