// runtime/host/web.cpp on the PC, for tests/test_web.py to compare the WebAssembly build with: the script on stdin
// (as render.mjs reads it), the blocks' samples to the file named.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
void web_put_file(const char *path, const uint8_t *data, uint32_t bytes);
int32_t web_start(void);
void web_stop(void);
const float *web_out(void);
const uint8_t *web_canvas(void);
void web_block(void);
void web_key(uint32_t, int32_t);
void web_turn(uint32_t, int32_t);
void web_pad(uint32_t, int32_t);
void web_midi(uint32_t, uint32_t, uint32_t);
void page_log(const char *text) { std::printf("log: %s\n", text); }
[[noreturn]] void page_fatal(const char *reason) {
    std::printf("stopped: %s\n", reason);
    std::exit(0);
}
void page_midi(const uint8_t *, uint32_t) {}
}

int main(int, char **argv) {
    FILE *out = std::fopen(argv[1], "wb");
    char call[32], path[256], local[1024];
    int a = 0, b = 0, c = 0;
    while (std::scanf("%31s", call) == 1) {
        const std::string what = call;
        if (what == "file" && std::scanf("%255s %1023s", path, local) == 2) {
            std::vector<uint8_t> bytes;
            FILE *f = std::fopen(local, "rb");
            for (int x; (x = std::fgetc(f)) != EOF;) bytes.push_back(uint8_t(x));
            std::fclose(f);
            web_put_file(path, bytes.data(), uint32_t(bytes.size()));
        } else if (what == "start") web_start();
        else if (what == "stop") web_stop();
        else if (what == "blocks" && std::scanf("%d", &a) == 1) {
            while (a--) {
                web_block();
                std::fwrite(web_out(), 4, 128, out);
            }
        } else if (what == "canvas") std::fwrite(web_canvas(), 1, 128 * 128, out);
        else if (what == "key" && std::scanf("%d %d", &a, &b) == 2) web_key(uint32_t(a), b);
        else if (what == "turn" && std::scanf("%d %d", &a, &b) == 2) web_turn(uint32_t(a), b);
        else if (what == "pad" && std::scanf("%d %d", &a, &b) == 2) web_pad(uint32_t(a), b);
        else if (what == "midi" && std::scanf("%d %d %d", &a, &b, &c) == 3) web_midi(uint32_t(a), uint32_t(b), uint32_t(c));
        else return 2;
    }
    return std::fclose(out);
}
