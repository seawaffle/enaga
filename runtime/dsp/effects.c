/* Enaga DSP: delay lines, the stereo delay and the reverb (include/enaga/dsp.h). Built by cl6x when installed,
 * else GCC.
 *
 * Both effects work in chunks no longer than their shortest delay: every sample a chunk reads was written before
 * it, so each chunk reads its delay lines first, computes, and writes after. That gives the same samples as
 * reading and writing sample by sample, and keeps loads and stores of the same buffer out of the same loop, so
 * the loops pipeline. */
#include <enaga/dsp.h>

void enaga_delay_read(const enaga_delay_line *d, uint32_t delay, float *restrict out, int n) {
    const float *buf = d->buffer;
    const uint32_t mask = d->mask, from = d->write - delay;
    int i;
    for (i = 0; i < n; i++) out[i] = buf[(from + (uint32_t)i) & mask];
}

void enaga_delay_write_block(enaga_delay_line *d, const float *restrict in, int n) {
    float *buf = d->buffer;
    const uint32_t mask = d->mask, w = d->write;
    int i;
    for (i = 0; i < n; i++) buf[(w + 1 + (uint32_t)i) & mask] = in[i];
    d->write = (w + (uint32_t)n) & mask;
}

void enaga_delay_read_linear(const enaga_delay_line *d, const float *restrict delay, float *restrict out, int n) {
    const float *buf = d->buffer;
    const uint32_t mask = d->mask, w = d->write;
    int i;
    for (i = 0; i < n; i++) {
        const int whole = (int)delay[i];
        const float frac = delay[i] - (float)whole;
        const uint32_t at = w + (uint32_t)i - (uint32_t)whole;
        const float a = buf[at & mask];
        out[i] = a + (buf[(at - 1) & mask] - a) * frac;
    }
}

/* ---- Stereo delay ---- */

#define DELAY_CHUNK 16          /* enaga_stereo_delay_set keeps the delay at 16 samples or more */

static uint32_t stereo_delay_size(float max_seconds, float rate) {
    return enaga_delay_size((uint32_t)(max_seconds * rate) + 4);
}

uint32_t enaga_stereo_delay_memory(float max_seconds, float rate) { return 2 * stereo_delay_size(max_seconds, rate); }

void enaga_stereo_delay_init(enaga_stereo_delay *s, float *memory, float max_seconds, float rate) {
    const uint32_t size = stereo_delay_size(max_seconds, rate);
    enaga_delay_init(&s->left, memory, size);
    enaga_delay_init(&s->right, memory + size, size);
    s->damp_l.y = s->damp_r.y = 0.0f;
    s->rate = rate;
    s->current = s->target = enaga_clamp(0.25f * rate, 16.0f, enaga_clamp(max_seconds * rate, 16.0f, (float)(size - 4)));
    s->feedback = 0.0f;
    s->tone = 1.0f;
    s->ping_pong = 0;
}

void enaga_stereo_delay_set(enaga_stereo_delay *s, float seconds, float feedback, float tone, int ping_pong) {
    s->target = enaga_clamp(seconds * s->rate, 16.0f, (float)(enaga_delay_capacity(&s->left) - 2));
    s->feedback = enaga_clamp(feedback, 0.0f, 0.95f);
    tone = enaga_clamp(tone, 0.0f, 1.0f);
    s->tone = enaga_one_pole_coefficient(enaga_lerp(800.0f, 16000.0f, tone * tone), s->rate);
    s->ping_pong = ping_pong != 0;
}

