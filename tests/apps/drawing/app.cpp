// Drawing and frame rate test app (tests/test_drawing.py): draw() uses each of Canvas's calls on a still picture.
// STEP 1-4 ask for 20, 30, 60 and 61 draws a second (logs "F<result>"). STEP 5 starts a stream from /SAMPLES/LONG.RAW
// read faster than a card can fill it, so it stays low until its end. STEP 6 starts a background job that counts for
// ever, so g_spare a second shows the time drawing leaves; STEP 7 changes what draw() does: nothing, or the picture.
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <cstdint>

volatile uint32_t g_draws, g_spare, g_stream_state;

namespace {
constexpr uint8_t _ = enaga::Canvas::clear_pixel;
constexpr uint8_t kFace[] = {_, 9, 9, _,
                             9, 15, 0, 9,
                             _, 9, 9, _};
constexpr uint32_t kRing = 1u << 18, kRead = 32768;      // 32 KiB a block: 24 MB/s
}  // namespace

class Drawing : public enaga::App {
public:
    bool init() override {
        ring_ = new uint8_t[kRing];
        sink_ = new uint8_t[kRead];
        return true;
    }
    void on_key(int key, bool down) override {
        static const int rates[] = {20, 30, 60, 61};
        const int step = key - ENAGA_KEY_STEP1 + 1;
        if (!down) return;
        if (step >= 1 && step <= 4) enaga::log(enaga::system::frame_rate(rates[step - 1]) ? "F-1" : "F0");
        if (step == 5) {
            stream_.open("/SAMPLES/LONG.RAW", 0, ring_, kRing);
            playing_ = true;
        }
        if (step == 6) enaga::worker::start(nullptr, [](void *) {
            while (enaga::worker::yield()) for (int i = 0; i < 50; i++) g_spare = g_spare + 1;
        });
        if (step == 7) blank_ = !blank_;
    }
    void update(uint32_t) override { g_stream_state = uint32_t(stream_.status().state); }
    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
        if (playing_) stream_.read(sink_, kRead);
    }
    void draw(enaga::Canvas &canvas) override {
        g_draws = g_draws + 1;
        if (blank_) return;
        canvas.clear();
        canvas.text(0, 0, "A", 15);
        canvas.text(10, 0, "A", 12, 3);
        canvas.text(60, 0, "B", 12, 9);                  // too large: nothing
        canvas.line(0, 127, 127, 60, 7);
        canvas.frame(40, 2, 16, 12, 5);
        canvas.circle(30, 60, 20, 10);
        canvas.disc(100, 30, 12, 6);
        canvas.image(64, 40, 4, 3, kFace);
    }

private:
    uint8_t *ring_ = nullptr, *sink_ = nullptr;
    enaga::files::Stream stream_;
    volatile bool playing_ = false;
    bool blank_ = false;
};

ENAGA_APP(Drawing)
