// Capacity benchmark, B6 (docs/benchmark-plan.md): what a cache miss costs on the unit, for the emulator's cache
// model (smpltrek-re's S7: it counts misses by function and could charge these as cycles) and for developers.
//
// Each figure is cycles per access, in tenths (123 = 12.3 cycles), the least of kRepeats runs; the audio interrupt
// runs meanwhile, so a run it lands in is slower and the least is the clean one.
//   chase_l1d        a pointer chase over 64 lines in 4 KiB: L1D hits, the loop's own cost
//   chase_l2         a chase over three lines 16 KiB apart in each of L1D's 256 sets (768 lines, 48 KiB), second
//                    pass: L1D is two-way, so every load misses it and hits L2 (smpltrek-re's layout; session 20's
//                    version read the chain into L1D first and timed hits)
//   load_l2_overlap  512 lines (64 B apart) just written (into L2: L1D doesn't allocate on a write) and cleared from
//                    L1D, loaded with no dependence between loads (eight in flight): a miss's cost when they overlap
//   load_ddr_overlap 2,048 lines of an untouched region loaded with no dependence: overlapped L2 misses
//   store_l1d_256    a store to each of 256 lines L1D holds: the baseline
//   store_l2_16, store_l2_256, store_l2_1024   a store to each of 16, 256 or 1,024 lines (64 B apart) that L2 holds
//                    and L1D doesn't (a 128 KiB block read twice, its first 64 KiB): a store that misses L1D and
//                    hits L2, by burst length (smpltrek-re's replies of 2026-12-07 ask for these)
//   chase_ddr        a chase over 2,048 lines (128 B apart) in a 256 KiB region not touched before: L2 misses
//                    served by DDR (a new region each run)
//   chase_ddr_dirty  the same right after another 256 KiB region was written line by line: each L2 miss also writes
//                    back a dirty line
//   store_ddr        a store to each of 2,048 lines (128 B apart) of an untouched region: L2 store misses
//   copy_1k ... copy_1m  memcpy from DDR to DDR, cycles per KiB (not tenths), sources not in the cache
//   code_compact, code_large   the same 4,096 dependent steps (a multiply and an add each) run as a short loop and
//                    as straight-line code of more than 32 KiB, cycles per step in tenths, the least of 7 runs: what
//                    the program cache (L1P) costs when the code doesn't fit (smpltrek-re's suggestion of
//                    2026-12-07: the emulator models only the data caches)
//   code_compact_warm  code_compact called twice in a row, the second timed: its code already in L1P
//   code_compact_1k  the same loop for 1,024 steps (cold, after code_large): a cost once a call shows as more a step
//   branch_packed, branch_spread   4,096 steps as 512 calls of 64 small functions in turn (8 steps each), the
//                    functions packed together (about 3 KiB) or each on its own 1 KiB (64 KiB, twice L1P): what a
//                    branch to code L1P doesn't hold costs (smpltrek-re's reply to session 23)
//   call_packed2, call_spread2, call_packed8, call_spread8   the same 512 calls with functions of 2 or 8 fetch
//                    packets (3 or 19 steps), packed or 1 KiB apart: cycles a call in tenths. A cost a call reads the
//                    same spread-over-packed for both sizes; a cost a packet, four times as much for 8
//                    (smpltrek-re's reply to session 24)
//   call_packed8_warm  call_packed8 run twice in a row, the second timed: its 16 KiB already in L1P (smpltrek-re's
//                    reply to session 25: is call_packed8's 6 cycles a call over the emulator the cache at all?)
//   call_l2_hit, call_l2_miss   512 calls round 16 copies of one 4-packet function made at run time, 4 KiB apart
//                    (L1P misses them, L2 holds them) or 64 KiB apart (one L2 set, four ways: L2 misses them too),
//                    cycles a call in tenths: what a code fetch from DDR costs
//   sleep_*, awake_* the processor's cycle counter (TSCL) against the audio blocks (750 a second, from the codec's
//                    own crystal) and Enaga's milliseconds over 5 s, first with IDLE powering the megamodule down as
//                    Enaga sets it (PDCCMD's MEGPD), then 5 s with MEGPD clear, after which PDCCMD is put back as it
//                    was. tscl in thousands of cycles; tim12 TIMER64P0's count at the end; prd12 its period
//                    (smpltrek-re's unit readings, item 1: does TSCL stop during the sleeps and carry on after?)
// Lines "B6 name value", one every 20 ms from update() (the log keeps 32 lines), then "B6 done".
#include <enaga/app.hpp>