static void stereo_delay_chunk(enaga_stereo_delay *s, const float *restrict in_l, const float *restrict in_r,
                               float *restrict out_l, float *restrict out_r, int m, float mix) {
    float dl[DELAY_CHUNK], dr[DELAY_CHUNK], wl[DELAY_CHUNK], wr[DELAY_CHUNK];
    const float *bl = s->left.buffer, *br = s->right.buffer;
    const uint32_t ml = s->left.mask, mr = s->right.mask, pl = s->left.write, pr = s->right.write;
    const float target = s->target, tone = s->tone, feedback = s->feedback;
    float current = s->current, yl = s->damp_l.y, yr = s->damp_r.y;
    int i;
    /* Reads: the gliding time, the interpolated taps (as enaga_delay_tap_linear at sample i), the tone filter. */
    for (i = 0; i < m; i++) {
        current += 0.0005f * (target - current);
        const int whole = (int)current;
        const float frac = current - (float)whole;
        const uint32_t at_l = pl + (uint32_t)i - (uint32_t)whole, at_r = pr + (uint32_t)i - (uint32_t)whole;
        const float al = bl[at_l & ml], ar = br[at_r & mr];
        const float l = al + (bl[(at_l - 1) & ml] - al) * frac, r = ar + (br[(at_r - 1) & mr] - ar) * frac;
        dl[i] = l;
        dr[i] = r;
        yl += tone * (l - yl);
        yr += tone * (r - yr);
        wl[i] = yl;                 /* the filtered echoes, made into the writes below */
        wr[i] = yr;
    }
    s->current = current;
    s->damp_l.y = yl;
    s->damp_r.y = yr;
    if (s->ping_pong) {
        for (i = 0; i < m; i++) {
            const float fl = wl[i];
            wl[i] = 0.5f * (in_l[i] + in_r[i]) + feedback * wr[i];
            wr[i] = feedback * fl;
        }
    } else {
        for (i = 0; i < m; i++) {
            wl[i] = in_l[i] + feedback * wl[i];
            wr[i] = in_r[i] + feedback * wr[i];
        }
    }
    enaga_delay_write_block(&s->left, wl, m);
    enaga_delay_write_block(&s->right, wr, m);
    for (i = 0; i < m; i++) {
        out_l[i] += mix * dl[i];
        out_r[i] += mix * dr[i];
    }
}

