// Benchmark B4 with the audio callback at 50, 65 and 80 % of the block and WAV files' offset (tests/apps/cardcap has the
// app; its CARD_LOAD runs). tests/unit/benchmark/b8_card_load.py runs it once for each way playback streams can read.
#define CARD_LOAD
#include "../cardcap/app.cpp"
