// USBHOST: could the unit's USB port power a USB keyboard? A check for a unit (docs/hardware.md step 48; smpltrek-re
// HW-69): whether the board puts 5 V on the port when the chip asks for it as a USB host. No adapter needed.
//
// It waits for the cable to be unplugged (CFGCHIP2's USB0VBUSSENSE, the PHY's own sense of the port's voltage, at 0 for
// two seconds), so the unit never drives a port a computer powers. Then, by itself, in about two seconds:
//   A  the port as it is: the sense should read 0
//   B  host mode forced (CFGCHIP2 USB0OTGMODE 1), no session: whether forcing it alone moves the sense bit
//   A2 no override again: the sense must still be 0, or it stops there
//   C  host mode forced and a session (DEVCTL SESSION): the controller raises USB0_DRVVBUS, which asks for 5 V (SPRUH79C
//      33.2.5; STATR bit 0 says it does). Half a second of the sense: 1 means there is 5 V
//   D  the session ended: how long the sense stays (a port that was powered holds its charge for a moment)
// and everything back as it was. Each line "UH <part> S <sensed, per mille> R <DRVVBUS> V <DEVCTL, hex>"; D's
// "UH D <microseconds>"; the answer "UH 5V YES", "UH 5V NO" or "UH UNCLEAR". They go to the log, the screen and
// USBHOST.TXT in the app's folder. USB's interrupts are masked meanwhile; plugging the cable in again starts USB afresh.
//
// The emulator has no host mode: its test sets g_dry_run, which leaves out forcing it and starting the session.
#include <enaga/app.hpp>
#include <enaga/files.hpp>
#include <enaga/ui.hpp>

#include <cstdint>

volatile uint32_t g_dry_run;

namespace {
using enaga::ui::Line;

volatile uint32_t &word(uint32_t address) { return *reinterpret_cast<volatile uint32_t *>(address); }
volatile uint8_t &byte(uint32_t address) { return *reinterpret_cast<volatile uint8_t *>(address); }
constexpr uint32_t kUsb = 0x01E00000u, kStatus = kUsb + 0x08, kClear = kUsb + 0x28, kMaskSet = kUsb + 0x30,
                   kMaskClear = kUsb + 0x34, kControl = kUsb + 0x460, kPhy = 0x01C14184u;
constexpr uint32_t kSources = 0x01FF1E1Fu;               // firmware/usb/usb_c6748.h
constexpr uint32_t kModeBits = 3u << 13, kForceHost = 1u << 13;

bool sensed() { return word(kPhy) >> 16 & 1; }
void mode(uint32_t bits) { if (!g_dry_run) word(kPhy) = (word(kPhy) & ~kModeBits) | bits; }
uint32_t cycles() { uint32_t v; asm volatile("mvc .s2 tscl, %0" : "=b"(v)); return v; }
}  // namespace

class UsbHost : public enaga::App {
public:
    void update(uint32_t) override {
        const uint32_t now = enaga::ms();
        if (stage_ == wait) {
            if (sensed()) since_ = now;
            if (now - since_ < 2000) return;
            word(kMaskClear) = kSources;                 // USB's interrupts, until the end
            enter(a, now);
            return;
        }
        if (stage_ == done) return;
        samples_++;
        high_ += sensed();
        if (now - since_ < (stage_ == c ? 500u : 200u)) return;
        const uint32_t high = high_ * 1000 / samples_;
        report(high);
        switch (stage_) {
        case a:
            mode(kForceHost);
            enter(b, now);
            break;
        case b:
            forced_ = high;
            mode(0);
            enter(a2, now);
            break;
        case a2:
            if (high) { finish("UH UNCLEAR"); break; }   // the cable is back, or something else feeds the port
            mode(kForceHost);
            if (!g_dry_run) byte(kControl) = uint8_t(byte(kControl) | 1);
            enter(c, now);
            break;
        default: {                                       // c
            const bool driven = word(kStatus) & 1;
            byte(kControl) = uint8_t(byte(kControl) & ~1);
            mode(0);
            const uint32_t start = cycles();
            uint32_t held = 0;
            for (uint32_t gone; (gone = cycles() - start) < 372u * 20000u;) if (sensed()) held = gone / 372u + 1;
            Line l("UH D ");
            add(l.number(int(held)));
            if (forced_ == 0 && high > 900) finish("UH 5V YES");
            else if (high < 10 && driven) finish("UH 5V NO");
            else finish("UH UNCLEAR");
        }
        }
    }

    void draw(enaga::Canvas &canvas) override {
        canvas.clear();
        canvas.text(0, 0, stage_ == wait ? "UNPLUG" : stage_ == done ? "PLUG IN" : "WAIT", 15, 3);
        canvas.text(0, 26, stage_ == wait ? "THE USB CABLE" : stage_ == done ? "THE USB CABLE AGAIN" : "DON'T PLUG IT IN YET");
        for (int i = 0; i < lines_; i++) canvas.text(0, 44 + 11 * i, text_[i], 10);
    }

private:
    enum Stage { wait, a, b, a2, c, done };

    void enter(Stage stage, uint32_t now) {
        stage_ = stage;
        since_ = now;
        samples_ = high_ = 0;
    }
    void add(const char *line) {
        enaga::log(line);
        if (lines_ < 7) enaga::ui::detail::copy(text_[lines_++], sizeof text_[0], line);
    }
    void report(uint32_t high) {
        static const char *const names[] = {"", "A", "B", "A2", "C"};
        Line l("UH ");
        l.add(names[stage_]).add(" S ").number(int(high)).add(" R ").number(int(word(kStatus) & 1)).add(" V ");
        add(l.hex(byte(kControl), 2));
    }
    void finish(const char *verdict) {
        mode(0);
        word(kClear) = kSources;                         // what came up meanwhile is not Enaga's to answer
        word(kMaskSet) = kSources;
        add(verdict);
        char file[7 * 24], path[80], *p = file, *q = path;
        for (int i = 0; i < lines_; i++) {
            for (const char *s = text_[i]; *s; s++) *p++ = *s;
            *p++ = '\r'; *p++ = '\n';
        }
        for (const char *s = enaga::files::data_folder(); *s; s++) *q++ = *s;
        for (const char *s = "/USBHOST.TXT"; *s; s++) *q++ = *s;
        *q = 0;
        enaga::files::save(path, file, uint32_t(p - file));
        stage_ = done;
    }

    Stage stage_ = wait;
    uint32_t since_ = enaga::ms(), samples_ = 0, high_ = 0, forced_ = 0;
    int lines_ = 0;
    char text_[7][22] = {};
};

ENAGA_APP(UsbHost)