void enaga_stereo_delay_process(enaga_stereo_delay *s, const float *in_l, const float *in_r, float *out_l,
                                float *out_r, int n, float mix) {
    while (n > 0) {
        const int m = n < DELAY_CHUNK ? n : DELAY_CHUNK;
        stereo_delay_chunk(s, in_l, in_r, out_l, out_r, m, mix);
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
}

/* ---- Reverb ---- */

#define REVERB_CHUNK 64
static const uint32_t kLengths[ENAGA_REVERB_LINES] = {1123, 1361, 1597, 1823, 2083, 2357, 2689, 3037};   /* primes */
static const uint32_t kDiffuse[ENAGA_REVERB_DIFFUSERS] = {149, 211, 293, 397};

uint32_t enaga_reverb_memory(float rate) {
    const float scale = rate * (1.0f / 48000.0f);
    uint32_t total = 0;
    int i;
    for (i = 0; i < ENAGA_REVERB_LINES; i++) total += enaga_delay_size((uint32_t)((float)kLengths[i] * scale));
    for (i = 0; i < ENAGA_REVERB_DIFFUSERS; i++) total += enaga_delay_size((uint32_t)((float)kDiffuse[i] * scale));
    return total;
}

void enaga_reverb_init(enaga_reverb *r, float *memory, float rate) {
    const float scale = rate * (1.0f / 48000.0f);
    int i;
    r->rate = rate;
    for (i = 0; i < ENAGA_REVERB_LINES; i++) {
        const uint32_t size = enaga_delay_size(r->length[i] = (uint32_t)((float)kLengths[i] * scale));
        enaga_delay_init(&r->lines[i], memory, size);
        memory += size;
        r->damp[i].y = 0.0f;
    }
    for (i = 0; i < ENAGA_REVERB_DIFFUSERS; i++) {
        const uint32_t size = enaga_delay_size(r->diffuse_length[i] = (uint32_t)((float)kDiffuse[i] * scale));
        enaga_delay_init(&r->diffusers[i], memory, size);
        memory += size;
    }
    enaga_reverb_set(r, 2.0f, 0.5f);
}

void enaga_reverb_set(enaga_reverb *r, float decay_s, float damping) {
    int i;
    decay_s = enaga_clamp(decay_s, 0.2f, 30.0f);
    for (i = 0; i < ENAGA_REVERB_LINES; i++)       /* 10^(-3 length / (T60 rate)) = 2^(-9.966 length / (T60 rate)) */
        r->gain[i] = enaga_exp2(-9.96578428f * (float)r->length[i] * enaga_reciprocal(decay_s * r->rate));
    r->damping = enaga_one_pole_coefficient(enaga_lerp(14000.0f, 1500.0f, enaga_clamp(damping, 0.0f, 1.0f)), r->rate);
}

static void reverb_chunk(enaga_reverb *r, const float *restrict in_l, const float *restrict in_r,
                         float *restrict out_l, float *restrict out_r, int m, float mix) {
    float x[REVERB_CHUNK], t[REVERB_CHUNK], v[REVERB_CHUNK];
    float s[ENAGA_REVERB_LINES][REVERB_CHUNK];
    int i, j;
    for (i = 0; i < m; i++) x[i] = 0.25f * (in_l[i] + in_r[i]);
    /* Schroeder all-passes, g = 0.6. */
    for (j = 0; j < ENAGA_REVERB_DIFFUSERS; j++) {
        enaga_delay_read(&r->diffusers[j], r->diffuse_length[j] - 1, t, m);
        for (i = 0; i < m; i++) {
            const float u = x[i] + 0.6f * t[i];
            v[i] = u;
            x[i] = t[i] - 0.6f * u;
        }
        enaga_delay_write_block(&r->diffusers[j], v, m);
    }
    /* The network: each line's output, damped and scaled; the eight one-poles run side by side. */
    for (j = 0; j < ENAGA_REVERB_LINES; j++) enaga_delay_read(&r->lines[j], r->length[j] - 1, s[j], m);
    {
        const float a = r->damping;
        float y0 = r->damp[0].y, y1 = r->damp[1].y, y2 = r->damp[2].y, y3 = r->damp[3].y;
        float y4 = r->damp[4].y, y5 = r->damp[5].y, y6 = r->damp[6].y, y7 = r->damp[7].y;
        const float g0 = r->gain[0], g1 = r->gain[1], g2 = r->gain[2], g3 = r->gain[3];
        const float g4 = r->gain[4], g5 = r->gain[5], g6 = r->gain[6], g7 = r->gain[7];
        for (i = 0; i < m; i++) {
            y0 += a * (s[0][i] - y0); s[0][i] = y0 * g0;
            y1 += a * (s[1][i] - y1); s[1][i] = y1 * g1;
            y2 += a * (s[2][i] - y2); s[2][i] = y2 * g2;
            y3 += a * (s[3][i] - y3); s[3][i] = y3 * g3;
            y4 += a * (s[4][i] - y4); s[4][i] = y4 * g4;
            y5 += a * (s[5][i] - y5); s[5][i] = y5 * g5;
            y6 += a * (s[6][i] - y6); s[6][i] = y6 * g6;
            y7 += a * (s[7][i] - y7); s[7][i] = y7 * g7;
        }
        r->damp[0].y = y0; r->damp[1].y = y1; r->damp[2].y = y2; r->damp[3].y = y3;
        r->damp[4].y = y4; r->damp[5].y = y5; r->damp[6].y = y6; r->damp[7].y = y7;
    }
    /* The 8-point Hadamard transform scaled by 1 / sqrt(8), the outputs, and what goes back into the lines. */
    for (i = 0; i < m; i++) {
        float a0 = s[0][i] + s[1][i], a1 = s[0][i] - s[1][i], a2 = s[2][i] + s[3][i], a3 = s[2][i] - s[3][i];
        float a4 = s[4][i] + s[5][i], a5 = s[4][i] - s[5][i], a6 = s[6][i] + s[7][i], a7 = s[6][i] - s[7][i];
        float b0 = a0 + a2, b2 = a0 - a2, b1 = a1 + a3, b3 = a1 - a3;
        float b4 = a4 + a6, b6 = a4 - a6, b5 = a5 + a7, b7 = a5 - a7;
        const float h0 = (b0 + b4) * 0.35355339f, h4 = (b0 - b4) * 0.35355339f;
        const float h1 = (b1 + b5) * 0.35355339f, h5 = (b1 - b5) * 0.35355339f;
        const float h2 = (b2 + b6) * 0.35355339f, h6 = (b2 - b6) * 0.35355339f;
        const float h3 = (b3 + b7) * 0.35355339f, h7 = (b3 - b7) * 0.35355339f;
        out_l[i] += mix * (h0 + h2 + h4 + h6);
        out_r[i] += mix * (h1 + h3 + h5 + h7);
        s[0][i] = h0 + x[i]; s[1][i] = h1 + x[i]; s[2][i] = h2 + x[i]; s[3][i] = h3 + x[i];
        s[4][i] = h4 + x[i]; s[5][i] = h5 + x[i]; s[6][i] = h6 + x[i]; s[7][i] = h7 + x[i];
    }
    for (j = 0; j < ENAGA_REVERB_LINES; j++) enaga_delay_write_block(&r->lines[j], s[j], m);
}

void enaga_reverb_process(enaga_reverb *r, const float *in_l, const float *in_r, float *out_l, float *out_r, int n,
                          float mix) {
    /* Chunks no longer than the shortest delay (the first diffuser's, 149 samples at 48 kHz). */
    int chunk = REVERB_CHUNK, j;
    for (j = 0; j < ENAGA_REVERB_DIFFUSERS; j++)
        if ((int)r->diffuse_length[j] < chunk) chunk = (int)r->diffuse_length[j];
    if (chunk < 1) chunk = 1;
    while (n > 0) {
        const int m = n < chunk ? n : chunk;
        reverb_chunk(r, in_l, in_r, out_l, out_r, m, mix);
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
}

/* ---- Chorus ----
 *
 * Chunks of up to 64 samples: the sweep's delays for the chunk, the two lines read (enaga_delay_read_linear needs
 * every delay[i] >= i, which enaga_chorus_set's depth keeps), the input written, the wet added. Reading before
 * writing lets out be in. */

#define CHORUS_CHUNK 64

/* 8 ms, but never under a chunk (and its read's one more): at low rates the depth then shrinks towards 0. */
static float chorus_base(float rate) { return 0.008f * rate > CHORUS_CHUNK + 2 ? 0.008f * rate : CHORUS_CHUNK + 2; }
static uint32_t chorus_size(float rate) { return enaga_delay_size((uint32_t)(2.0f * chorus_base(rate)) + 4); }

uint32_t enaga_chorus_memory(float rate) { return 2 * chorus_size(rate); }

void enaga_chorus_init(enaga_chorus *c, float *memory, float rate) {
    const uint32_t size = chorus_size(rate);
    enaga_delay_init(&c->left, memory, size);
    enaga_delay_init(&c->right, memory + size, size);
    c->phase = c->step = 0;
    c->base = chorus_base(rate);
    c->depth = 0.0f;
    c->rate = rate;
}

void enaga_chorus_set(enaga_chorus *c, float sweep_hz, float depth) {
    const float most = enaga_clamp(0.005f * c->rate, 0.0f, c->base - (float)(CHORUS_CHUNK + 2));
    c->step = (uint32_t)(int32_t)(enaga_clamp(sweep_hz * enaga_reciprocal(c->rate), 0.0f, 0.01f) * 4294967296.0f);
    c->depth = enaga_clamp(depth, 0.0f, 1.0f) * most;
}

void enaga_chorus_process(enaga_chorus *c, const float *in_l, const float *in_r, float *out_l, float *out_r, int n,
                          float mix) {
    const float base = c->base, depth = c->depth;
    const uint32_t step = c->step;
    uint32_t phase = c->phase;
    while (n > 0) {
        const int m = n < CHORUS_CHUNK ? n : CHORUS_CHUNK;
        float dl[CHORUS_CHUNK], dr[CHORUS_CHUNK], wl[CHORUS_CHUNK], wr[CHORUS_CHUNK];
        int i;
        for (i = 0; i < m; i++) {
            const float t = enaga_unipolar(phase + (uint32_t)i * step);
            dl[i] = base + depth * enaga_sin_turns(t);
            dr[i] = base + depth * enaga_sin_turns(t + 0.25f);
        }
        enaga_delay_read_linear(&c->left, dl, wl, m);
        enaga_delay_read_linear(&c->right, dr, wr, m);
        enaga_delay_write_block(&c->left, in_l, m);
        enaga_delay_write_block(&c->right, in_r, m);
        for (i = 0; i < m; i++) {
            out_l[i] += mix * wl[i];
            out_r[i] += mix * wr[i];
        }
        phase += (uint32_t)m * step;
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
    c->phase = phase;
}

/* ---- Flanger ----
 *
 * As the chorus, in chunks of FLANGER_CHUNK: the delays for the chunk, the lines read, then the input plus the
 * feedback written. The feedback sample written at i comes from a read at delay[i] >= the chunk, so it never needs
 * a sample of its own chunk: the floor keeps every delay over FLANGER_CHUNK + 1. A tap read before its sample's
 * write is one sample older than its delay says, so the reads take 1 off: the delay is what was set. */

#define FLANGER_CHUNK 16

static float flanger_floor(float rate) {
    const float f = 0.0004f * rate;
    return f > FLANGER_CHUNK + 2 ? f : FLANGER_CHUNK + 2;
}
static uint32_t flanger_size(float rate) { return enaga_delay_size((uint32_t)(0.020f * rate) + FLANGER_CHUNK + 4); }

uint32_t enaga_flanger_memory(float rate) { return 2 * flanger_size(rate); }

void enaga_flanger_init(enaga_flanger *f, float *memory, float rate) {
    const uint32_t size = flanger_size(rate);
    enaga_delay_init(&f->left, memory, size);
    enaga_delay_init(&f->right, memory + size, size);
    f->phase = f->step = 0;
    f->rate = rate;
    f->feedback = 0.0f;
    f->depth = 0.0f;
    f->centre = 0.002f * rate > flanger_floor(rate) ? 0.002f * rate : flanger_floor(rate);
}

void enaga_flanger_set(enaga_flanger *f, float sweep_hz, float delay_ms, float depth, float feedback) {
    const float floor = flanger_floor(f->rate);
    float centre = enaga_clamp(delay_ms, 0.5f, 10.0f) * 0.001f * f->rate;
    centre = centre > floor ? centre : floor;
    f->step = (uint32_t)(int32_t)(enaga_clamp(sweep_hz * enaga_reciprocal(f->rate), 0.0f, 20.0f / 8000.0f) * 4294967296.0f);
    f->centre = centre;
    f->depth = enaga_clamp(depth, 0.0f, 1.0f) * (centre - floor);
    f->feedback = enaga_clamp(feedback, -0.95f, 0.95f);
}

void enaga_flanger_process(enaga_flanger *f, const float *in_l, const float *in_r, float *out_l, float *out_r, int n,
                           float mix) {
    const float centre = f->centre, depth = f->depth, fb = f->feedback;
    const uint32_t step = f->step;
    uint32_t phase = f->phase;
    while (n > 0) {
        const int m = n < FLANGER_CHUNK ? n : FLANGER_CHUNK;
        float dl[FLANGER_CHUNK], dr[FLANGER_CHUNK], wl[FLANGER_CHUNK], wr[FLANGER_CHUNK], xl[FLANGER_CHUNK],
            xr[FLANGER_CHUNK];
        int i;
        for (i = 0; i < m; i++) {               /* less 1: a read before the write already lags by one */
            const float t = enaga_unipolar(phase + (uint32_t)i * step);
            dl[i] = centre - 1.0f + depth * enaga_sin_turns(t);
            dr[i] = centre - 1.0f + depth * enaga_sin_turns(t + 0.25f);
        }
        enaga_delay_read_linear(&f->left, dl, wl, m);
        enaga_delay_read_linear(&f->right, dr, wr, m);
        for (i = 0; i < m; i++) {
            xl[i] = in_l[i] + fb * wl[i];
            xr[i] = in_r[i] + fb * wr[i];
        }
        enaga_delay_write_block(&f->left, xl, m);
        enaga_delay_write_block(&f->right, xr, m);
        for (i = 0; i < m; i++) {
            out_l[i] += mix * wl[i];
            out_r[i] += mix * wr[i];
        }
        phase += (uint32_t)m * step;
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
    f->phase = phase;
}

/* ---- Phaser ----
 *
 * Each stage is a first-order all-pass in transposed form, y = a x + s, s = x - a y, with a = (t - 1) / (t + 1),
 * t = tan(pi f / rate). The sweep is computed every PHASER_CONTROL samples (counted across calls, so the output
 * doesn't depend on the block size), and the coefficient steps there in a straight line. The two channels go
 * through the stages in one loop, so their dependency chains overlap. */

#define PHASER_CONTROL 16

static float phaser_coefficient(const enaga_phaser *p, float t) {
    const float f = p->low * enaga_exp2(p->octaves * (0.5f + 0.5f * enaga_sin_turns(t)));
    const float k = enaga_tan_pi(f);
    return (k - 1.0f) * enaga_reciprocal(k + 1.0f);
}

void enaga_phaser_init(enaga_phaser *p, float rate) {
    int i;
    for (i = 0; i < ENAGA_PHASER_STAGES; i++) p->state_l[i] = p->state_r[i] = 0.0f;
    p->last_l = p->last_r = 0.0f;
    p->phase = p->step = 0;
    p->rate = rate;
    p->countdown = 0;
    p->delta_l = p->delta_r = 0.0f;
    enaga_phaser_set(p, 0.5f, 200.0f, 4000.0f, 0.0f, 4);
    p->coef_l = phaser_coefficient(p, 0.0f);
    p->coef_r = phaser_coefficient(p, 0.25f);
}

void enaga_phaser_set(enaga_phaser *p, float sweep_hz, float low_hz, float high_hz, float feedback, int stages) {
    const float inv = enaga_reciprocal(p->rate);
    const float low = enaga_clamp(low_hz * inv, 20.0f * inv, 0.45f);
    const float high = enaga_clamp(high_hz * inv, low, 0.45f);
    p->step = (uint32_t)(int32_t)(enaga_clamp(sweep_hz * inv, 0.0f, 20.0f / 8000.0f) * 4294967296.0f);
    p->low = low;
    p->octaves = enaga_log2(high * enaga_reciprocal(low));
    p->feedback = enaga_clamp(feedback, -0.9f, 0.9f);
    stages = stages < 2 ? 2 : stages > ENAGA_PHASER_STAGES ? ENAGA_PHASER_STAGES : stages;
    p->stages = stages & ~1;
}

/* m samples through the stages with the coefficients stepping by dl, dr. One copy of the loop for each stage count,
 * the stages written out (PHASER_STAGE), so each is a straight chain cl6x can pipeline across samples: a loop over
 * the stages inside the sample loop ran its prologue and epilogue every sample. */
#define PHASER_STAGE(k)                                                                                               \
    {                                                                                                                 \
        const float ol = al * xl + s##k##l, or_ = ar * xr + s##k##r;                                                  \
        s##k##l = xl - al * ol;                                                                                       \
        s##k##r = xr - ar * or_;                                                                                      \
        xl = ol;                                                                                                      \
        xr = or_;                                                                                                     \
    }
#define PHASER_LOOP(STAGES)                                                                                           \
    for (i = 0; i < m; i++) {                                                                                         \
        float xl = in_l[i] + fb * yl, xr = in_r[i] + fb * yr;                                                         \
        al += dl;                                                                                                     \
        ar += dr;                                                                                                     \
        STAGES                                                                                                        \
        yl = xl;                                                                                                      \
        yr = xr;                                                                                                      \
        out_l[i] += mix * yl;                                                                                         \
        out_r[i] += mix * yr;                                                                                         \
    }
#define S2 PHASER_STAGE(0) PHASER_STAGE(1)
#define S4 S2 PHASER_STAGE(2) PHASER_STAGE(3)
#define S6 S4 PHASER_STAGE(4) PHASER_STAGE(5)
#define S8 S6 PHASER_STAGE(6) PHASER_STAGE(7)
#define S10 S8 PHASER_STAGE(8) PHASER_STAGE(9)
#define S12 S10 PHASER_STAGE(10) PHASER_STAGE(11)

static void phaser_run(enaga_phaser *p, const float *restrict in_l, const float *restrict in_r, float *out_l,
                       float *out_r, int m, float mix, float dl, float dr) {
    const float fb = p->feedback;
    float al = p->coef_l, ar = p->coef_r, yl = p->last_l, yr = p->last_r;
    float s0l = p->state_l[0], s1l = p->state_l[1], s2l = p->state_l[2], s3l = p->state_l[3], s4l = p->state_l[4],
          s5l = p->state_l[5], s6l = p->state_l[6], s7l = p->state_l[7], s8l = p->state_l[8], s9l = p->state_l[9],
          s10l = p->state_l[10], s11l = p->state_l[11];
    float s0r = p->state_r[0], s1r = p->state_r[1], s2r = p->state_r[2], s3r = p->state_r[3], s4r = p->state_r[4],
          s5r = p->state_r[5], s6r = p->state_r[6], s7r = p->state_r[7], s8r = p->state_r[8], s9r = p->state_r[9],
          s10r = p->state_r[10], s11r = p->state_r[11];
    int i;
    switch (p->stages) {
    case 2: PHASER_LOOP(S2) break;
    case 4: PHASER_LOOP(S4) break;
    case 6: PHASER_LOOP(S6) break;
    case 8: PHASER_LOOP(S8) break;
    case 10: PHASER_LOOP(S10) break;
    default: PHASER_LOOP(S12) break;
    }
    p->state_l[0] = s0l; p->state_l[1] = s1l; p->state_l[2] = s2l; p->state_l[3] = s3l; p->state_l[4] = s4l;
    p->state_l[5] = s5l; p->state_l[6] = s6l; p->state_l[7] = s7l; p->state_l[8] = s8l; p->state_l[9] = s9l;
    p->state_l[10] = s10l; p->state_l[11] = s11l;
    p->state_r[0] = s0r; p->state_r[1] = s1r; p->state_r[2] = s2r; p->state_r[3] = s3r; p->state_r[4] = s4r;
    p->state_r[5] = s5r; p->state_r[6] = s6r; p->state_r[7] = s7r; p->state_r[8] = s8r; p->state_r[9] = s9r;
    p->state_r[10] = s10r; p->state_r[11] = s11r;
    p->coef_l = al;
    p->coef_r = ar;
    p->last_l = yl;
    p->last_r = yr;
}
#undef S2
#undef S4
#undef S6
#undef S8
#undef S10
#undef S12
#undef PHASER_LOOP
#undef PHASER_STAGE

void enaga_phaser_process(enaga_phaser *p, const float *in_l, const float *in_r, float *out_l, float *out_r, int n,
                          float mix) {
    while (n > 0) {
        int m;
        if (p->countdown == 0) {                /* a control point: aim at the next one */
            const float t = enaga_unipolar(p->phase + (uint32_t)PHASER_CONTROL * p->step);
            p->countdown = PHASER_CONTROL;
            p->delta_l = (phaser_coefficient(p, t) - p->coef_l) * (1.0f / PHASER_CONTROL);
            p->delta_r = (phaser_coefficient(p, t + 0.25f) - p->coef_r) * (1.0f / PHASER_CONTROL);
        }
        m = n < p->countdown ? n : p->countdown;
        phaser_run(p, in_l, in_r, out_l, out_r, m, mix, p->delta_l, p->delta_r);
        p->phase += (uint32_t)m * p->step;
        p->countdown -= m;
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
}

/* ---- Tremolo ----
 *
 * The gain is 1 - depth (1 - v) / 2 for the sweep's v in -1..1, so depth 1 reaches silence at the trough; v is the
 * sine times `sharpness`, clamped, which squares it off. With spread 0.5 the channels' gains add to 2 - depth: an
 * auto-pan whose sum stays level. */

void enaga_tremolo_init(enaga_tremolo *t) {
    t->phase = t->step = t->spread = 0;
    t->depth = 0.0f;
    t->sharpness = 1.0f;
}

void enaga_tremolo_set(enaga_tremolo *t, float rate_hz, float depth, float shape, float spread, float rate) {
    t->step = (uint32_t)(int32_t)(enaga_clamp(rate_hz * enaga_reciprocal(rate), 0.0f, 40.0f / 8000.0f) * 4294967296.0f);
    t->depth = enaga_clamp(depth, 0.0f, 1.0f);
    t->sharpness = 1.0f + 9.0f * enaga_clamp(shape, 0.0f, 1.0f);
    t->spread = (uint32_t)(enaga_clamp(spread, 0.0f, 1.0f) * 4294967295.0f);
}

void enaga_tremolo_process(enaga_tremolo *t, const float *in_l, const float *in_r, float *out_l, float *out_r, int n) {
    const float half = 0.5f * t->depth, sharp = t->sharpness, base = 1.0f - half;
    const uint32_t step = t->step, spread = t->spread, phase = t->phase;
    int i;
    for (i = 0; i < n; i++) {
        const uint32_t at = phase + (uint32_t)i * step;
        const float vl = enaga_clamp(sharp * enaga_sin_turns(enaga_unipolar(at)), -1.0f, 1.0f);
        const float vr = enaga_clamp(sharp * enaga_sin_turns(enaga_unipolar(at + spread)), -1.0f, 1.0f);
        out_l[i] = in_l[i] * (base + half * vl);
        out_r[i] = in_r[i] * (base + half * vr);
    }
    t->phase = phase + (uint32_t)n * step;
}

/* ---- Saturator ----
 *
 * y = makeup (tanh(drive x + bias) - tanh(bias)), then a DC blocker at 10 Hz (the bias makes the curve
 * asymmetric, which shifts a signal's mean), then dry and wet mixed. makeup is 1 / (tanh(drive + bias) - offset),
 * so a full-scale input comes out at full scale. */

void enaga_saturator_init(enaga_saturator *s, float rate) {
    s->dc_l.x1 = s->dc_l.y1 = s->dc_r.x1 = s->dc_r.y1 = 0.0f;
    s->dc = enaga_dc_blocker_coefficient(10.0f, rate);
    enaga_saturator_set(s, 6.0f, 0.0f, 1.0f);
}

void enaga_saturator_set(enaga_saturator *s, float drive_db, float bias, float mix) {
    s->drive = enaga_db_to_gain(enaga_clamp(drive_db, 0.0f, 40.0f));
    s->bias = enaga_clamp(bias, 0.0f, 1.0f);
    s->offset = enaga_tanh(s->bias);
    s->makeup = enaga_reciprocal(enaga_tanh(s->drive + s->bias) - s->offset);
    s->mix = enaga_clamp(mix, 0.0f, 1.0f);
}

#define SATURATOR_CHUNK 64

void enaga_saturator_process(enaga_saturator *s, const float *in_l, const float *in_r, float *out_l, float *out_r,
                             int n) {
    const float drive = s->drive, bias = s->bias, offset = s->offset, wet = s->mix * s->makeup, dry = 1.0f - s->mix;
    const float r = s->dc;
    float xl = s->dc_l.x1, yl = s->dc_l.y1, xr = s->dc_r.x1, yr = s->dc_r.y1;
    while (n > 0) {
        const int m = n < SATURATOR_CHUNK ? n : SATURATOR_CHUNK;
        float cl[SATURATOR_CHUNK], cr[SATURATOR_CHUNK];
        int i;
        for (i = 0; i < m; i++) {               /* the curve: no dependency between samples, so it pipelines */
            cl[i] = enaga_tanh(drive * in_l[i] + bias) - offset;
            cr[i] = enaga_tanh(drive * in_r[i] + bias) - offset;
        }
        for (i = 0; i < m; i++) {               /* the DC blocker, as enaga_dc_blocker_step, and the mix */
            const float a = cl[i], b = cr[i];
            yl = a - xl + r * yl;
            yr = b - xr + r * yr;
            xl = a;
            xr = b;
            out_l[i] = dry * in_l[i] + wet * yl;
            out_r[i] = dry * in_r[i] + wet * yr;
        }
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
    s->dc_l.x1 = xl;
    s->dc_l.y1 = yl;
    s->dc_r.x1 = xr;
    s->dc_r.y1 = yr;
}
