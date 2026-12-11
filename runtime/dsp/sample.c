/* Enaga DSP: sample formats and rate conversion (include/enaga/dsp.h). Built by cl6x when installed, else GCC.
 * No division: rates go through a shift-and-subtract loop and the window's series through enaga_reciprocal. */
#include <enaga/dsp.h>

/* ---- Sample formats ---- */

static int32_t read_s24(const uint8_t *p) { return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8; }
static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* A float sample's bits, with infinities and NaN read as silence. */
static float finite_float(uint32_t bits) { return (bits & 0x7F800000u) == 0x7F800000u ? 0.0f : enaga_bits_float(bits); }

static int16_t saturate16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static int16_t float_to_int16(float x) {
    x = enaga_clamp(x * 32768.0f, -32768.0f, 32767.0f);
    return (int16_t)enaga_floor_int(x + 0.5f);
}

void enaga_pcm_to_float(const void *src, int format, int stride, float *restrict out, int n) {
    const uint8_t *p = (const uint8_t *)src;
    int step = enaga_pcm_bytes(format) * stride, i;
    switch (format) {
    case ENAGA_PCM_U8:
        for (i = 0; i < n; i++) out[i] = (float)((int32_t)p[i * step] - 128) * (1.0f / 128.0f);
        break;
    case ENAGA_PCM_S16:
        for (i = 0; i < n; i++)
            out[i] = (float)(int16_t)(p[i * step] | p[i * step + 1] << 8) * (1.0f / 32768.0f);
        break;
    case ENAGA_PCM_S24:
        for (i = 0; i < n; i++) out[i] = (float)read_s24(p + i * step) * (1.0f / 8388608.0f);
        break;
    case ENAGA_PCM_S32:
        for (i = 0; i < n; i++) out[i] = (float)(int32_t)read_u32(p + i * step) * (1.0f / 2147483648.0f);
        break;
    case ENAGA_PCM_FLOAT:
        for (i = 0; i < n; i++) out[i] = finite_float(read_u32(p + i * step));
        break;
    default:
        for (i = 0; i < n; i++) out[i] = 0.0f;
    }
}

void enaga_pcm_to_int16(const void *src, int format, int stride, int16_t *restrict out, int n) {
    const uint8_t *p = (const uint8_t *)src;
    int step = enaga_pcm_bytes(format) * stride, i;
    switch (format) {
    case ENAGA_PCM_U8:
        for (i = 0; i < n; i++) out[i] = (int16_t)(((int32_t)p[i * step] - 128) * 256);
        break;
    case ENAGA_PCM_S16:
        for (i = 0; i < n; i++) out[i] = (int16_t)(p[i * step] | p[i * step + 1] << 8);
        break;
    case ENAGA_PCM_S24:
        for (i = 0; i < n; i++) out[i] = saturate16((read_s24(p + i * step) + 128) >> 8);
        break;
    case ENAGA_PCM_S32:
        for (i = 0; i < n; i++) out[i] = saturate16((((int32_t)read_u32(p + i * step) >> 15) + 1) >> 1);
        break;
    case ENAGA_PCM_FLOAT:
        for (i = 0; i < n; i++) out[i] = float_to_int16(finite_float(read_u32(p + i * step)));
        break;
    default:
        for (i = 0; i < n; i++) out[i] = 0;
    }
}

void enaga_int16_to_float(const int16_t *restrict in, float *restrict out, int n, float gain) {
    float g = gain * (1.0f / 32768.0f);
    int i;
    for (i = 0; i < n; i++) out[i] = (float)in[i] * g;
}

void enaga_float_to_int16(const float *restrict in, int16_t *restrict out, int n) {
    int i;
    for (i = 0; i < n; i++) out[i] = float_to_int16(in[i]);
}

