// Menu test app (tests/test_menu.py): counts its starts in its own settings (enaga::Settings), plays a constant
// level (so a switch's fade shows in the output), STEP 1 opens the Enaga menu itself, STEP 2 makes stop() never
// finish (saving to the card all the while, which feeds the watchdog), STEP 3 says it is busy (AUTO OFF waits),
// STEP 4 mutes the speaker. It logs UPDATE MS BEFORE INIT if update() is given a time before what init() read.
#include <enaga/app.hpp>
#include <enaga/settings.hpp>

class MenuTest : public enaga::App {
public:
    bool init() override {
        settings_.load();
        settings_.set("STARTS", settings_.get("STARTS", 0) + 1);
        settings_.set("NOTE", "SAVED BY MENU-TEST");
        bool saved = settings_.save() == ENAGA_FILE_OK;
        init_ms_ = enaga::ms();                    // after the card work, as an app's init may well end
        return saved;
    }
    void update(uint32_t ms) override {
        if (static_cast<int32_t>(ms - init_ms_) < 0 && !told_) { enaga::log("UPDATE MS BEFORE INIT"); told_ = true; }
    }
    void on_key(int key, bool down) override {
        if (!down) return;
        if (key == ENAGA_KEY_STEP1) enaga::system::open_menu();
        if (key == ENAGA_KEY_STEP1 + 1) slow_stop_ = true;
        if (key == ENAGA_KEY_STEP1 + 2) enaga::system::set_busy(true);
        if (key == ENAGA_KEY_STEP1 + 3) enaga::system::speaker(false);
    }
    void stop() override {
        while (slow_stop_) enaga::files::save("/RECORD/SPIN.TXT", "x", 1);
    }
    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.25f;
    }

private:
    enaga::Settings settings_;
    volatile bool slow_stop_ = false;
    uint32_t init_ms_ = 0;
    bool told_ = false;
};

ENAGA_APP(MenuTest)
