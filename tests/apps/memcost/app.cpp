// Capacity benchmark, B6 (docs/benchmark-plan.md): what a cache miss costs on the unit, for the emulator's cache
// model (smpltrek-re's S7: it counts misses by function and could charge these as cycles) and for developers.
//
// Each figure is cycles per access, in tenths (123 = 12.3 cycles), the least of kRepeats runs; the audio interrupt
// runs meanwhile, so a run it lands in is slower and the least is the clean one.
//   chase_l1d        a pointer chase over 64 lines in 4 KiB: L1D hits, the loop's own cost
//   chase_l2         a chase over 512 lines (64 B apart, 32 KiB) just linked by stores (L1D doesn't allocate on a
//                    write, L2 does), with 64 KiB elsewhere read after to clear L1D: L1D misses served by L2 (session
//                    20's version read the chain's own lines into L1D first, and timed hits)
//   load_l2_overlap  the same lines loaded with no dependence between loads (eight in flight): a miss's cost when
//                    misses overlap
//   load_ddr_overlap 2,048 lines of an untouched region loaded with no dependence: overlapped L2 misses
//   store_l2         a store to each word of 32 KiB that L2 holds and L1D doesn't: the sustained cost of a store
//                    that misses L1D and hits L2 (smpltrek-re's reply of 2026-12-07 asks for these three)
//   chase_ddr        a chase over 2,048 lines (128 B apart) in a 256 KiB region not touched before: L2 misses
//                    served by DDR (a new region each run)
//   chase_ddr_dirty  the same right after another 256 KiB region was written line by line: each L2 miss also writes
//                    back a dirty line
//   store_ddr        a store to each of 2,048 lines (128 B apart) of an untouched region: L2 store misses
//   copy_1k ... copy_1m  memcpy from DDR to DDR, cycles per KiB (not tenths), sources not in the cache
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
Result results[32];
int result_count, replayed;
uint32_t replay_at;
volatile uint32_t sink;

void keep(const char *name, uint32_t value) { if (result_count < 32) results[result_count++] = {name, value}; }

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

        // L1D misses served by L2: a fresh 32 KiB chain each run, stored (into L2, not L1D), then 64 KiB of
        // another region read so L1D holds none of it.
        best = ~0u;
        uint32_t best_overlap = ~0u, best_store = ~0u;
        for (int r = 0; r < kRepeats; r++) {
            uint8_t *mid = region();
            link(mid, 512, 64);
            clear_l1d(region());
            uint32_t t = chase(mid, 512);
            if (t < best) best = t;
            clear_l1d(region());                              // the chain is in L2 still, out of L1D again
            t = loads(mid, 512, 64);
            if (t < best_overlap) best_overlap = t;
            clear_l1d(region());
            volatile uint32_t *words = reinterpret_cast<volatile uint32_t *>(mid);
            uint32_t t0 = tscl();
            for (uint32_t i = 0; i < 8192; i++) words[i] = i;
            t = tscl() - t0;
            if (t < best_store) best_store = t;
        }
        keep("chase_l2", best * 10 / 512);
        keep("load_l2_overlap", best_overlap * 10 / 512);
        keep("store_l2", best_store * 10 / 8192);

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
