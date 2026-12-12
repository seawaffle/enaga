// Pad timing test app (tests/test_input_timing.py): each update() spins for 20 ms, so the main loop reads the panel
// late, as a busy card would make it. Each pad press logs "PT <event_ms()> <ms()>", when the pad was hit and when the
// app heard of it, and each MIDI note on "MT" likewise.
#include <enaga/app.hpp>

class PadTime : public enaga::App {
public:
    bool init() override { enaga::log("padtime ready"); return true; }
    void update(uint32_t ms) override {
        while (enaga::ms() - ms < 20) {}
    }
    void on_pad_press(int, int) override { report("PT "); }
    void on_midi(const enaga::MidiMessage &m) override {
        if ((m.status & 0xF0) == 0x90 && m.data2) report("MT ");
    }

private:
    static void report(const char *tag) {
        char line[40] = {tag[0], tag[1], tag[2]};
        int n = 3;
        n = put(line, n, enaga::event_ms());
        line[n++] = ' ';
        n = put(line, n, enaga::ms());
        line[n] = 0;
        enaga::log(line);
    }
    static int put(char *out, int at, uint32_t value) {
        char digits[12];
        int n = 0;
        do { digits[n++] = char('0' + value % 10); value /= 10; } while (value);
        while (n) out[at++] = digits[--n];
        return at;
    }
};

ENAGA_APP(PadTime)
