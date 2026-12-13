// memcpy check app: does nothing but keep the runtime's memcpy and memset linked, which tests/test_memcpy.py calls
// directly.
#include <enaga/app.hpp>

extern "C" {
void *memcpy(void *, const void *, unsigned);                    // runtime/runtime.cpp
void *memset(void *, int, unsigned);
void *(*volatile g_memcpy)(void *, const void *, unsigned) = memcpy;   // volatile: never folded away
void *(*volatile g_memset)(void *, int, unsigned) = memset;
}

class MemcpyCheck : public enaga::App {
public:
    bool init() override { return g_memcpy && g_memset; }   // the reads keep both, and so the functions, in the link
};

ENAGA_APP(MemcpyCheck)
