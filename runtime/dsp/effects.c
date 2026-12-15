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

void enaga_chorus_feed(enaga_chorus *c, const float *in_l, const float *in_r, int n) {
    enaga_delay_write_block(&c->left, in_l, n);
    enaga_delay_write_block(&c->right, in_r, n);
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

void enaga_flanger_set(enaga_flanger *f, float sweep_hz, float delay_s, float depth, float feedback) {
    const float floor = flanger_floor(f->rate);
    float centre = enaga_clamp(delay_s, 0.0005f, 0.01f) * f->rate;
    centre = centre > floor ? centre : floor;
    f->step = (uint32_t)(int32_t)(enaga_clamp(sweep_hz, 0.0f, 20.0f) * enaga_reciprocal(f->rate) * 4294967296.0f);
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

void enaga_tremolo_init(enaga_tremolo *t, float rate) {
    t->phase = t->step = t->spread = 0;
    t->depth = 0.0f;
    t->sharpness = 1.0f;
    t->rate = rate;
}

void enaga_tremolo_set(enaga_tremolo *t, float rate_hz, float depth, float shape, float spread) {
    t->step = (uint32_t)(int32_t)(enaga_clamp(rate_hz, 0.0f, 40.0f) * enaga_reciprocal(t->rate) * 4294967296.0f);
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

/* ---- Auto-wah ----
 *
 * A peak follower on the louder channel sets the filter every AUTOWAH_CONTROL samples (counted across calls, so
 * the output doesn't depend on the block size): the cutoff rises from low by octaves x the envelope times the
 * gain, up to 1. The coefficients are held between control points; the envelope moves little in 16 samples. The
 * band-pass output is scaled by k (1 / q) so its peak is at 0 dB whatever the resonance. */

#define AUTOWAH_CONTROL 16

static void autowah_coefficients(enaga_autowah *w) {
    const float position = enaga_clamp(w->envelope * w->gain, 0.0f, 1.0f);
    const float g = enaga_tan_pi(w->low * enaga_exp2(w->octaves * position));
    const float a1 = enaga_reciprocal(1.0f + g * (g + w->k));
    w->c.a1 = a1;
    w->c.a2 = g * a1;
    w->c.a3 = g * g * a1;
    w->c.k = w->k;
}

void enaga_autowah_init(enaga_autowah *w, float rate) {
    w->left.s1 = w->left.s2 = w->right.s1 = w->right.s2 = 0.0f;
    w->envelope = 0.0f;
    w->rate = rate;
    w->countdown = 0;
    enaga_autowah_set(w, 0.5f, 300.0f, 2500.0f, 4.0f, 0.005f, 0.1f, ENAGA_SVF_BAND, 1.0f);
    autowah_coefficients(w);
}

void enaga_autowah_set(enaga_autowah *w, float sensitivity, float low_hz, float high_hz, float q, float attack_s,
                       float release_s, int output, float mix) {
    const float inv = enaga_reciprocal(w->rate);
    const float low = enaga_clamp(low_hz * inv, 20.0f * inv, 0.45f);
    const float high = enaga_clamp(high_hz * inv, low, 0.45f);
    w->low = low;
    w->octaves = enaga_log2(high * enaga_reciprocal(low));
    w->gain = enaga_db_to_gain(40.0f * enaga_clamp(sensitivity, 0.0f, 1.0f));
    w->k = enaga_reciprocal(enaga_clamp(q, 0.5f, 20.0f));
    w->attack = 1.0f - enaga_exp(-enaga_reciprocal(enaga_clamp(attack_s, 0.0001f, 1.0f) * w->rate));
    w->release = 1.0f - enaga_exp(-enaga_reciprocal(enaga_clamp(release_s, 0.001f, 5.0f) * w->rate));
    w->output = output == ENAGA_SVF_LOW ? ENAGA_SVF_LOW : ENAGA_SVF_BAND;
    w->mix = enaga_clamp(mix, 0.0f, 1.0f);
}

void enaga_autowah_process(enaga_autowah *w, const float *in_l, const float *in_r, float *out_l, float *out_r, int n) {
    const float attack = w->attack, release = w->release, dry = 1.0f - w->mix;
    /* the output as band + choose (low - band): the band-pass scaled by k, or the low-pass */
    const float choose = w->output == ENAGA_SVF_LOW ? 1.0f : 0.0f, band_gain = choose > 0.0f ? 1.0f : w->k;
    while (n > 0) {
        int m, i;
        float env = w->envelope;
        if (w->countdown == 0) {
            autowah_coefficients(w);
            w->countdown = AUTOWAH_CONTROL;
        }
        m = n < w->countdown ? n : w->countdown;
        for (i = 0; i < m; i++) {               /* the follower */
            const float a = enaga_abs(in_l[i]), b = enaga_abs(in_r[i]), x = a > b ? a : b;
            env += (x > env ? attack : release) * (x - env);
        }
        w->envelope = env;
        {
            const float a1 = w->c.a1, a2 = w->c.a2, a3 = w->c.a3, wet = w->mix;
            float s1l = w->left.s1, s2l = w->left.s2, s1r = w->right.s1, s2r = w->right.s2;
            for (i = 0; i < m; i++) {           /* the filter, both channels in one loop (enaga_svf_step) */
                const float xl = in_l[i], xr = in_r[i];
                const float v3l = xl - s2l, v3r = xr - s2r;
                const float v1l = a1 * s1l + a2 * v3l, v1r = a1 * s1r + a2 * v3r;
                const float v2l = s2l + a2 * s1l + a3 * v3l, v2r = s2r + a2 * s1r + a3 * v3r;
                const float bl = band_gain * v1l, br = band_gain * v1r;
                s1l = 2.0f * v1l - s1l;
                s2l = 2.0f * v2l - s2l;
                s1r = 2.0f * v1r - s1r;
                s2r = 2.0f * v2r - s2r;
                out_l[i] = dry * xl + wet * (bl + choose * (v2l - bl));
                out_r[i] = dry * xr + wet * (br + choose * (v2r - br));
            }
            w->left.s1 = s1l;
            w->left.s2 = s2l;
            w->right.s1 = s1r;
            w->right.s2 = s2r;
        }
        w->countdown -= m;
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
}

/* ---- Tape ----
 *
 * Each chunk: the saturated input (tanh, scaled so full scale stays full scale) is written to a line after it is
 * read at a delay that wanders about `centre` by a slow sine (wow, 0.6 Hz) and a fast one (flutter, 6.3 Hz); the
 * read goes through a one-pole high cut, and hiss (white noise) is added. Read before write, as the chorus: the
 * delay stays over the chunk. Both channels wander together, as on one tape. */

#define TAPE_CHUNK 64
#define TAPE_WOW_HZ 0.6f
#define TAPE_FLUTTER_HZ 6.3f

static uint32_t tape_size(float rate) { return enaga_delay_size((uint32_t)(0.012f * rate) + TAPE_CHUNK + 4); }

uint32_t enaga_tape_memory(float rate) { return 2 * tape_size(rate); }

void enaga_tape_init(enaga_tape *t, float *memory, float rate) {
    const uint32_t size = tape_size(rate);
    const float inv = enaga_reciprocal(rate);
    enaga_delay_init(&t->left, memory, size);
    enaga_delay_init(&t->right, memory + size, size);
    t->wow_phase = t->flutter_phase = 0;
    t->wow_step = (uint32_t)(TAPE_WOW_HZ * inv * 4294967296.0f);
    t->flutter_step = (uint32_t)(TAPE_FLUTTER_HZ * inv * 4294967296.0f);
    t->cut_l.y = t->cut_r.y = 0.0f;
    t->noise = 0x2545F491u;
    t->rate = rate;
    enaga_tape_set(t, 6.0f, 0.3f, 0.3f, 12000.0f, -120.0f);
}

void enaga_tape_set(enaga_tape *t, float drive_db, float wow, float flutter, float cutoff_hz, float hiss_db) {
    /* A sine of depth A samples at f Hz bends the pitch by up to 2 pi f A / rate: wow 1 is 1.16 % (20 cents),
     * flutter 1 0.87 % (15 cents). */
    const float rate = t->rate;
    t->wow = enaga_clamp(wow, 0.0f, 1.0f) * 0.0116f * rate * (1.0f / (2.0f * ENAGA_PI * TAPE_WOW_HZ));
    t->flutter = enaga_clamp(flutter, 0.0f, 1.0f) * 0.0087f * rate * (1.0f / (2.0f * ENAGA_PI * TAPE_FLUTTER_HZ));
    t->centre = 0.005f * rate;
    if (t->centre < t->wow + t->flutter + TAPE_CHUNK + 1) t->centre = t->wow + t->flutter + TAPE_CHUNK + 1;
    t->drive = enaga_db_to_gain(enaga_clamp(drive_db, 0.0f, 24.0f));
    t->makeup = enaga_reciprocal(enaga_tanh(t->drive));
    t->tone = enaga_one_pole_coefficient(enaga_clamp(cutoff_hz, 1000.0f, 0.45f * rate < 20000.0f ? 0.45f * rate : 20000.0f), rate);
    hiss_db = enaga_clamp(hiss_db, -120.0f, -30.0f);
    t->hiss = hiss_db <= -120.0f ? 0.0f : enaga_db_to_gain(hiss_db);
}

void enaga_tape_process(enaga_tape *t, const float *in_l, const float *in_r, float *out_l, float *out_r, int n) {
    const float centre = t->centre, wow = t->wow, flutter = t->flutter, drive = t->drive, makeup = t->makeup;
    const float tone = t->tone, hiss = t->hiss;
    const uint32_t wow_step = t->wow_step, flutter_step = t->flutter_step;
    float yl = t->cut_l.y, yr = t->cut_r.y;
    uint32_t noise = t->noise;
    while (n > 0) {
        const int m = n < TAPE_CHUNK ? n : TAPE_CHUNK;
        float d[TAPE_CHUNK], sl[TAPE_CHUNK], sr[TAPE_CHUNK], wl[TAPE_CHUNK], wr[TAPE_CHUNK];
        int i;
        for (i = 0; i < m; i++) {               /* the delays, then the curve: one loop is too big to pipeline */
            const float a = enaga_sin_turns(enaga_unipolar(t->wow_phase + (uint32_t)i * wow_step));
            const float b = enaga_sin_turns(enaga_unipolar(t->flutter_phase + (uint32_t)i * flutter_step));
            d[i] = centre + wow * a + flutter * b;
        }
        for (i = 0; i < m; i++) {
            sl[i] = makeup * enaga_tanh(drive * in_l[i]);
            sr[i] = makeup * enaga_tanh(drive * in_r[i]);
        }
        enaga_delay_read_linear(&t->left, d, wl, m);
        enaga_delay_read_linear(&t->right, d, wr, m);
        enaga_delay_write_block(&t->left, sl, m);
        enaga_delay_write_block(&t->right, sr, m);
        for (i = 0; i < m; i++) {               /* the high cut */
            yl += tone * (wl[i] - yl);
            yr += tone * (wr[i] - yr);
            out_l[i] = yl;
            out_r[i] = yr;
        }
        if (hiss > 0.0f)                        /* the hiss: one draw a sample, its halves for the two channels */
            for (i = 0; i < m; i++) {
                const uint32_t x = enaga_xorshift(&noise);
                out_l[i] += hiss * enaga_bipolar(x);
                out_r[i] += hiss * enaga_bipolar(x << 16 | x >> 16);
            }
        t->wow_phase += (uint32_t)m * wow_step;
        t->flutter_phase += (uint32_t)m * flutter_step;
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
    t->cut_l.y = yl;
    t->cut_r.y = yr;
    t->noise = noise;
}

/* ---- Pitch shifter ----
 *
 * Tap A reads the line at floor + window x u, u a fraction of the window that moves by (1 - ratio) / window a
 * sample: the delay shrinking reads faster (higher), growing reads slower. When u wraps, tap A jumps a window; tap
 * B, half a window on, is then at full gain, and the gains (sin^2 and cos^2 of pi u) cross so each tap is silent at
 * its jump. Chunks of PITCH_CHUNK read before they write, so the delay never goes under the chunk (floor). */

#define PITCH_CHUNK 16

static uint32_t pitch_size(float rate) { return enaga_delay_size((uint32_t)(0.1f * rate) + PITCH_CHUNK + 4); }

uint32_t enaga_pitch_shifter_memory(float rate) { return 2 * pitch_size(rate); }

void enaga_pitch_shifter_init(enaga_pitch_shifter *p, float *memory, float rate) {
    const uint32_t size = pitch_size(rate);
    enaga_delay_init(&p->left, memory, size);
    enaga_delay_init(&p->right, memory + size, size);
    p->phase = 0;
    p->rate = rate;
    p->floor = PITCH_CHUNK + 1;
    enaga_pitch_shifter_set(p, 0.0f, 0.05f);
}

void enaga_pitch_shifter_set(enaga_pitch_shifter *p, float semitones, float window_s) {
    const float ratio = enaga_semitones(enaga_clamp(semitones, -24.0f, 24.0f));
    p->window = enaga_clamp(window_s, 0.02f, 0.1f) * p->rate;
    p->step = (int32_t)((1.0f - ratio) * enaga_reciprocal(p->window) * 4294967296.0f);
}

void enaga_pitch_shifter_process(enaga_pitch_shifter *p, const float *in_l, const float *in_r, float *out_l,
                                 float *out_r, int n, float mix) {
    const float window = p->window, floor = p->floor;
    const uint32_t step = (uint32_t)p->step;
    uint32_t phase = p->phase;
    while (n > 0) {
        const int m = n < PITCH_CHUNK ? n : PITCH_CHUNK;
        float da[PITCH_CHUNK], db[PITCH_CHUNK], ga[PITCH_CHUNK], al[PITCH_CHUNK], bl[PITCH_CHUNK], ar[PITCH_CHUNK],
            br[PITCH_CHUNK];
        int i;
        for (i = 0; i < m; i++) {
            const uint32_t at = phase + (uint32_t)i * step;
            const float ua = enaga_unipolar(at), ub = enaga_unipolar(at + 0x80000000u);
            da[i] = floor + window * ua;
            db[i] = floor + window * ub;
            ga[i] = 0.5f - 0.5f * enaga_cos_turns(ua);
        }
        enaga_delay_read_linear(&p->left, da, al, m);
        enaga_delay_read_linear(&p->left, db, bl, m);
        enaga_delay_read_linear(&p->right, da, ar, m);
        enaga_delay_read_linear(&p->right, db, br, m);
        enaga_delay_write_block(&p->left, in_l, m);
        enaga_delay_write_block(&p->right, in_r, m);
        for (i = 0; i < m; i++) {
            out_l[i] += mix * (bl[i] + ga[i] * (al[i] - bl[i]));
            out_r[i] += mix * (br[i] + ga[i] * (ar[i] - br[i]));
        }
        phase += (uint32_t)m * step;
        in_l += m;
        in_r += m;
        out_l += m;
        out_r += m;
        n -= m;
    }
    p->phase = phase;
}
