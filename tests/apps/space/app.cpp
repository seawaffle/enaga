// files::space on the emulator (tests/test_card_space.py): logs "SPACE <result> <free KiB> <total KiB>" once the count
// is ready, again after a 1 MiB files::save in its folder, and after removing it; then "SPACE DONE".
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <cstdint>

namespace files = enaga::files;

class Space : public enaga::App {
public:
    void update(uint32_t) override {
        uint32_t free = 0, total = 0;
        const int32_t r = files::space(free, total);
        if (step_ > 2 || r == ENAGA_FILE_BUSY) return;
        report(r, free, total);
        char path[64];
        int n = 0;
        for (const char *p = files::data_folder(); *p; p++) path[n++] = *p;
        for (const char *p = "/ONE.BIN"; *p; p++) path[n++] = *p;
        path[n] = 0;
        if (step_ == 0) {
            uint8_t *data = new uint8_t[1 << 20];
            for (uint32_t i = 0; i < (1u << 20); i++) data[i] = uint8_t(i);
            files::save(path, data, 1 << 20);
            delete[] data;
        } else if (step_ == 1) {
            files::remove(path);
        } else if (step_ == 2) {
            enaga::log("SPACE DONE");
        }
        step_++;
    }

private:
    static void report(int32_t r, uint32_t free, uint32_t total) {
        char text[40] = "SPACE ";
        int k = 6;
        if (r < 0) { text[k++] = '-'; r = -r; }
        k = put(text, k, uint32_t(r));
        text[k++] = ' ';
        k = put(text, k, free);
        text[k++] = ' ';
        k = put(text, k, total);
        text[k] = 0;
        enaga::log(text);
    }
    static int put(char *text, int k, uint32_t v) {
        char d[12];
        int n = 0;
        do { d[n++] = char('0' + v % 10); v /= 10; } while (v);
        while (n) text[k++] = d[--n];
        return k;
    }
    int step_ = 0;
};

ENAGA_APP(Space)