#include <cstdint>
#include <enaga/string.h>

namespace {

// One step of the code-size test: a dependent multiply and add, with an empty asm so GCC can't fold steps together.
#define CODE_STEP x = x * 1664525u + 1013904223u; asm volatile("" : "+r"(x));
#define CODE_STEP8 CODE_STEP CODE_STEP CODE_STEP CODE_STEP CODE_STEP CODE_STEP CODE_STEP CODE_STEP
#define CODE_STEP64 CODE_STEP8 CODE_STEP8 CODE_STEP8 CODE_STEP8 CODE_STEP8 CODE_STEP8 CODE_STEP8 CODE_STEP8
#define CODE_STEP512 CODE_STEP64 CODE_STEP64 CODE_STEP64 CODE_STEP64 CODE_STEP64 CODE_STEP64 CODE_STEP64 CODE_STEP64

__attribute__((noinline)) uint32_t code_large(uint32_t x) {   // 4,096 steps in a row
    CODE_STEP512 CODE_STEP512 CODE_STEP512 CODE_STEP512 CODE_STEP512 CODE_STEP512 CODE_STEP512 CODE_STEP512
    return x;
}

__attribute__((noinline)) uint32_t code_compact(uint32_t x) {  // the same 4,096 steps as a loop of 8 at a time
    for (int i = 0; i < 512; i++) { CODE_STEP8 }
    return x;
}

__attribute__((noinline)) uint32_t code_compact_short(uint32_t x) {   // 1,024 steps
    for (int i = 0; i < 128; i++) { CODE_STEP8 }
    return x;
}

// 64 functions of 8 steps each, packed, and the same 64 each aligned to 1 KiB.
#define PACKED_FN(n) __attribute__((noinline)) uint32_t packed##n(uint32_t x) { CODE_STEP8 return x; }
#define SPREAD_FN(n) __attribute__((noinline, aligned(1024))) uint32_t spread##n(uint32_t x) { CODE_STEP8 return x; }
#define FN8(F, a) F(a##0) F(a##1) F(a##2) F(a##3) F(a##4) F(a##5) F(a##6) F(a##7)
FN8(PACKED_FN, 0) FN8(PACKED_FN, 1) FN8(PACKED_FN, 2) FN8(PACKED_FN, 3)       // all the packed ones first, together
FN8(PACKED_FN, 4) FN8(PACKED_FN, 5) FN8(PACKED_FN, 6) FN8(PACKED_FN, 7)
FN8(SPREAD_FN, 0) FN8(SPREAD_FN, 1) FN8(SPREAD_FN, 2) FN8(SPREAD_FN, 3)
FN8(SPREAD_FN, 4) FN8(SPREAD_FN, 5) FN8(SPREAD_FN, 6) FN8(SPREAD_FN, 7)
// The same with 2 and 8 fetch packets: 16 bytes of constants, 12 a step, 8 for the return.
#define CODE_STEP3 CODE_STEP CODE_STEP CODE_STEP
#define CODE_STEP19 CODE_STEP8 CODE_STEP8 CODE_STEP3
#define PACKED2_FN(n) __attribute__((noinline, aligned(32))) uint32_t pack2_##n(uint32_t x) { CODE_STEP3 return x; }
#define SPREAD2_FN(n) __attribute__((noinline, aligned(1024))) uint32_t spread2_##n(uint32_t x) { CODE_STEP3 return x; }
#define PACKED8_FN(n) __attribute__((noinline, aligned(32))) uint32_t pack8_##n(uint32_t x) { CODE_STEP19 return x; }
#define SPREAD8_FN(n) __attribute__((noinline, aligned(1024))) uint32_t spread8_##n(uint32_t x) { CODE_STEP19 return x; }
#define FN64(F) FN8(F, 0) FN8(F, 1) FN8(F, 2) FN8(F, 3) FN8(F, 4) FN8(F, 5) FN8(F, 6) FN8(F, 7)
FN64(PACKED2_FN) FN64(PACKED8_FN) FN64(SPREAD2_FN) FN64(SPREAD8_FN)
#define BLOCK_PTR8(kind, a) kind##a##0, kind##a##1, kind##a##2, kind##a##3, kind##a##4, kind##a##5, kind##a##6, kind##a##7
using StepFn = uint32_t (*)(uint32_t);
StepFn const packed_fns[64] = {BLOCK_PTR8(packed, 0), BLOCK_PTR8(packed, 1), BLOCK_PTR8(packed, 2), BLOCK_PTR8(packed, 3),
                               BLOCK_PTR8(packed, 4), BLOCK_PTR8(packed, 5), BLOCK_PTR8(packed, 6), BLOCK_PTR8(packed, 7)};
StepFn const spread_fns[64] = {BLOCK_PTR8(spread, 0), BLOCK_PTR8(spread, 1), BLOCK_PTR8(spread, 2), BLOCK_PTR8(spread, 3),
                               BLOCK_PTR8(spread, 4), BLOCK_PTR8(spread, 5), BLOCK_PTR8(spread, 6), BLOCK_PTR8(spread, 7)};

#define PTR64(kind) BLOCK_PTR8(kind, 0), BLOCK_PTR8(kind, 1), BLOCK_PTR8(kind, 2), BLOCK_PTR8(kind, 3), \
                    BLOCK_PTR8(kind, 4), BLOCK_PTR8(kind, 5), BLOCK_PTR8(kind, 6), BLOCK_PTR8(kind, 7)
StepFn const pack2_fns[64] = {PTR64(pack2_)};
StepFn const spread2_fns[64] = {PTR64(spread2_)};
StepFn const pack8_fns[64] = {PTR64(pack8_)};
StepFn const spread8_fns[64] = {PTR64(spread8_)};

__attribute__((noinline)) uint32_t run_blocks(StepFn const *fns, uint32_t x) {   // 8 rounds of the 64: 4,096 steps
    for (int round = 0; round < 8; round++)
        for (int i = 0; i < 64; i++) x = fns[i](x);
    return x;
}

constexpr uint32_t kRegion = 256u * 1024u;
constexpr uint32_t kRegions = 40;              // 10 MiB: every run gets regions nothing has touched
constexpr int kRepeats = 7;

inline uint32_t tscl() {
    uint32_t t;
    asm volatile("mvc .s2 TSCL, %0" : "=b"(t));
    return t;
}

void append(char *&out, const char *text) { while (*text) *out++ = *text++; }
void append(char *&out, uint32_t value) {
    char digits[12];
    int n = 0;
    do { digits[n++] = char('0' + value % 10); value /= 10; } while (value);
    while (n) *out++ = digits[--n];
}

struct Result { const char *name; uint32_t value; };
Result results[40];
int result_count, replayed;
uint32_t replay_at;
volatile uint32_t sink;

void keep(const char *name, uint32_t value) { if (result_count < 40) results[result_count++] = {name, value}; }

// Links `count` lines `stride` bytes apart, starting at base, into a chain (each line's first word points to the
// next; the last back to the first).
void link(uint8_t *base, uint32_t count, uint32_t stride) {
    for (uint32_t i = 0; i < count; i++)
        *reinterpret_cast<uint8_t **>(base + i * stride) = base + ((i + 1) % count) * stride;
}

uint32_t chase(uint8_t *start, uint32_t steps) {      // cycles for `steps` dependent loads
    uint8_t *p = start;
    uint32_t t0 = tscl();
    for (uint32_t i = 0; i < steps; i++) p = *reinterpret_cast<uint8_t *volatile *>(p);
    uint32_t t = tscl() - t0;
    sink = uint32_t(reinterpret_cast<uintptr_t>(p));
    return t;
}

}  // namespace

