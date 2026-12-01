// E1 failure-path app: plays a constant level so its audio is recognisable, then fails on request.
// STEP 1: fatal() from update (main context). STEP 2: fatal() from the audio callback (interrupt context).
// STEP 3 / 4: a CPU exception (SWE, software exception) from update / from the audio callback.
// STEP 5 / 6: never return from update / from the audio callback (the watchdog's cases).
// STEP 7: a file load whose done callback is a bad pointer: Enaga's file service jumps there for the app.
// STEP 8 / 9: a jump through a bad pointer from update / from the audio callback (a function pointer of its own).
// STEP 10: never return from update, saving a file over and over (card work feeds the watchdog, for a while).
// STEP 11: interrupts off, then never return from update: the tick stops, and only the backstop (an exception) sees it.
// The bad pointer is kNowhere, unused RAM outside the app window, where test_e1 puts an SWE packet (garbage that
// faults; the emulator stops at a fetch from unmapped memory rather than model what the chip does).
#include <enaga/app.hpp>

class Crash : public enaga::App {
public:
    bool init() override { enaga::log("crash ready"); return true; }
    void on_key(int key, bool down) override {
        if (down && key == ENAGA_KEY_STEP1) main_crash_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 1) audio_crash_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 2) main_exception_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 3) audio_exception_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 4) main_hang_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 5) audio_hang_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 6)
            enaga::host().file_load("/ENAGA/SETTINGS.TXT", buffer_, sizeof buffer_, reinterpret_cast<enaga_file_done_t>(kNowhere), nullptr);
        if (down && key == ENAGA_KEY_STEP1 + 7) main_jump_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 8) audio_jump_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 9) card_loop_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 10) off_hang_ = true;
    }
    void update(uint32_t) override {
        if (main_crash_) enaga::fatal("main crash");
        if (main_exception_) asm volatile("swe");
        while (main_hang_) {}
        if (off_hang_) {                                       // CSR.GIE (bit 0) cleared: no interrupt reaches the CPU
            enaga::log("interrupts off");
            asm volatile("mvc .s2 csr, b0\n\tand .s2 -2, b0, b0\n\tmvc .s2 b0, csr" ::: "B0");
            while (off_hang_) {}
        }
        if (main_jump_) reinterpret_cast<void (*)()>(kNowhere)();
        while (card_loop_) enaga::host().file_save("/SAMPLES/LOOP.BIN", buffer_, sizeof buffer_);
    }
    void audio(const float *, float *out, uint32_t frames) override {
        if (audio_crash_) enaga::fatal("audio crash");
        if (audio_exception_) asm volatile("swe");
        while (audio_hang_) {}
        if (audio_jump_) reinterpret_cast<void (*)()>(kNowhere)();
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.5f;
    }

private:
    static constexpr uintptr_t kNowhere = 0xC0300000;   // test_e1's NOWHERE
    char buffer_[64];
    volatile bool main_crash_ = false, audio_crash_ = false, main_exception_ = false, audio_exception_ = false;
    volatile bool main_hang_ = false, audio_hang_ = false, main_jump_ = false, audio_jump_ = false, card_loop_ = false;
    volatile bool off_hang_ = false;
};

ENAGA_APP(Crash)
