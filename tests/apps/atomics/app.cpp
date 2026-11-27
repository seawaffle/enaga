// Atomics test app (tests/test_atomics.py): read-modify-write on 8- and 16-bit types, which the runtime provides
// (runtime/runtime.cpp: a 32-bit compare-exchange of the word holding the value).
//   - In init(), one context: every operation's result, wrapping, compare-exchange's both outcomes, the __sync
//     forms, and the other bytes of the word left alone at every offset.
//   - Then audio() and update() race on the same counters, a byte and a halfword through fetch_add and a byte
//     through a compare-exchange loop, all four in one word with a byte the audio side writes plainly; and a plain
//     32-bit counter both sides increment without atomics, which must lose updates (the race is real) while the
//     atomic counters lose none.
// Then RESULTS.TXT in its folder, "<check> <value>" a line, and the log line "ATOMICS DONE".
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <atomic>
#include <cstdint>

namespace {
constexpr uint32_t kMainRounds = 1200000, kPerBlock = 40, kPerPass = 2000;

struct alignas(4) Shared {
    std::atomic<uint8_t> c8{0};        // offset 0
    volatile uint8_t marker = 0;       // offset 1: written plainly by audio, must survive the others' updates
    std::atomic<uint16_t> c16{0};      // offsets 2-3
};
struct alignas(4) Second {
    volatile uint8_t low[3] = {};
    std::atomic<uint8_t> cx{0};        // offset 3, incremented by a compare-exchange loop
};

// About 50 cycles with no branch pending, where the audio interrupt can be taken.
__attribute__((noinline)) void straight_line(volatile uint32_t &s) {
    s = s + 1; s = s + 1; s = s + 1; s = s + 1; s = s + 1; s = s + 1; s = s + 1; s = s + 1;
}

template <typename T> void cas_increment(std::atomic<T> &a) {
    T seen = a.load();
    while (!a.compare_exchange_weak(seen, T(seen + 1))) {}
}
}  // namespace

class Atomics : public enaga::App {
public:
    bool init() override {
        checks();
        running_ = true;
        return true;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
        if (!running_) return;
        for (uint32_t i = 0; i < kPerBlock; i++) {
            shared_.c8.fetch_add(1);
            shared_.c16.fetch_add(1);
            cas_increment(second_.cx);
            plain_ = plain_ + 1;
        }
        shared_.marker = uint8_t(audio_rounds_ / kPerBlock);
        audio_rounds_ = audio_rounds_ + kPerBlock;
    }

    void update(uint32_t) override {
        if (done_) return;
        if (main_rounds_ < kMainRounds) {
            for (uint32_t i = 0; i < kPerPass; i++) {
                shared_.c8.fetch_add(1);
                shared_.c16.fetch_add(1);
                cas_increment(second_.cx);
            }
            // The control apart. The C674x takes no interrupt while a branch is pending, and GCC fits a tight
            // loop's load, add and store into its own branch's delay slots, so a plain increment loop is atomic by
            // accident. Straight-line loads between the read and the write leave room for the interrupt.
            for (uint32_t i = 0; i < kPerPass; i++) {
                uint32_t v = plain_;
                straight_line(sink_);
                plain_ = v + 1;
            }
            main_rounds_ += kPerPass;
            return;
        }
        running_ = false;                        // audio() stops at its next block
        if (!stopped_since_) { stopped_since_ = enaga::ms(); return; }
        if (enaga::ms() - stopped_since_ < 10) return;
        const uint32_t total = main_rounds_ + audio_rounds_;
        result("audio_rounds", audio_rounds_);
        result("c8_ok", shared_.c8.load() == uint8_t(total));
        result("c16_ok", shared_.c16.load() == uint16_t(total));
        result("cx_ok", second_.cx.load() == uint8_t(total));
        result("marker_ok", shared_.marker == uint8_t(audio_rounds_ / kPerBlock - 1));
        result("plain_lost", total - plain_);
        enaga::files::save("/ENAGA/DATA/ATOMICS/RESULTS.TXT", text_, length_);
        enaga::log("ATOMICS DONE");
        done_ = true;
    }

private:
    void expect(bool ok) {
        checks_++;
        if (!ok && failures_ < 8) failed_[failures_] = checks_;
        if (!ok) failures_++;
    }

