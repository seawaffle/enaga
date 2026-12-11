// BASICS: the newer app calls on a unit (tests/unit/benchmark/b9_basics.py, docs/hardware.md step 47). By itself, from
// its start, with nothing connected to the inputs:
//   "RN <result>"                       a file saved in its own folder, renamed, read back and removed: 0 is right
//   "GN <source> <gain> <left> <right>" the input's level in tenths of dB below full scale at each extra gain: with
//                                       nothing connected it is the noise, which should rise with the gain
//   "FR <rate> <picture> D <draws>"     two seconds at 20, 30 and 60 draws a second, with an empty draw() (0) and a
//   "FS <spare> L <load>"               picture (1): the draws, what a background job counted in the time left
//                                       (thousands), and the audio load per mille
//   "BASICS DONE"
// Then it plays the input to the headphones, for listening while the gain moves: A is the gain, 1 dB a detent (0-40),
// B the source (MIC, which needs headphones in, HI-Z, LINE). What it plays is held to a quarter of full scale.
#include <enaga/app.hpp>
#include <enaga/files.hpp>
#include <enaga/ui.hpp>

#include <cmath>
#include <cstdint>

namespace {
namespace files = enaga::files;
using enaga::ui::Line;

struct Source { const char *name; int source; };
constexpr Source kMeasured[] = {{"LINE", ENAGA_INPUT_LINE_STEREO}, {"HIZ", ENAGA_INPUT_HIZ}, {"DYN", ENAGA_INPUT_DYNAMIC_MIC}};
constexpr Source kHeard[] = {{"MIC", ENAGA_INPUT_MIC}, {"HI-Z", ENAGA_INPUT_HIZ}, {"LINE", ENAGA_INPUT_LINE_STEREO}};
constexpr float kGains[] = {0.0f, 12.0f, 24.0f, 36.0f, 48.0f, 59.5f};
constexpr int kRates[] = {20, 30, 60};
constexpr int kGainSteps = 3 * 6, kFrameSteps = 3 * 2;

int below(float mean_square) {                           // tenths of dB below full scale
    return mean_square > 1e-12f ? int(-100.0f * std::log10(mean_square) + 0.5f) : 1200;
}
int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
}  // namespace

volatile uint32_t g_spare;

class Basics : public enaga::App {
public:
    bool init() override {
        Line l("RN ");
        enaga::log(l.number(rename_check()));
        next(Stage::gain, 0);
        return true;
    }

    void update(uint32_t) override {
        const uint32_t now = enaga::ms();
        if (stage_ == Stage::gain) {
            if (!measuring_ && now - since_ >= 400) {    // settled
                clear_ = true;
                measuring_ = true;
                since_ = now;
            } else if (measuring_ && now - since_ >= 1000) {
                const float n = frames_ ? float(frames_) : 1.0f;
                Line l("GN ");
                l.add(kMeasured[step_ / 6].name).add(' ').number(int(kGains[step_ % 6])).add(' ');
                enaga::log(l.number(below(left_ / n)).add(' ').number(below(right_ / n)));
                if (step_ + 1 < kGainSteps) next(Stage::gain, step_ + 1);
                else next(Stage::frames, 0);
            }
        } else if (stage_ == Stage::frames) {
            if (!measuring_ && now - since_ >= 300) {
                measuring_ = true;
                since_ = now;
                draws_ = 0;
                spare_ = g_spare;
            } else if (measuring_ && now - since_ >= 2000) {
                Line l("FR ");
                l.number(kRates[step_ / 2]).add(' ').number(step_ % 2).add(" D ").number(int(draws_));
                enaga::log(l);
                Line m("FS ");
                enaga::log(m.number(int((g_spare - spare_) / 1000)).add(" L ").number(int(enaga::audio_load_average())));
                if (step_ + 1 < kFrameSteps) next(Stage::frames, step_ + 1);
                else next(Stage::listen, 0);
            }
        }
    }

    void on_encoder(int encoder, int delta) override {
        if (stage_ != Stage::listen) return;
        if (encoder == 0) {
            gain_ = clamp(gain_ + delta, 0, 40);
            enaga::system::input_gain(float(gain_));
        }
        if (encoder == 1) {
            heard_ = clamp(heard_ + delta, 0, 2);
            enaga::system::input(kHeard[heard_].source);
        }
    }

