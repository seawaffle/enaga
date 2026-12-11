// Input test app: plays its input straight to the output, and chooses the input with the STEP keys:
// STEP 1-5 the five sources at NORMAL (built-in mic, Hi-Z, dynamic mic, stereo line, mono line), STEP 6 stereo line
// LOW (the PAD), STEP 7 Hi-Z HIGH, STEP 8 dynamic mic HIGH, STEP 9 an invalid source, STEP 10 USB
// audio from the computer. STEP 11 makes the callback heavy (about three quarters of the block) or light again. Logs "I<result>".
// STEP 12 stops the app. Knob A is the extra gain, 5.5 dB a detent from 0, whatever comes of it: logs "G<result>".
#include <enaga/app.hpp>

class Input : public enaga::App {
public:
    void on_key(int key, bool down) override {
        static const int choices[][2] = {
            {ENAGA_INPUT_MIC, ENAGA_INPUT_NORMAL}, {ENAGA_INPUT_HIZ, ENAGA_INPUT_NORMAL},
            {ENAGA_INPUT_DYNAMIC_MIC, ENAGA_INPUT_NORMAL}, {ENAGA_INPUT_LINE_STEREO, ENAGA_INPUT_NORMAL},
            {ENAGA_INPUT_LINE_MONO, ENAGA_INPUT_NORMAL}, {ENAGA_INPUT_LINE_STEREO, ENAGA_INPUT_LOW},
            {ENAGA_INPUT_HIZ, ENAGA_INPUT_HIGH}, {ENAGA_INPUT_DYNAMIC_MIC, ENAGA_INPUT_HIGH}, {7, ENAGA_INPUT_NORMAL},
            {ENAGA_INPUT_USB, ENAGA_INPUT_NORMAL}};
        int n = key - ENAGA_KEY_STEP1;
        if (down && n == 11) enaga::fatal("stopped");
        if (down && n == 10) { heavy_ = !heavy_; return; }
        if (!down || n < 0 || n >= 10) return;
        report('I', enaga::system::input(choices[n][0], choices[n][1]));
    }
    void on_encoder(int encoder, int delta) override {
        if (encoder) return;
        steps_ += delta;
        report('G', enaga::system::input_gain(5.5f * float(steps_)));
    }
    void audio(const float *in, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = in[i];
        if (heavy_)
            for (uint32_t i = 0; i < kHeavy; i++) spin_ += i;
    }

private:
    static void report(char what, int result) {
        char text[4] = {what, result < 0 ? '-' : '0', result < 0 ? char('0' - result) : char(0), 0};
        enaga::log(text);
    }
    int steps_ = 0;
    static constexpr uint32_t kHeavy = 60000;   // tuned on the emulator: see tests/test_usb_audio.py
    volatile bool heavy_ = false;
    volatile uint32_t spin_ = 0;
};

ENAGA_APP(Input)