/* x * scale rounded to nearest, within [lo, hi]; infinity and NaN as 0. */
static int32_t float_to_int(float x, float scale, float lo, float hi) {
    if ((enaga_float_bits(x) & 0x7F800000u) == 0x7F800000u) return 0;
    return enaga_floor_int(enaga_clamp(x * scale, lo, hi) + 0.5f);
}

void enaga_float_to_pcm(const float *restrict in, void *dst, int format, int n) {
    uint8_t *p = (uint8_t *)dst;
    int i;
    int32_t v;
    uint32_t u;
    switch (format) {
    case ENAGA_PCM_U8:
        for (i = 0; i < n; i++) p[i] = (uint8_t)(float_to_int(in[i], 128.0f, -128.0f, 127.0f) + 128);
        break;
    case ENAGA_PCM_S16:
        for (i = 0; i < n; i++, p += 2) {
            v = float_to_int(in[i], 32768.0f, -32768.0f, 32767.0f);
            p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
        }
        break;
    case ENAGA_PCM_S24:
        for (i = 0; i < n; i++, p += 3) {
            v = float_to_int(in[i], 8388608.0f, -8388608.0f, 8388607.0f);
            p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16);
        }
        break;
    case ENAGA_PCM_S32:                       /* 2147483520: the largest float below 2^31 */
    case ENAGA_PCM_FLOAT:
        for (i = 0; i < n; i++, p += 4) {
            u = format == ENAGA_PCM_FLOAT
                ? ((enaga_float_bits(in[i]) & 0x7F800000u) == 0x7F800000u ? 0u : enaga_float_bits(in[i]))
                : (uint32_t)float_to_int(in[i], 2147483648.0f, -2147483648.0f, 2147483520.0f);
            p[0] = (uint8_t)u; p[1] = (uint8_t)(u >> 8); p[2] = (uint8_t)(u >> 16); p[3] = (uint8_t)(u >> 24);
        }
        break;
    default:
        break;
    }
}

/* ---- Rate conversion ---- */

#define TAPS ENAGA_RESAMPLE_TAPS
#define PHASES ENAGA_RESAMPLE_PHASES
#define HALF (TAPS / 2)
#define PHASE_BITS 6                     /* log2(PHASES) */
#define KAISER_BETA 8.6f                 /* about 86 dB down outside the pass band */

/* num / den in 32.32 fixed point, by shift and subtract (num, den < 2^30). */
static void ratio(uint32_t num, uint32_t den, uint32_t *whole, uint32_t *fraction) {
    uint32_t rem = 0, hi = 0, lo = 0;
    int b;
    for (b = 63; b >= 0; b--) {
        rem = rem << 1 | (b >= 32 ? num >> (b - 32) & 1u : 0u);
        hi = hi << 1 | lo >> 31;
        lo <<= 1;
        if (rem >= den) { rem -= den; lo |= 1u; }
    }
    *whole = hi;
    *fraction = lo;
}

/* I0(sqrt(y4) * 2), the modified Bessel function at z with y4 = z^2 / 4: its power series. */
static float bessel_i0(float y4) {
    float sum = 1.0f, term = 1.0f;
    int k;
    for (k = 1; k < 40; k++) {
        term *= y4 * enaga_reciprocal((float)(k * k));
        sum += term;
    }
    return sum;
}

void enaga_resample_table(float *table, uint32_t in_rate, uint32_t out_rate) {
    /* Cut-off as a fraction of the input's Nyquist: 0.95 of the lower rate's. */
    float cutoff = 0.95f * (out_rate < in_rate ? (float)out_rate * enaga_reciprocal((float)in_rate) : 1.0f);
    float inv_i0 = enaga_reciprocal(bessel_i0(KAISER_BETA * KAISER_BETA * 0.25f));
    int p, k;
    for (p = 0; p <= PHASES; p++) {
        float *row = table + p * TAPS, sum = 0.0f;
        for (k = 0; k < TAPS; k++) {
            float x = (float)(k - (HALF - 1)) - (float)p * (1.0f / PHASES);   /* the tap's distance, in inputs */
            float u = x * (1.0f / HALF), h;
            h = x == 0.0f ? cutoff : enaga_sin_turns(0.5f * cutoff * x) * enaga_reciprocal(ENAGA_PI * x);
            h *= u * u < 1.0f ? bessel_i0(KAISER_BETA * KAISER_BETA * 0.25f * (1.0f - u * u)) * inv_i0 : 0.0f;
            row[k] = h;
            sum += h;
        }
        sum = enaga_reciprocal(sum);                                   /* each phase passes DC at exactly 1 */
        for (k = 0; k < TAPS; k++) row[k] *= sum;
    }
}

