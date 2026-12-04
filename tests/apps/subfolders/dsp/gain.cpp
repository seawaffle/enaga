#include "dsp/gain.hpp"   // from the app's top folder (build_app.py adds it to the include path)

int gain_factor() { return GAIN; }

extern "C" float squash(float v) { return v > 1.0f ? 1.0f : v; }
