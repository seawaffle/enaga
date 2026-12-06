/* Enaga DSP: envelopes (include/enaga/dsp.h). Built by cl6x when installed, else GCC.
 *
 * enaga_envelope_render works eight steps at a time while a stage goes on (envelope_chunks), and steps one at a
 * time where a stage ends (envelope_steps). envelope_steps gives the same values as enaga_envelope_step, without
 * branches in the loops: attack, decay and sustain share one loop that selects between the attack and decay updates
 * (decay and sustain are the same update; only the stage's name changes), and release clamps at zero, after which
 * it stays there as an idle envelope would. With sustain 0 the level drops to 0 where it settles and the envelope is
 * idle; it stays at 0 as an idle one would. A block with a hold to start or under way takes the steps one by one:
 * the hold is a short stretch at 1. */
#include <enaga/dsp.h>

static void __attribute__((noinline)) envelope_steps(enaga_envelope *e, const enaga_envelope_shape *s,
                                                     float *restrict out, int n) {
    float l = e->level;
    int i;
    if (s->hold && (e->stage == ENAGA_ENV_ATTACK || e->stage == ENAGA_ENV_HOLD)) {
        for (i = 0; i < n; i++) out[i] = enaga_envelope_step(e, s);
        return;
    }
    switch (e->stage) {
    case ENAGA_ENV_ATTACK:
    case ENAGA_ENV_DECAY:
    case ENAGA_ENV_SUSTAIN: {
        const float a = s->attack, d = s->decay, sustain = s->sustain;
        const int zero = sustain <= 0.0f;
        int attack = e->stage == ENAGA_ENV_ATTACK, decay = e->stage == ENAGA_ENV_DECAY, ended = 0;
        for (i = 0; i < n; i++) {
            float la = l + a * (ENAGA_ENV_ATTACK_TARGET - l), ld = l + d * (sustain - l);
            int peak = attack & (la >= 1.0f);
            int settled = (!attack) & decay & (ld - sustain < 1e-4f);
            int ends = (!attack) & zero & (ld < 1e-4f);        /* sustain 0: done (then 0 steps to 0) */
            l = attack ? (peak ? 1.0f : la) : ends ? 0.0f : ld;
            decay = (decay | peak) & (!settled);
            attack &= (!peak);
            ended |= ends;
            out[i] = l;
        }
        e->stage = ended ? ENAGA_ENV_IDLE : attack ? ENAGA_ENV_ATTACK : decay ? ENAGA_ENV_DECAY : ENAGA_ENV_SUSTAIN;
        break;
    }
    case ENAGA_ENV_RELEASE: {
        const float r = s->release;
        for (i = 0; i < n; i++) {
            float lr = l + r * (-0.001f - l);
            l = lr <= 0.0f ? 0.0f : lr;
            out[i] = l;
        }
        if (l <= 0.0f) e->stage = ENAGA_ENV_IDLE;
        break;
    }
    default:
        for (i = 0; i < n; i++) out[i] = l;
        break;
    }
    e->level = l;
}

enum { CHUNK = 8 };

/* Eight steps at a time, from the segment's closed form: k steps of l += c * (target - l) take l to l - p[k-1] * d,
 * where d = l - target and p[k-1] = 1 - (1 - c)^k. The loop carries only d, d -= p[7] * d a chunk, and has no exit,
 * so cl6x pipelines it. p comes from p += c * (1 - p), and 1 - p is never formed: both keep their precision for a
 * small c, which 1 - c in float would not. A segment heads straight for its target, so the chunks whose last level
 * has not reached the stage's end come first; the second loop counts them. The chunk where the stage ends, and the
 * rest of the block, go to envelope_steps. Returns the steps done. */
static int envelope_chunks(enaga_envelope *e, const enaga_envelope_shape *s, float *restrict out, int n) {
    float c, target, d, l, p[CHUNK], sense = -1.0f, edge = 1e-4f;   /* the stage ends where sense * (l - edge) >= 0 */
    int i, j, done, chunks = n / CHUNK;
    switch (e->stage) {
    case ENAGA_ENV_ATTACK: c = s->attack; target = ENAGA_ENV_ATTACK_TARGET; sense = 1.0f; edge = 1.0f; break;
    case ENAGA_ENV_DECAY:
    case ENAGA_ENV_SUSTAIN: c = s->decay; target = s->sustain; if (target > 0.0f) sense = 1.0f, edge = 1e30f; break;
    case ENAGA_ENV_RELEASE: c = s->release; target = -0.001f; edge = 0.0f; break;
    default: return 0;
    }
    p[0] = c;
    for (j = 1; j < CHUNK; j++) p[j] = p[j - 1] + c * (1.0f - p[j - 1]);
    d = e->level - target;
    for (i = 0; i < chunks; i++) {
        l = target + d;
        for (j = 0; j < CHUNK; j++) out[CHUNK * i + j] = l - p[j] * d;
        d -= p[CHUNK - 1] * d;
    }
    for (i = done = 0; i < chunks; i++) done += sense * (out[CHUNK * i + CHUNK - 1] - edge) < 0.0f;
    if (!done) return 0;
    done *= CHUNK;
    e->level = out[done - 1];
    if (e->stage == ENAGA_ENV_DECAY && e->level - s->sustain < 1e-4f) e->stage = ENAGA_ENV_SUSTAIN;
    return done;
}

void enaga_envelope_render(enaga_envelope *e, const enaga_envelope_shape *s, float *restrict out, int n) {
    const float l = e->level;
    int i;
    if (e->stage == ENAGA_ENV_SUSTAIN && l + s->decay * (s->sustain - l) == l) {   /* held where steps stay */
        for (i = 0; i < n; i++) out[i] = l;
        return;
    }
    i = envelope_chunks(e, s, out, n);
    if (i < n) envelope_steps(e, s, out + i, n - i);
}

void enaga_smoother_render(enaga_smoother *s, float *out, int n) {
    float v = s->value, t = s->target, a = s->a;
    int i;
    if (v == t) {                           /* at rest: every step gives the target */
        for (i = 0; i < n; i++) out[i] = t;
        return;
    }
    for (i = 0; i < n; i++) {
        float w = v + a * (t - v);
        out[i] = v = w == v ? t : w;
    }
    s->value = v;
}