    template <typename T> void checks_for(T top) {
        std::atomic<T> a{T(top - 5)};
        expect(a.fetch_add(9) == T(top - 5) && a.load() == T(4));           // wraps
        expect(a.fetch_sub(5) == T(4) && a.load() == T(top - 1));
        expect((a += 3) == T(2) && (a -= 1) == T(1));                       // add_fetch, sub_fetch
        a = T(0x5A);
        expect(a.fetch_and(T(0x0F)) == T(0x5A) && a.load() == T(0x0A));
        expect(a.fetch_or(T(0x30)) == T(0x0A) && a.load() == T(0x3A));
        expect(a.fetch_xor(T(0xFF)) == T(0x3A) && a.load() == T(0xC5));
        expect((a &= T(0x0F)) == T(0x05) && (a |= T(0x40)) == T(0x45) && (a ^= T(0x01)) == T(0x44));
        expect(a.exchange(T(7)) == T(0x44) && a.load() == T(7));
        T expected = 9;
        expect(!a.compare_exchange_strong(expected, T(1)) && expected == T(7) && a.load() == T(7));
        expect(a.compare_exchange_strong(expected, T(1)) && a.load() == T(1));
        T raw = T(0x0F);
        expect(__atomic_fetch_nand(&raw, T(0x05), __ATOMIC_SEQ_CST) == T(0x0F) && raw == T(~T(0x05)));
        const T nanded = T(~T(raw & T(0xFF)));
        expect(__atomic_nand_fetch(&raw, T(0xFF), __ATOMIC_SEQ_CST) == nanded && raw == nanded);
        raw = 3;
        expect(__sync_fetch_and_add(&raw, T(2)) == T(3) && __sync_add_and_fetch(&raw, T(1)) == T(6));
        expect(__sync_val_compare_and_swap(&raw, T(6), T(8)) == T(6) && raw == T(8));
        expect(!__sync_bool_compare_and_swap(&raw, T(6), T(9)) && raw == T(8));
        expect(__sync_lock_test_and_set(&raw, T(11)) == T(8) && raw == T(11));
        expect(__sync_fetch_and_nand(&raw, T(1)) == T(11) && raw == T(~T(1)));
    }

    void checks() {
        checks_for<uint8_t>(0);
        checks_for<uint16_t>(0);
        // The rest of the word untouched, a byte at each offset and a halfword at each even one.
        for (uint32_t at = 0; at < 4; at++) {
            alignas(4) volatile uint8_t word[4] = {0x11, 0x22, 0x33, 0x44};
            __atomic_fetch_add(&word[at], uint8_t(1), __ATOMIC_SEQ_CST);
            uint8_t e = uint8_t(0x11 * (at + 1) + 1);
            __atomic_compare_exchange_n(&word[at], &e, uint8_t(0x99), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
            for (uint32_t k = 0; k < 4; k++) expect(word[k] == (k == at ? 0x99 : 0x11 * (k + 1)));
        }
        for (uint32_t at = 0; at < 4; at += 2) {
            alignas(4) volatile uint16_t half[2] = {0x1111, 0x2222};
            __atomic_fetch_sub(&half[at / 2], uint16_t(0x0111), __ATOMIC_SEQ_CST);
            for (uint32_t k = 0; k < 2; k++) expect(half[k] == (k == at / 2 ? uint16_t(0x1111 * (k + 1) - 0x0111) : 0x1111 * (k + 1)));
        }
        result("init_failures", failures_);
        for (uint32_t i = 0; i < failures_ && i < 8; i++) result("failed_check", failed_[i]);
    }

    void result(const char *name, uint32_t value) {
        for (const char *p = name; *p && length_ < sizeof text_ - 16; p++) text_[length_++] = *p;
        text_[length_++] = ' ';
        char digits[12];
        int n = 0;
        do { digits[n++] = char('0' + value % 10); value /= 10; } while (value);
        while (n) text_[length_++] = digits[--n];
        text_[length_++] = '\n';
    }

    Shared shared_;
    Second second_;
    volatile uint32_t plain_ = 0;              // both sides, without atomics: the control
    volatile uint32_t sink_ = 0;
    volatile uint32_t audio_rounds_ = 0;       // audio only
    volatile bool running_ = false;
    uint32_t main_rounds_ = 0, stopped_since_ = 0, failures_ = 0, checks_ = 0, failed_[8] = {};
    bool done_ = false;
    char text_[512] = {};
    uint32_t length_ = 0;
};

ENAGA_APP(Atomics)
