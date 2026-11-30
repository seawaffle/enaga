// Pointer checks (tests/test_checks.py, built with build_app.py --checks or without): STEP 1 reads through a null
// pointer, STEP 2 reads an int at an address one byte past an aligned one. Unchecked, neither faults (the read
// returns garbage, the misaligned one the aligned word below it); checked, each stops the app naming this line.
#include <enaga/app.hpp>

class Checks : public enaga::App {
public:
    void on_key(int key, bool down) override {
        if (down && key == ENAGA_KEY_STEP1) null_ = true;
        if (down && key == ENAGA_KEY_STEP1 + 1) misaligned_ = true;
    }
    void update(uint32_t) override {
        int *volatile nowhere = nullptr;
        int *volatile odd = reinterpret_cast<int *>(bytes_ + 1);
        if (null_) { null_ = false; sum_ += *nowhere; enaga::log("NULL READ"); }               // line 15
        if (misaligned_) { misaligned_ = false; sum_ += *odd; enaga::log("MISALIGNED READ"); }  // line 16
    }

private:
    alignas(4) unsigned char bytes_[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    volatile int sum_ = 0;
    volatile bool null_ = false, misaligned_ = false;
};

ENAGA_APP(Checks)
