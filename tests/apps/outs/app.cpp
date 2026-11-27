// USB outputs test app (tests/test_usb_audio.py): Main (`out`) carries 0.6 left and a frame counter right; Out k
// (1-8) carries k x 0.05 left and -k x 0.05 right, except Out 1's right, the counter, Out 5, never sent (silent), Out
// 6, +-1.5 (clipped), and Out 8, sent as two halves that add up. Logs "O<n>" whenever enaga::usb::outputs() changes.
#include <enaga/app.hpp>

class Outs : public enaga::App {
public:
    void update(uint32_t) override {
        int n = enaga::usb::outputs();
        if (n != shown_) {
            shown_ = n;
            char text[4] = {'O', char('0' + n), 0, 0};
            enaga::log(text);
        }
    }
    void draw(enaga::Canvas &canvas) override {     // something on the screen, so the unit does not look hung
        char line[] = "OUTS  USB OUTPUTS 0";
        line[sizeof line - 2] = char('0' + (shown_ < 0 ? 0 : shown_));
        canvas.clear();
        canvas.text(4, 4, line);
    }
    void audio(const float *, float *out, uint32_t frames) override {
        float counter[2 * ENAGA_BLOCK_FRAMES], pair[2 * ENAGA_BLOCK_FRAMES];
        for (uint32_t i = 0; i < frames; i++) {
            float c = float(count_ % 30000u + 1u) * (1.0f / 32768.0f);
            count_++;
            out[2 * i] = 0.6f;
            out[2 * i + 1] = c;
            counter[2 * i + 1] = c;
        }
        for (int k = 1; k <= 8; k++) {
            if (k == 5) continue;
            float level = k == 8 ? 0.2f : k == 6 ? 1.5f : 0.05f * float(k);   // Out 6: beyond full scale
            for (uint32_t i = 0; i < frames; i++) { pair[2 * i] = level; pair[2 * i + 1] = -level; }
            if (k == 1)
                for (uint32_t i = 0; i < frames; i++) pair[2 * i + 1] = counter[2 * i + 1];
            enaga::usb::send(k, pair, frames);
            if (k == 8) enaga::usb::send(k, pair, frames);   // the second half: 0.4 in all
        }
    }

private:
    int shown_ = -1;
    uint32_t count_ = 0;
};

ENAGA_APP(Outs)
