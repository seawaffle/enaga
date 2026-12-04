// Build tool check app (tests/test_build_tools.py): sources in a subfolder, a header included from the app's top
// folder, a *.ti.c file, and per-file flags from enaga-app.json.
#include <enaga/app.hpp>

#include "dsp/gain.hpp"

class Subfolders : public enaga::App {
public:
    bool init() override { return gain_factor() == GAIN_EXPECTED; }
    void audio(const float *in, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = in[i];
        apply_gain(out, 2 * frames);
    }
};

ENAGA_APP(Subfolders)