class MemCost : public enaga::App {
public:
    bool init() override {
        asm volatile("mvc .s2 %0, TSCL" : : "b"(0u));
        big_ = new uint8_t[kRegion * kRegions + 128];
        uint8_t *base = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(big_) + 127) & ~uintptr_t(127));
        uint32_t next = 0;                                    // the next untouched region
        auto region = [&] { return base + kRegion * (next++ % kRegions); };

        // L1D hits: 64 lines in 4 KiB, warmed first.
        uint8_t *small = region();
        link(small, 64, 64);
        chase(small, 64);
        uint32_t best = ~0u;
        for (int r = 0; r < kRepeats; r++) { uint32_t t = chase(small, 1024); if (t < best) best = t; }
        keep("chase_l1d", best * 10 / 1024);

        // L1D misses served by L2: three lines 16 KiB apart per L1D set, walked set by set.
        {
            uint8_t *chain = region();
            for (uint32_t set = 0; set < 256; set++)
                for (uint32_t way = 0; way < 3; way++) {
                    uint32_t next = way < 2 ? set * 64 + (way + 1) * 16384 : ((set + 1) % 256) * 64;
                    *reinterpret_cast<uint8_t **>(chain + set * 64 + way * 16384) = chain + next;
                }
            best = ~0u;
            for (int r = 0; r < kRepeats; r++) {
                chase(chain, 768);                            // into L2 (and through L1D, which keeps none of it)
                uint32_t t = chase(chain, 768);
                if (t < best) best = t;
            }
            keep("chase_l2", best * 10 / 768);
        }

        // Overlapped loads from L2: 512 lines written (L2 allocates, L1D doesn't), L1D cleared, then loaded.
        best = ~0u;
        for (int r = 0; r < kRepeats; r++) {
            uint8_t *mid = region();
            link(mid, 512, 64);
            clear_l1d(region());
            uint32_t t = loads(mid, 512, 64);
            if (t < best) best = t;
        }
        keep("load_l2_overlap", best * 10 / 512);

        // Stores: to lines L1D holds, then to lines only L2 holds, in bursts of 16, 256 and 1,024.
        {
            uint8_t *block = region();
            for (int pass = 0; pass < 2; pass++) clear_l1d_from(block, 131072);   // L2 holds it; L1D its last 32 KiB
            uint8_t *held = block + 131072 - 32768;
            best = ~0u;
            for (int r = 0; r < kRepeats; r++) { uint32_t t = stores(held, 256); if (t < best) best = t; }
            keep("store_l1d_256", best * 10 / 256);
            static const uint32_t bursts[] = {16, 256, 1024};
            static const char *const burst_names[] = {"store_l2_16", "store_l2_256", "store_l2_1024"};
            for (int b = 0; b < 3; b++) {
                best = ~0u;
                for (int r = 0; r < kRepeats; r++) { uint32_t t = stores(block, bursts[b]); if (t < best) best = t; }
                keep(burst_names[b], best * 10 / bursts[b]);
            }
        }

        // L2 misses: a fresh 256 KiB region each run (L2 is 256 KiB, so nothing of it is cached).
        best = ~0u;
        for (int r = 0; r < kRepeats; r++) {
            uint8_t *cold = region();
            link(cold, 2048, 128);
            flush_by_walking(region());                       // linking left it in the cache: push it out
            uint32_t t = chase(cold, 2048);
            if (t < best) best = t;
        }
        keep("chase_ddr", best * 10 / 2048);

        // Overlapped L2 misses: independent loads from a region nothing has touched.
        best = ~0u;
        for (int r = 0; r < kRepeats; r++) {
            uint8_t *cold = region();
            uint32_t t = loads(cold, 2048, 128);
            if (t < best) best = t;
        }
        keep("load_ddr_overlap", best * 10 / 2048);

        // The same with every line L2 evicts dirty.
        best = ~0u;
        for (int r = 0; r < kRepeats; r++) {
            uint8_t *cold = region();
            link(cold, 2048, 128);
            flush_by_walking(region());
            uint8_t *dirty = region();
            for (uint32_t i = 0; i < kRegion; i += 128) dirty[i] = uint8_t(i);
            uint32_t t = chase(cold, 2048);
            if (t < best) best = t;
        }
        keep("chase_ddr_dirty", best * 10 / 2048);

        // Store misses.
        best = ~0u;
        for (int r = 0; r < kRepeats; r++) {
            volatile uint8_t *cold = region();
            uint32_t t0 = tscl();
            for (uint32_t i = 0; i < kRegion; i += 128) cold[i] = uint8_t(i);
            uint32_t t = tscl() - t0;
            if (t < best) best = t;
        }
        keep("store_ddr", best * 10 / 2048);

        // memcpy, DDR to DDR, from sources pushed out of the cache.
        static const uint32_t sizes[] = {1024, 16384, 131072, 1048576};
        static const char *const names[] = {"copy_1k", "copy_16k", "copy_128k", "copy_1m"};
        for (int s = 0; s < 4; s++) {
            best = ~0u;
            for (int r = 0; r < 3; r++) {
                uint8_t *from = region(), *to = region();
                if (sizes[s] > kRegion) { from = base; to = base + 4 * kRegion; }
                flush_by_walking(region());
                uint32_t t0 = tscl();
                memcpy(to, from, sizes[s]);
                uint32_t t = tscl() - t0;
                if (t < best) best = t;
            }
            keep(names[s], best / (sizes[s] / 1024u));
        }
        // The program cache: the same work from a short loop and from code larger than L1P (32 KiB).
        {
            uint32_t x = 1, best_compact = ~0u, best_large = ~0u;
            for (int r = 0; r < kRepeats; r++) {
                uint32_t t0 = tscl();
                x = code_compact(x);
                uint32_t t1 = tscl();
                x = code_large(x);
                uint32_t t2 = tscl();
                if (t1 - t0 < best_compact) best_compact = t1 - t0;
                if (t2 - t1 < best_large) best_large = t2 - t1;
            }
            keep("code_compact", best_compact * 10 / 4096);
            keep("code_large", best_large * 10 / 4096);
            uint32_t best_warm = ~0u, best_short = ~0u, best_packed = ~0u, best_spread = ~0u;
            for (int r = 0; r < kRepeats; r++) {
                x = code_large(x);                               // L1P full of other code
                x = code_compact(x);
                uint32_t t0 = tscl();
                x = code_compact(x);                             // warm
                uint32_t t1 = tscl();
                if (t1 - t0 < best_warm) best_warm = t1 - t0;
                x = code_large(x);
                t0 = tscl();
                x = code_compact_short(x);                       // cold, 1,024 steps
                t1 = tscl();
                if (t1 - t0 < best_short) best_short = t1 - t0;
                x = code_large(x);
                t0 = tscl();
                x = run_blocks(packed_fns, x);
                t1 = tscl();
                if (t1 - t0 < best_packed) best_packed = t1 - t0;
                x = code_large(x);
                t0 = tscl();
                x = run_blocks(spread_fns, x);
                t1 = tscl();
                if (t1 - t0 < best_spread) best_spread = t1 - t0;
            }
            keep("code_compact_warm", best_warm * 10 / 4096);
            keep("code_compact_1k", best_short * 10 / 1024);
            keep("branch_packed", best_packed * 10 / 4096);
            keep("branch_spread", best_spread * 10 / 4096);

            // Functions of 2 and 8 fetch packets, cycles a call.
            StepFn const *const tables[] = {pack2_fns, spread2_fns, pack8_fns, spread8_fns};
            static const char *const table_names[] = {"call_packed2", "call_spread2", "call_packed8", "call_spread8"};
            for (int k = 0; k < 4; k++) {
                uint32_t b = ~0u;
                for (int r = 0; r < kRepeats; r++) {
                    x = code_large(x);
                    uint32_t t0 = tscl();
                    x = run_blocks(tables[k], x);
                    uint32_t t = tscl() - t0;
                    if (t < b) b = t;
                }
                keep(table_names[k], b * 10 / 512);
            }
            {
                uint32_t b = ~0u;
                for (int r = 0; r < kRepeats; r++) {
                    x = run_blocks(pack8_fns, x);
                    uint32_t t0 = tscl();
                    x = run_blocks(pack8_fns, x);                // warm
                    uint32_t t = tscl() - t0;
                    if (t < b) b = t;
                }
                keep("call_packed8_warm", b * 10 / 512);
            }

            // Code from DDR: 16 copies of spread00 (120 bytes) 4 KiB apart and 64 KiB apart, in this app's own
            // memory, written back from L1D and L1P emptied before they run.
            uint8_t *near_copies = base + 4 * kRegion, *far_copies = base;
            const uint8_t *code = reinterpret_cast<const uint8_t *>(&spread00);
            StepFn near_fns[64], far_fns[64];
            for (int i = 0; i < 16; i++) {
                memcpy(near_copies + i * 4096, code, 128);
                memcpy(far_copies + i * 65536, code, 128);
            }
            for (int i = 0; i < 64; i++) {
                near_fns[i] = reinterpret_cast<StepFn>(near_copies + (i % 16) * 4096);
                far_fns[i] = reinterpret_cast<StepFn>(far_copies + (i % 16) * 65536);
            }
            reg(kL1dwbinv) = 1;
            while (reg(kL1dwbinv) & 1) {}
            reg(kL1pinv) = 1;
            while (reg(kL1pinv) & 1) {}
            StepFn const *const copies[] = {near_fns, far_fns};
            static const char *const copy_names[] = {"call_l2_hit", "call_l2_miss"};
            for (int k = 0; k < 2; k++) {
                uint32_t b = ~0u;
                for (int r = 0; r < kRepeats; r++) {
                    x = code_large(x);
                    uint32_t t0 = tscl();
                    x = run_blocks(copies[k], x);
                    uint32_t t = tscl() - t0;
                    if (t < b) b = t;
                }
                keep(copy_names[k], b * 10 / 512);
            }
            sink = x;
        }
        enaga::log("B6 measured");
        return true;
    }

    void stop() override {
        if (sleep_phase_ == 2) reg(kPdccmd) = pdccmd_;     // stopped during the control: PDCCMD as Enaga set it
    }

    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
        blocks_ = blocks_ + 1;
    }

    void update(uint32_t now) override {
        if (sleep_phase_ < 3) { sleep_step(now); return; }
        if (replayed > result_count || int32_t(now - replay_at) < 20) return;
        replay_at = now;
        char text[40], *out = text;
        append(out, "B6 ");
        if (replayed == result_count) {
            append(out, "done");
        } else {
            append(out, results[replayed].name);
            append(out, " ");
            append(out, results[replayed].value);
        }
        *out = 0;
        enaga::log(text);
        replayed++;
    }