    void audio(const float *in, float *out, uint32_t frames) override {
        if (clear_) { left_ = 0.0f; right_ = 0.0f; frames_ = 0; clear_ = false; }
        float left = 0.0f, right = 0.0f, peak = 0.0f;
        for (uint32_t i = 0; i < frames; i++) {
            const float l = in[2 * i], r = in[2 * i + 1];
            left += l * l;
            right += r * r;
            peak = std::fmax(peak, std::fmax(std::fabs(l), std::fabs(r)));
        }
        left_ = left_ + left;
        right_ = right_ + right;
        frames_ = frames_ + frames;
        peak_ = std::fmax(peak, peak_ * 0.995f);
        for (uint32_t i = 0; i < 2 * frames; i++)
            out[i] = stage_ == Stage::listen ? std::fmax(-0.25f, std::fmin(0.25f, in[i])) : 0.0f;
    }

    void draw(enaga::Canvas &canvas) override {
        draws_ = draws_ + 1;
        if (stage_ == Stage::frames && step_ % 2 == 0) return;
        canvas.clear();
        if (stage_ == Stage::frames) {                   // a meter page's worth
            for (int i = 0; i < 8; i++) canvas.rect(4 + 15 * i, 100 - int((draws_ * 3 + 11 * i) % 60), 12, 10, uint8_t(4 + i));
            canvas.circle(64, 30, 20, 12);
            canvas.line(64, 30, 64 + int(draws_ % 20), 12, 15);
            for (int row = 0; row < 2; row++) canvas.text(0, 108 + 10 * row, "ABCDEFGHIJKLMNOPQRSTU", 10);
            return;
        }
        if (stage_ != Stage::listen) {
            canvas.text(0, 0, "MEASURING");
            canvas.text(0, 12, "NOTHING IN THE INPUTS", 8);
            return;
        }
        canvas.text(0, 0, kHeard[heard_].name, 15, 2);
        Line l("+");
        l.number(gain_).add(" DB");
        canvas.text(0, 30, l, 15, 3);
        enaga::ui::meter(canvas, 0, 70, 128, 10, enaga::ui::meter_db(peak_));
        canvas.text(0, 100, "A GAIN  B SOURCE", 8);
        canvas.text(0, 112, "HEADPHONES IN", 8);
    }

private:
    enum class Stage { gain, frames, listen };

    void next(Stage stage, int step) {
        stage_ = stage;
        step_ = step;
        measuring_ = false;
        if (stage == Stage::gain) {
            if (step % 6 == 0) enaga::system::input(kMeasured[step / 6].source);
            enaga::system::input_gain(kGains[step % 6]);
        } else if (stage == Stage::frames) {
            enaga::system::input_gain(0.0f);
            enaga::system::frame_rate(kRates[step / 2]);
            if (!counting_) {
                counting_ = true;
                enaga::worker::start(this, [](void *app) {
                    auto &counting = static_cast<Basics *>(app)->counting_;
                    while (enaga::worker::yield() && counting) for (int i = 0; i < 50; i++) g_spare = g_spare + 1;
                });
            }
        } else {
            counting_ = false;
            enaga::system::frame_rate(30);
            enaga::system::input(kHeard[heard_].source);
            enaga::log("BASICS DONE");
        }
        since_ = enaga::ms();
    }

    static void path(char *out, const char *name) {
        const char *folder = files::data_folder();
        while (*folder) *out++ = *folder++;
        while (*name) *out++ = *name++;
        *out = 0;
    }
    static int rename_check() {                          // 0, or a negative file error, or the step that was wrong
        char from[80], to[80], back[8] = {};
        path(from, "/BASICS-A.TXT");
        path(to, "/BASICS-B.TXT");
        files::remove(to);                               // left by a run cut short
        if (int r = files::save(from, "basics", 6)) return r;
        if (int r = files::rename(from, to)) return r;
        if (files::read_all(from, back, sizeof back) != ENAGA_FILE_NOT_FOUND) return 1;
        if (files::read_all(to, back, sizeof back) != 6 || back[0] != 'b') return 2;
        return files::remove(to);
    }

    Stage stage_ = Stage::gain;
    int step_ = 0, gain_ = 0, heard_ = 0;
    bool measuring_ = false;
    volatile bool clear_ = true, counting_ = false;
    uint32_t since_ = 0, spare_ = 0;
    volatile uint32_t draws_ = 0, frames_ = 0;
    volatile float left_ = 0.0f, right_ = 0.0f;
    float peak_ = 0.0f;
};

ENAGA_APP(Basics)
