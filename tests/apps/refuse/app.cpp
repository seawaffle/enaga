// An app whose init() refuses to start (tests/test_usb_debug.py: installed and run, the menu's named refusal reaches
// send_app).
#include <enaga/app.hpp>

class Refuse : public enaga::App {
public:
    bool init() override { return false; }
};

ENAGA_APP(Refuse)