void enaga_resampler_init(enaga_resampler *r, const float *table, uint32_t in_rate, uint32_t out_rate) {
    int i;
    r->table = table;
    ratio(in_rate, out_rate, &r->step_int, &r->step_frac);
    r->frac = 0;
    r->skip = HALF + 1;                  /* input 0 reaches the window's centre (tap HALF - 1) */
    r->write = 0;
    for (i = 0; i < 2 * TAPS; i++) r->window[i] = 0.0f;
}

static float resample_one(const enaga_resampler *r) {
    const float *w = r->window + r->write;                                  /* oldest first */
    const float *a = r->table + (r->frac >> (32 - PHASE_BITS)) * TAPS, *b = a + TAPS;
    float sub = (float)(r->frac & ((1u << (32 - PHASE_BITS)) - 1u)) * (1.0f / (float)(1u << (32 - PHASE_BITS)));
    float sa = 0.0f, sb = 0.0f;
    int k;
    for (k = 0; k < TAPS; k++) {
        sa += w[k] * a[k];
        sb += w[k] * b[k];
    }
    return sa + sub * (sb - sa);
}

int enaga_resample(enaga_resampler *r, const float *in, int n_in, float *out, int max_out, int *used) {
    int made = 0, taken = 0;
    for (;;) {
        while (r->skip == 0) {
            uint32_t frac;
            if (made == max_out) goto done;
            out[made++] = resample_one(r);
            frac = r->frac + r->step_frac;
            r->skip = r->step_int + (frac < r->frac);
            r->frac = frac;
        }
        if (taken == n_in) break;
        r->window[r->write] = r->window[r->write + TAPS] = in[taken++];
        r->write = (r->write + 1) & (TAPS - 1);
        r->skip--;
    }
done:
    *used = taken;
    return made;
}

/* ---- The sample player ---- */

#define FRAME ((int64_t)1 << 32)

void enaga_sample_player_start(enaga_sample_player *p, const enaga_sample *s, uint32_t start, uint32_t end, int reverse) {
    if (end == 0 || end > s->frames) end = s->frames;
    if (start > end) start = end;
    p->sample = s;
    p->start = start;
    p->end = end;
    p->loop_start = start;
    p->loop_end = end;
    p->loop = ENAGA_LOOP_OFF;
    p->direction = reverse ? -1 : 1;
    p->position = (int64_t)(reverse ? (end > start ? end - 1 : start) : start) << 32;
    p->active = end > start;
    p->fresh = 1;
    p->gain_l = p->gain_r = 0.0f;
}

