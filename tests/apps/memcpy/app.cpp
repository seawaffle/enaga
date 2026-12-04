// memcpy check app: does nothing but keep the runtime's memcpy linked, which tests/test_memcpy.py calls directly.
#include <enaga/app.hpp>

extern "C" {
void *memcpy(void *, const void *, unsigned);                    // runtime/runtime.cpp
void *(*volatile g_memcpy)(void *, const void *, unsigned) = memcpy;   // volatile: never folded away
}

class MemcpyCheck : public enaga::App {
public:
    bool init() override { return g_memcpy != nullptr; }   // the read keeps g_memcpy, and so memcpy, in the link
};

ENAGA_APP(MemcpyCheck)