private:
    static volatile uint32_t &reg(uint32_t address) { return *reinterpret_cast<volatile uint32_t *>(address); }
    static constexpr uint32_t kPdccmd = 0x01810000u, kTim12 = 0x01C20010u, kPrd12 = 0x01C20018u;
    static constexpr uint32_t kL1dwbinv = 0x01845044u, kL1pinv = 0x01845028u;

    // Phase 0: start the 5 s with MEGPD as Enaga set it; 1: its results, then MEGPD clear and the next 5 s;
    // 2: its results, PDCCMD put back.
    void sleep_step(uint32_t now) {
        if (sleep_phase_ != 0 && int32_t(now - phase_ms_) < 5000) return;
        const uint32_t tscl_now = tscl(), blocks_now = blocks_;
        if (sleep_phase_ == 0) {
            pdccmd_ = reg(kPdccmd);
            keep("pdccmd_megpd", (pdccmd_ >> 16) & 1u);
            keep("prd12", reg(kPrd12));
        } else {
            const bool first = sleep_phase_ == 1;
            keep(first ? "sleep_ms" : "awake_ms", now - phase_ms_);
            keep(first ? "sleep_blocks" : "awake_blocks", blocks_now - phase_blocks_);
            keep(first ? "sleep_tscl_k" : "awake_tscl_k", (tscl_now - phase_tscl_) / 1000u);
            keep(first ? "sleep_tim12" : "awake_tim12", reg(kTim12));
            if (first) reg(kPdccmd) = pdccmd_ & ~(1u << 16);      // the control: IDLE without powering down
            else reg(kPdccmd) = pdccmd_;
        }
        sleep_phase_++;
        phase_ms_ = now;
        phase_tscl_ = tscl();
        phase_blocks_ = blocks_;
    }

    volatile uint32_t blocks_ = 0;
    uint32_t sleep_phase_ = 0, phase_ms_ = 0, phase_tscl_ = 0, phase_blocks_ = 0, pdccmd_ = 0;

    static void clear_l1d(uint8_t *other) {                 // reads 64 KiB elsewhere: twice L1D's size
        uint32_t sum = 0;
        for (uint32_t i = 0; i < 65536; i += 64) sum += other[i];
        sink = sum;
    }

    static void clear_l1d_from(uint8_t *block, uint32_t bytes) {   // reads a line of each 64 bytes
        uint32_t sum = 0;
        for (uint32_t i = 0; i < bytes; i += 64) sum += block[i];
        sink = sum;
    }

    // Cycles for a store to each of `count` lines, 64 bytes apart (a store does not bring a line into L1D, so a
    // repeated run finds the lines where the first did).
    static uint32_t stores(uint8_t *base, uint32_t count) {
        volatile uint32_t *p = reinterpret_cast<volatile uint32_t *>(base);
        uint32_t t0 = tscl();
        for (uint32_t i = 0; i < count; i++) p[i * 16] = i;
        return tscl() - t0;
    }

    // Cycles for `count` loads, `stride` bytes apart, eight at a time with no dependence between them.
    static uint32_t loads(uint8_t *base, uint32_t count, uint32_t stride) {
        const volatile uint8_t *p = base;
        uint32_t sum = 0, t0 = tscl();
        for (uint32_t i = 0; i < count; i += 8) {
            uint32_t a = p[0], b = p[stride], c = p[2 * stride], d = p[3 * stride];
            uint32_t e = p[4 * stride], f = p[5 * stride], g = p[6 * stride], h = p[7 * stride];
            sum += a + b + c + d + e + f + g + h;
            p += 8 * stride;
        }
        uint32_t t = tscl() - t0;
        sink = sum;
        return t;
    }

    static void flush_by_walking(uint8_t *other) {          // reads 256 KiB elsewhere: L2's whole size
        uint32_t sum = 0;
        for (uint32_t i = 0; i < kRegion; i += 128) sum += other[i];
        sink = sum;
    }

    uint8_t *big_ = nullptr;
};

ENAGA_APP(MemCost)