/* Catmull-Rom through x0 and x1 at t in [0, 1). */
static float cubic(float xm1, float x0, float x1, float x2, float t) {
    float c1 = 0.5f * (x1 - xm1);
    float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

/* x mod m for x >= 0 and m > 0, by shift and subtract (no division). */
static int64_t modulo(int64_t x, int64_t m) {
    int64_t d = m;
    while (d <= x >> 1) d <<= 1;
    for (; d >= m; d >>= 1)
        if (x >= d) x -= d;
    return x;
}

/* Moves on by step, through the loop if there is one (however many times the step crosses it), and stops at the
 * start or end. A ping-pong loop is a forward one of twice the length, folded at its last frame. */
static void player_advance(enaga_sample_player *p, int64_t step) {
    int64_t before = p->position, at = p->direction > 0 ? before + step : before - step;
    int64_t ls = (int64_t)p->loop_start << 32, le = (int64_t)p->loop_end << 32;
    if (p->loop != ENAGA_LOOP_OFF && p->loop_end > p->loop_start) {
        int64_t last = le - FRAME, length = le - ls, u;
        if (p->loop == ENAGA_LOOP_FORWARD) {
            if (p->direction > 0 && before < le && at >= le) at = ls + modulo(at - ls, length);
            if (p->direction < 0 && before >= ls && at < ls) {
                u = modulo(ls - at, length);
                at = u ? le - u : ls;
            }
        } else if (p->direction > 0 ? before <= last && at > last : before >= ls && at < ls) {
            int64_t half = last - ls;
            u = half > 0 ? modulo(p->direction > 0 ? at - ls : ls - at, 2 * half) : 0;
            p->direction = u <= half ? 1 : -1;
            at = u <= half ? ls + u : ls + 2 * half - u;
        }
    }
    p->position = at;
    if (p->direction > 0 ? at >= (int64_t)p->end << 32 : at < (int64_t)p->start << 32) p->active = 0;
}

/* How many frames from here, up to n, play with nothing to do but interpolate and step: their four taps neither
 * clamp nor wrap round a forward loop, and no step after them crosses a loop's end or the playing's end (each
 * such frame takes the per-frame path in render). *moved gets the distance those frames move, k x step. */
static int player_run(const enaga_sample_player *p, int64_t step, int n, int64_t *moved) {
    int64_t pos = p->position, room, acc = 0;
    int x = (int)(pos >> 32), last = (int)p->sample->frames - 1, lo = 1, hi = last - 2, k = 0, b;
    int ls = (int)p->loop_start, le = (int)p->loop_end, looping = p->loop != ENAGA_LOOP_OFF && le > ls;
    int64_t lsf = (int64_t)ls << 32, lef = (int64_t)le << 32;
    if (looping && p->loop == ENAGA_LOOP_FORWARD) {            /* the taps of frames in the loop wrap at its ends */
        if (x < ls) { if (hi > ls - 1) hi = ls - 1; }
        else if (x < le) { if (lo < ls + 1) lo = ls + 1; if (hi > le - 3) hi = le - 3; }
        else if (lo < le) lo = le;
    }
    *moved = 0;
    if (x < lo || x > hi) return 0;
    if (p->direction > 0) {                                    /* positions after a step stay below `bound` */
        int64_t bound = (int64_t)p->end << 32, taps = ((int64_t)(hi + 1) << 32) + step;
        if (looping && p->loop == ENAGA_LOOP_FORWARD && pos < lef && lef < bound) bound = lef;
        if (looping && p->loop == ENAGA_LOOP_PING_PONG && pos <= lef - FRAME && lef - FRAME + 1 < bound) bound = lef - FRAME + 1;
        if (taps < bound) bound = taps;
        room = bound - 1 - pos;
    } else {                                                   /* ... and at or above `bound` */
        int64_t bound = (int64_t)p->start << 32, taps = ((int64_t)lo << 32) - step;
        if (looping && pos >= lsf && lsf > bound) bound = lsf;
        if (taps > bound) bound = taps;
        room = pos - bound;
    }
    if (room < 0) return 0;
    if (step == 0) k = n;
    else
        for (b = 6; b >= 0; b--)                               /* the largest k <= n with k x step <= room */
            if (k + (1 << b) <= n && acc + (step << b) <= room) { acc += step << b; k += 1 << b; }
    *moved = step == 0 ? 0 : acc;
    return k;
}

/* k frames from the position, which player_run has cleared: interpolation and the step alone. */
static void player_run_mono(const float *restrict d, int x, uint32_t frac, int32_t whole, uint32_t part,
                            float *restrict out, int k) {
    int i;
    for (i = 0; i < k; i++) {
        const float *q = d + x - 1;
        uint32_t next = frac + part;
        out[i] = cubic(q[0], q[1], q[2], q[3], (float)(frac >> 8) * (1.0f / 16777216.0f));
        x += whole + (int32_t)(next < frac);
        frac = next;
    }
}
static void player_run_stereo(const float *restrict d, int x, uint32_t frac, int32_t whole, uint32_t part,
                              float *restrict left, float *restrict right, int k) {
    int i;
    for (i = 0; i < k; i++) {
        const float *q = d + 2 * (x - 1);
        uint32_t next = frac + part;
        float t = (float)(frac >> 8) * (1.0f / 16777216.0f);
        left[i] = cubic(q[0], q[2], q[4], q[6], t);
        right[i] = cubic(q[1], q[3], q[5], q[7], t);
        x += whole + (int32_t)(next < frac);
        frac = next;
    }
}

/* The same over int16 frames (enaga_sample's data16), scaled to +-1. */
#define S16 (1.0f / 32768.0f)
static void player_run_mono16(const int16_t *restrict d, int x, uint32_t frac, int32_t whole, uint32_t part,
                              float *restrict out, int k) {
    int i;
    for (i = 0; i < k; i++) {
        const int16_t *q = d + x - 1;
        uint32_t next = frac + part;
        out[i] = S16 * cubic((float)q[0], (float)q[1], (float)q[2], (float)q[3], (float)(frac >> 8) * (1.0f / 16777216.0f));
        x += whole + (int32_t)(next < frac);
        frac = next;
    }
}
static void player_run_stereo16(const int16_t *restrict d, int x, uint32_t frac, int32_t whole, uint32_t part,
                                float *restrict left, float *restrict right, int k) {
    int i;
    for (i = 0; i < k; i++) {
        const int16_t *q = d + 2 * (x - 1);
        uint32_t next = frac + part;
        float t = (float)(frac >> 8) * (1.0f / 16777216.0f);
        left[i] = S16 * cubic((float)q[0], (float)q[2], (float)q[4], (float)q[6], t);
        right[i] = S16 * cubic((float)q[1], (float)q[3], (float)q[5], (float)q[7], t);
        x += whole + (int32_t)(next < frac);
        frac = next;
    }
}

int enaga_sample_player_render(enaga_sample_player *p, float *left, float *right, int n, float rate) {
    const enaga_sample *s = p->sample;
    const float *d = s->data;
    const int16_t *d16 = s->data16;
    int last = (int)s->frames - 1, stereo = s->channels == 2, i = 0, made = 0;
    int ls = (int)p->loop_start, le = (int)p->loop_end, forward = p->loop == ENAGA_LOOP_FORWARD && le > ls;
    int64_t step;
    uint32_t whole;
    rate = enaga_clamp(rate, 0.0f, 1048576.0f);
    whole = (uint32_t)rate;
    step = (int64_t)whole << 32 | (uint32_t)((rate - (float)whole) * 2147483648.0f) << 1;
    while (i < n && p->active) {
        int64_t moved, signed_step = p->direction > 0 ? step : -step;
        int k = player_run(p, step, n - i, &moved);
        if (k) {
            int x = (int)(p->position >> 32);
            uint32_t frac = (uint32_t)p->position;
            int32_t whole_step = (int32_t)(signed_step >> 32);
            uint32_t part_step = (uint32_t)signed_step;
            if (d16 && stereo) player_run_stereo16(d16, x, frac, whole_step, part_step, left + i, right + i, k);
            else if (d16) player_run_mono16(d16, x, frac, whole_step, part_step, left + i, k);
            else if (stereo) player_run_stereo(d, x, frac, whole_step, part_step, left + i, right + i, k);
            else player_run_mono(d, x, frac, whole_step, part_step, left + i, k);
            p->position += p->direction > 0 ? moved : -moved;
            i += k;
            made += k;
            if (i == n) break;
        }
        int x = (int)(p->position >> 32), a = x - 1, b = x, c = x + 1, e = x + 2;
        if (forward && x >= ls && x < le) {     /* in a forward loop the taps wrap, so its join is seamless */
            if (a < ls) a += le - ls;
            while (c >= le) c -= le - ls;
            while (e >= le) e -= le - ls;
        }
        a = a < 0 ? 0 : a > last ? last : a;
        b = b < 0 ? 0 : b > last ? last : b;
        c = c < 0 ? 0 : c > last ? last : c;
        e = e < 0 ? 0 : e > last ? last : e;
        float t = (float)((uint32_t)p->position >> 8) * (1.0f / 16777216.0f);
        if (d16 && stereo) {
            left[i] = S16 * cubic((float)d16[2 * a], (float)d16[2 * b], (float)d16[2 * c], (float)d16[2 * e], t);
            right[i] = S16 * cubic((float)d16[2 * a + 1], (float)d16[2 * b + 1], (float)d16[2 * c + 1],
                                   (float)d16[2 * e + 1], t);
        } else if (d16) {
            left[i] = S16 * cubic((float)d16[a], (float)d16[b], (float)d16[c], (float)d16[e], t);
        } else if (stereo) {
            left[i] = cubic(d[2 * a], d[2 * b], d[2 * c], d[2 * e], t);
            right[i] = cubic(d[2 * a + 1], d[2 * b + 1], d[2 * c + 1], d[2 * e + 1], t);
        } else {
            left[i] = cubic(d[a], d[b], d[c], d[e], t);
        }
        player_advance(p, step);
        made++;
        i++;
    }
    for (; i < n; i++) {
        left[i] = 0.0f;
        if (stereo) right[i] = 0.0f;
    }
    return made;
}

/* out += in x g, g stepping by step before each sample. */
static void ramp_add(const float *restrict in, float *restrict out, int n, float *g, float step) {
    float v = *g;
    int i;
    for (i = 0; i < n; i++) {
        v += step;
        out[i] += v * in[i];
    }
    *g = v;
}

int enaga_sample_player_render_add(enaga_sample_player *p, float *left, float *right, int n, float rate, float gain_l,
                                   float gain_r) {
    float block_l[64], block_r[64], gl, gr, step_l, step_r, scale;
    int done = 0, made = 0, stereo = p->sample->channels == 2;
    if (p->fresh) {
        p->gain_l = gain_l;
        p->gain_r = gain_r;
        p->fresh = 0;
    }
    gl = p->gain_l;
    gr = p->gain_r;
    scale = n > 0 ? enaga_reciprocal((float)n) : 0.0f;
    step_l = (gain_l - gl) * scale;
    step_r = (gain_r - gr) * scale;
    while (done < n && p->active) {
        int count = n - done > 64 ? 64 : n - done;
        made += enaga_sample_player_render(p, block_l, block_r, count, rate);
        if (stereo) {
            ramp_add(block_l, left + done, count, &gl, step_l);
            ramp_add(block_r, right + done, count, &gr, step_r);
        } else {
            enaga_ramp_stereo_add(block_l, left + done, right + done, count, &gl, &gr, step_l, step_r);
        }
        done += count;
    }
    p->gain_l = gain_l;
    p->gain_r = gain_r;
    return made;
}

/* ---- Stretch player ----
 *
 * Two sample players take turns as grains. One starts every length / 2 output frames, and each is faded by a
 * Hann window over its length, so two overlapping grains' gains add to 1. The playing's position moves at `speed`
 * and sets where each grain starts; the grains read at `rate`, so the two are apart. A grain's start moves by up
 * to ENAGA_STRETCH_SEEK frames to where the sample best matches what the other grain is reading at that moment
 * (normalised cross-correlation of ENAGA_STRETCH_POINTS points, every second frame, the channels summed), so the
 * two read alike through their overlap. The search costs (SEEK + 1) x POINTS multiply-adds once a grain, about
 * every 20 ms; everything else is the two players and the windows. The first grain starts half-way through its
 * window, at full gain, beside the second, so the sound starts at once. */

#define STRETCH_CHUNK 64

/* count frames from x, every `stride`, the channels summed, into out: x wrapped into the loop (once is enough:
 * the loop is longer than what's read), or held at the sample's ends. The format is chosen once, outside the
 * loops. */
static void stretch_fill(const enaga_stretch_player *p, int64_t x, int stride, float *restrict out, int count) {
    const enaga_sample *s = p->sample;
    const int64_t start = p->start, end = p->end, span = end - start, last = (int64_t)s->frames - 1;
    int32_t at[2 * ENAGA_STRETCH_SEEK + 2 * ENAGA_STRETCH_POINTS];
    int i;
    for (i = 0; i < count; i++) {
        int64_t y = x + (int64_t)i * stride;
        if (p->loop) y = y >= end ? y - span : y < start ? y + span : y;
        else y = y < 0 ? 0 : y > last ? last : y;
        at[i] = (int32_t)y;
    }
    if (s->data16 && s->channels == 2)
        for (i = 0; i < count; i++) out[i] = S16 * ((float)s->data16[2 * at[i]] + (float)s->data16[2 * at[i] + 1]);
    else if (s->data16)
        for (i = 0; i < count; i++) out[i] = S16 * (float)s->data16[at[i]];
    else if (s->channels == 2)
        for (i = 0; i < count; i++) out[i] = s->data[2 * at[i]] + s->data[2 * at[i] + 1];
    else
        for (i = 0; i < count; i++) out[i] = s->data[at[i]];
}

/* The points of one candidate against the reference: four sums, so the adds overlap. */
static float stretch_dot(const float *restrict a, const float *restrict b) {
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
    int j;
    for (j = 0; j < ENAGA_STRETCH_POINTS; j += 4) {
        s0 += a[j] * b[2 * j];
        s1 += a[j + 1] * b[2 * j + 2];
        s2 += a[j + 2] * b[2 * j + 4];
        s3 += a[j + 3] * b[2 * j + 6];
    }
    return (s0 + s1) + (s2 + s3);
}

static void stretch_grain(enaga_stretch_player *p);

void enaga_stretch_player_start(enaga_stretch_player *p, const enaga_sample *s, uint32_t start, uint32_t end,
                                int loop, float grain_s, float out_rate) {
    int i;
    if (end == 0 || end > s->frames) end = s->frames;
    if (start >= end) start = end ? end - 1 : 0;
    p->sample = s;
    p->start = start;
    p->end = end;
    p->length = 2 * (int32_t)(0.5f * enaga_clamp(grain_s, 0.02f, 0.1f) * out_rate);
    p->loop = loop && end - start > 2 * ENAGA_STRETCH_SEEK + 2 * ENAGA_STRETCH_POINTS;
    p->position = (int64_t)start << 32;
    p->active = end > start;
    p->next = 0;
    for (i = 0; i < 2; i++) {
        p->grain[i].active = 0;
        p->age[i] = p->length;
    }
    if (p->active) {                            /* the first grain, half-way through its window */
        stretch_grain(p);
        p->age[0] = p->length / 2;
    }
}

/* Starts grain p->next where the playing is, moved to match the other grain. */
static void stretch_grain(enaga_stretch_player *p) {
    enaga_sample_player *g = &p->grain[p->next];
    const enaga_sample_player *other = &p->grain[p->next ^ 1];
    int64_t at = p->position >> 32;
    if (other->active && p->age[p->next ^ 1] < p->length) {
        const int64_t c = other->position >> 32, lo = at - ENAGA_STRETCH_SEEK;
        float energy = 0.0f, best = -1.0f;
        int j, k, chosen = ENAGA_STRETCH_SEEK / 2;
        stretch_fill(p, c, 2, p->reference, ENAGA_STRETCH_POINTS);
        stretch_fill(p, lo, 1, p->region, 2 * ENAGA_STRETCH_SEEK + 2 * ENAGA_STRETCH_POINTS);
        for (j = 0; j < ENAGA_STRETCH_POINTS; j++) energy += p->region[2 * j] * p->region[2 * j];
        for (k = 0; k <= ENAGA_STRETCH_SEEK; k++) {    /* candidate lo + 2 k: corr |corr| / energy, the greatest */
            const float *r = p->region + 2 * k;
            const float corr = stretch_dot(p->reference, r);
            const float score = corr * enaga_abs(corr) * enaga_reciprocal(energy + 1e-9f);
            if (score > best) {
                best = score;
                chosen = k;
            }
            if (k < ENAGA_STRETCH_SEEK)
                energy += r[2 * ENAGA_STRETCH_POINTS] * r[2 * ENAGA_STRETCH_POINTS] - r[0] * r[0];
        }
        at = lo + 2 * chosen;
    }
    if (p->loop) {
        const int64_t span = (int64_t)(p->end - p->start);
        while (at >= (int64_t)p->end) at -= span;
        while (at < (int64_t)p->start) at += span;
    } else {
        at = at < p->start ? p->start : at >= p->end ? p->end - 1 : at;
    }
    enaga_sample_player_start(g, p->sample, (uint32_t)at, p->end, 0);
    if (p->loop) {
        g->loop = ENAGA_LOOP_FORWARD;
        g->loop_start = p->start;
        g->loop_end = p->end;
    }
    p->age[p->next] = 0;
    p->next ^= 1;
}

int enaga_stretch_player_render(enaga_stretch_player *p, float *left, float *right, int n, float speed, float rate) {
    const int stereo = p->sample && p->sample->channels == 2, half = p->length / 2;
    const float inv = enaga_reciprocal((float)p->length);
    int64_t step;
    uint32_t whole;
    int i = 0, k;
    for (k = 0; k < n; k++) left[k] = 0.0f;
    if (stereo)
        for (k = 0; k < n; k++) right[k] = 0.0f;
    if (!p->active) return 0;
    speed = enaga_clamp(speed, 0.0f, 8.0f);
    rate = enaga_clamp(rate, 0.0f, 8.0f);
    whole = (uint32_t)speed;
    step = (int64_t)whole << 32 | (uint32_t)((speed - (float)whole) * 2147483648.0f) << 1;
    while (i < n) {
        const int last = p->next ^ 1;
        const int more = p->loop || (p->position >> 32) < (int64_t)p->end;
        int m = n - i, g;
        if (more && p->age[last] >= half) {
            stretch_grain(p);
            continue;
        }
        if (!more && p->age[0] >= p->length && p->age[1] >= p->length) {
            p->active = 0;
            break;
        }
        if (more && half - p->age[last] < m) m = half - p->age[last];
        if (m > STRETCH_CHUNK) m = STRETCH_CHUNK;
        for (g = 0; g < 2; g++) {
            float tl[STRETCH_CHUNK], tr[STRETCH_CHUNK];
            const int age = p->age[g], room = p->length - age, c = room < m ? room : m;
            if (c <= 0) continue;
            enaga_sample_player_render(&p->grain[g], tl, tr, c, rate);
            for (k = 0; k < c; k++) {
                const float w = 0.5f - 0.5f * enaga_cos_turns((float)(age + k) * inv);
                left[i + k] += w * tl[k];
                if (stereo) right[i + k] += w * tr[k];
            }
            p->age[g] = age + m < p->length ? age + m : p->length;
        }
        p->position += (int64_t)m * step;
        if (p->loop && (p->position >> 32) >= (int64_t)p->end)
            p->position -= (int64_t)(p->end - p->start) << 32;
        i += m;
    }
    return i;
}
