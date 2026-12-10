// Flashes and clicks for measuring enaga video's sync (tests/av_sync.py): every 1.02 s a click of 5 ms and, from the
// next frame drawn, a white screen for 0.2 s. 1.02 s, not a second, so the click lands anywhere between two frames and
// between two blocks of the computer's. Knob A sets how long audio() spins, 0 to 80 % of the block, shown on the
// screen: whether a busy app's recording is whole.
#include <enaga/app.hpp>

inline uint32_t tscl() {
    uint32_t t;
    asm volatile("mvc .s2 TSCL, %0" : "=b"(t));
    return t;
}

class AvSync : public enaga::App {
public:
    void on_encoder(int encoder, int delta) override {
        if (encoder != 0) return;
        const int burn = int(burn_) + 10 * delta;
        burn_ = uint32_t(burn < 0 ? 0 : burn > 80 ? 80 : burn);
    }

    void audio(const float *, float *out, uint32_t frames) override {
        const uint32_t entry = tscl(), burn = burn_;
        for (uint32_t i = 0; i < frames; i++) {
            const float v = at_ < 240 ? ((at_ / 24) & 1 ? -0.5f : 0.5f) : 0.0f;      // 1 kHz
            out[2 * i] = out[2 * i + 1] = v;
            flash_ = at_ < 9600;
            if (++at_ == 48960) at_ = 0;
        }
        while (tscl() - entry < burn * 4960u) {}             // 4,960 cycles: a hundredth of the 64-frame block
    }

    void draw(enaga::Canvas &canvas) override {
        canvas.clear(flash_ ? 15 : 0);
        const char text[] = {'L', 'O', 'A', 'D', ' ', char('0' + burn_ / 10), '0', 0};
        canvas.text(4, 4, text, flash_ ? 0 : 15);
    }

private:
    volatile uint32_t burn_ = 0;
    volatile bool flash_ = false;
    uint32_t at_ = 24000;
};

ENAGA_APP(AvSync)
