// Enaga app runtime: linked into every app. Entry point, static constructors, heap, and the C++ ABI
// hooks a freestanding -fno-exceptions -fno-rtti program needs. No libc and no libsupc++ are linked.
//
// Order on entry: keep the host table, set up the heap, run static constructors (they may log or allocate),
// then ask the app for its callback table. This GCC emits .ctors; .init_array is honoured too in case a
// later toolchain build switches. Destructors are never run: Enaga discards an unloaded app's memory.
#include <new>
#include <enaga/app.hpp>

#include <stddef.h>
#include <stdint.h>

namespace {
const enaga_host_t *g_host;

// First-fit free list over the host's heap region, 8-byte granules, coalescing on free. Single context:
// allocation is main-context only (the audio callback must not allocate).
struct Block {
    size_t size;        // bytes including this header, multiple of 8; low bit set while allocated
    Block *next;        // free list, address order (free blocks only)
};
constexpr size_t kHeader = 8;
static_assert(sizeof(Block) == kHeader);
Block *g_free;

void *heap_take(size_t need, size_t gap);

void heap_init(void *base, size_t size) {
    uintptr_t start = (reinterpret_cast<uintptr_t>(base) + 7) & ~uintptr_t(7);
    size_t usable = (size - (start - reinterpret_cast<uintptr_t>(base))) & ~size_t(7);
    g_free = nullptr;
    if (!base || usable < 2 * kHeader) return;
    g_free = reinterpret_cast<Block *>(start);
    g_free->size = usable;
    g_free->next = nullptr;
}

// Large blocks are staggered across the caches' sets (docs/api.md, "The caches"): each one leaves a free block of
// kStagger bytes in front of it, which smaller allocations can use. Without it, buffers of 64 KiB (one way of L2)
// or a multiple, allocated one after another, would start in the same L2 set, and buffers worked on together (the
// write heads of delay rings) would evict each other on every sample. 1,920 bytes is 15 L2 lines and 30 L1D lines,
// so 34 such buffers in a row start in different L2 sets. When there's no room for the gap, first fit as it is.
constexpr size_t kStaggerFrom = 16 * 1024;
constexpr size_t kStagger = 1920;
static_assert(kStagger % 8 == 0 && kStagger >= 2 * kHeader);

void *heap_alloc(size_t bytes) {
    if (bytes > (size_t(1) << 30)) return nullptr;
    size_t need = (bytes + kHeader + 7) & ~size_t(7);
    if (need < 2 * kHeader) need = 2 * kHeader;
    for (size_t gap = bytes >= kStaggerFrom ? kStagger : 0;; gap = 0) {
        if (void *pointer = heap_take(need, gap)) return pointer;
        if (!gap) return nullptr;
    }
}

void *heap_take(size_t need, size_t gap) {
    for (Block **link = &g_free; *link; link = &(*link)->next) {
        Block *block = *link;
        if (block->size < need + gap) continue;
        if (gap) {                              // the gap stays a free block, in front
            Block *front = block;
            block = reinterpret_cast<Block *>(reinterpret_cast<char *>(front) + gap);
            block->size = front->size - gap;
            block->next = front->next;
            front->size = gap;
            front->next = block;
            link = &front->next;
        }
        if (block->size - need >= 2 * kHeader) {
            Block *rest = reinterpret_cast<Block *>(reinterpret_cast<char *>(block) + need);
            rest->size = block->size - need;
            rest->next = block->next;
            *link = rest;
            block->size = need;
        } else {
            *link = block->next;
        }
        block->size |= 1;
        return reinterpret_cast<char *>(block) + kHeader;
    }
    return nullptr;
}

void heap_free(void *pointer) {
    if (!pointer) return;
    Block *block = reinterpret_cast<Block *>(static_cast<char *>(pointer) - kHeader);
    if (!(block->size & 1)) enaga::fatal("heap: free of a block that is not allocated");
    block->size &= ~size_t(1);
    Block *previous = nullptr, *next = g_free;
    while (next && next < block) { previous = next; next = next->next; }
    block->next = next;
    if (previous) previous->next = block; else g_free = block;
    if (next && reinterpret_cast<char *>(block) + block->size == reinterpret_cast<char *>(next)) {
        block->size += next->size;
        block->next = next->next;
    }
    if (previous && reinterpret_cast<char *>(previous) + previous->size == reinterpret_cast<char *>(block)) {
        previous->size += block->size;
        previous->next = block->next;
    }
}

void *checked_alloc(size_t bytes) {
    void *pointer = heap_alloc(bytes);
    if (!pointer) enaga::fatal("out of memory");
    return pointer;
}
}  // namespace

extern "C" {
typedef void (*init_function)(void);
extern init_function __init_array_start[], __init_array_end[];   // app.ld
extern init_function __ctors_start[], __ctors_end[];
const enaga_app_t *enaga_app_main(void);                        // ENAGA_APP

const enaga_app_t *enaga_entry(const enaga_host_t *host) {
    if (!host || host->abi_version != ENAGA_ABI_VERSION || host->size < sizeof(enaga_host_t)) return nullptr;
    g_host = host;
    heap_init(host->heap, host->heap_size);
    for (init_function *function = __init_array_start; function != __init_array_end; ++function) (*function)();
    for (init_function *function = __ctors_end; function != __ctors_start;) (*--function)();
    return enaga_app_main();
}

void *malloc(size_t bytes) { return heap_alloc(bytes); }
void free(void *pointer) { heap_free(pointer); }

// GCC emits calls to these for struct copies and initialisers even when freestanding.
// memcpy moves doublewords when the two addresses are equally aligned to 8, words when to 4, else bytes: about 0.25,
// 0.5 and 2 cycles a byte, from the caches. A misaligned access doesn't fault on this chip, it rounds the address
// down, so the head and tail go by bytes. __restrict lets GCC pipeline each loop (6 cycles a byte without), and
// counted loops are the form it pipelines. no-tree-loop-distribute-patterns keeps GCC from turning the loops into a
// call to memcpy itself; no-unroll-loops keeps -funroll-loops off them (unrolled, this copy crashes GCC 13). The
// firmware's copy (firmware/hal/libc_min.c) is the same.
typedef uint32_t __attribute__((may_alias)) copy_word;
typedef uint64_t __attribute__((may_alias)) copy_dword;
__attribute__((optimize("no-tree-loop-distribute-patterns", "no-unroll-loops")))
void *memcpy(void *__restrict destination, const void *__restrict source, size_t bytes) {
    auto *__restrict d = static_cast<unsigned char *>(destination);
    auto *__restrict s = static_cast<const unsigned char *>(source);
    const auto apart = reinterpret_cast<uintptr_t>(d) ^ reinterpret_cast<uintptr_t>(s);
    if (bytes >= 16 && !(apart & 7)) {
        while (reinterpret_cast<uintptr_t>(d) & 7) { *d++ = *s++; --bytes; }
        auto *__restrict dq = reinterpret_cast<copy_dword *>(d);
        auto *__restrict sq = reinterpret_cast<const copy_dword *>(s);
        const size_t count = bytes >> 3;
        for (size_t i = 0; i < count; i++) dq[i] = sq[i];
        d += count << 3; s += count << 3; bytes &= 7;
    } else if (bytes >= 8 && !(apart & 3)) {
        while (reinterpret_cast<uintptr_t>(d) & 3) { *d++ = *s++; --bytes; }
        auto *__restrict dw = reinterpret_cast<copy_word *>(d);
        auto *__restrict sw = reinterpret_cast<const copy_word *>(s);
        const size_t count = bytes >> 2;
        for (size_t i = 0; i < count; i++) dw[i] = sw[i];
        d += count << 2; s += count << 2; bytes &= 3;
    }
    while (bytes--) *d++ = *s++;
    return destination;
}
void *memmove(void *destination, const void *source, size_t bytes) {
    auto *d = static_cast<unsigned char *>(destination);
    auto *s = static_cast<const unsigned char *>(source);
    if (d < s) while (bytes--) *d++ = *s++;
    else { d += bytes; s += bytes; while (bytes--) *--d = *--s; }
    return destination;
}
// memset stores doublewords between a byte-wise head and tail: about 8 bytes a cycle against 1. Apps zero buffers
// with it every block: GCC turns `float buf[64] = {}` into a call.
typedef uint64_t __attribute__((may_alias)) fill_dword;
__attribute__((optimize("no-tree-loop-distribute-patterns", "no-unroll-loops")))
void *memset(void *destination, int value, size_t bytes) {
    auto *d = static_cast<unsigned char *>(destination);
    const auto v = static_cast<unsigned char>(value);
    if (bytes >= 16) {
        while (reinterpret_cast<uintptr_t>(d) & 7) { *d++ = v; --bytes; }
        const uint32_t w = v * 0x01010101u;
        const uint64_t q = uint64_t(w) << 32 | w;
        auto *dq = reinterpret_cast<fill_dword *>(d);
        const size_t count = bytes >> 3;
        for (size_t i = 0; i < count; i++) dq[i] = q;
        d += count << 3; bytes &= 7;
    }
    while (bytes--) *d++ = v;
    return destination;
}
int memcmp(const void *a, const void *b, size_t bytes) {
    auto *x = static_cast<const unsigned char *>(a);
    auto *y = static_cast<const unsigned char *>(b);
    for (; bytes; --bytes, ++x, ++y) if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}
size_t strlen(const char *text) { size_t n = 0; while (text[n]) ++n; return n; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
}
int strncmp(const char *a, const char *b, size_t bytes) {
    for (; bytes; --bytes, ++a, ++b) {
        if (*a != *b) return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
        if (!*a) return 0;
    }
    return 0;
}
char *strchr(const char *text, int c) {
    for (;; ++text) {
        if (*text == static_cast<char>(c)) return const_cast<char *>(text);
        if (!*text) return nullptr;
    }
}
char *strrchr(const char *text, int c) {
    const char *found = nullptr;
    for (;; ++text) {
        if (*text == static_cast<char>(c)) found = text;
        if (!*text) return const_cast<char *>(found);
    }
}

// 64-bit division, which the C674x does in software. libgcc has these, but its objects carry unwind tables that
// pull in the C++ unwinder, which an app cannot link (__exidx_start undefined); these come first, so libgcc's are
// never linked. Shift and subtract: up to 64 steps, about as fast as libgcc's for the dividends apps use.
static uint64_t divide(uint64_t n, uint64_t d, uint64_t *remainder) {
    if (d == 0) enaga::fatal("division by zero");
    uint64_t q = 0, r = 0;
    for (int bit = 63; bit >= 0; --bit) {
        if (!r && !(n >> bit)) continue;          // leading zeros of the dividend
        r = r << 1 | (n >> bit & 1);
        if (r >= d) { r -= d; q |= uint64_t(1) << bit; }
    }
    if (remainder) *remainder = r;
    return q;
}
static uint64_t magnitude(int64_t v) { return v < 0 ? 0 - uint64_t(v) : uint64_t(v); }
uint64_t __c6xabi_divull(uint64_t n, uint64_t d) { return divide(n, d, nullptr); }
uint64_t __c6xabi_remull(uint64_t n, uint64_t d) { uint64_t r; divide(n, d, &r); return r; }
int64_t __c6xabi_divlli(int64_t n, int64_t d) {
    uint64_t q = divide(magnitude(n), magnitude(d), nullptr);
    return (n < 0) != (d < 0) ? int64_t(0 - q) : int64_t(q);
}
int64_t __c6xabi_remlli(int64_t n, int64_t d) {   // the sign of the dividend, as C's %
    uint64_t r;
    divide(magnitude(n), magnitude(d), &r);
    return n < 0 ? int64_t(0 - r) : int64_t(r);
}

void abort(void) { enaga::fatal("abort"); }

// build_app.py --checks: GCC checks each pointer the app's own code dereferences (-fsanitize=null,alignment) and
// calls this when one is null or misaligned for its type (a misaligned load or store would round the address down
// silently). The reason names the source file and line: "MISALIGNED synth.cpp:120".
struct ubsan_location { const char *file; uint32_t line, column; };
struct ubsan_type_mismatch { ubsan_location location; const void *type; unsigned char log_alignment, kind; };

[[noreturn]] void __ubsan_handle_type_mismatch_v1_abort(ubsan_type_mismatch *data, uintptr_t pointer) {
    static char reason[48];                     // Enaga keeps 47 characters of a reason
    unsigned n = 0, k = 0;
    const char *what = pointer ? "MISALIGNED " : "NULL POINTER ", *file = data->location.file, *p;
    char digits[10];
    for (p = file; *p; p++) if (*p == '/') file = p + 1;
    for (p = what; *p; p++) reason[n++] = *p;
    for (p = file; *p && n < sizeof reason - 12; p++) reason[n++] = *p;
    reason[n++] = ':';
    uint32_t line = data->location.line;
    do { digits[k++] = char('0' + line % 10); line /= 10; } while (line);
    while (k) reason[n++] = digits[--k];
    reason[n] = 0;
    enaga::fatal(reason);
}

// Atomic read-modify-write on bytes and halfwords. GCC's C6000 back end does it inline for 32-bit words only (the
// load, change and store in a branch's delay slots, where the C674x takes no interrupt) and calls libatomic's
// __atomic_*_1/_2 and libgcc's __sync_*_1/_2 for the narrower ones; neither library is linked. These are a 32-bit
// compare-exchange, which GCC does inline in the same way, of the aligned word holding the value, retried if
// anything in that word changed meanwhile (the other context's write to a neighbour too, which is kept): atomic
// against the audio interrupt, as the 32-bit operations are. Plain loads and stores of every size are already
// atomic, and test-and-set is inline. --gc-sections drops whatever an app does not use. The memory orders are
// all sequentially consistent here: one core, and the compare-exchange is a full barrier for the compiler.
// They are defined under other names and given the library's by asm labels, as GCC treats the names as builtins.
extern "C++" {
namespace {
template <typename T> struct Lane {
    volatile uint32_t *word;
    unsigned shift;
    uint32_t mask;
    explicit Lane(volatile void *p) {
        uintptr_t at = reinterpret_cast<uintptr_t>(p);
        word = reinterpret_cast<volatile uint32_t *>(at & ~uintptr_t(3));
        shift = unsigned(at & 3) * 8;                // little-endian: the byte at offset k is bits 8k up
        mask = uint32_t(T(~T(0))) << shift;
    }
    T of(uint32_t w) const { return T(w >> shift); }
    uint32_t with(uint32_t w, T v) const { return (w & ~mask) | (uint32_t(v) << shift); }
    bool swap(uint32_t &seen, uint32_t next) const {
        return __atomic_compare_exchange_n(word, &seen, next, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
};

template <typename T, typename Op> T change(volatile void *p, Op op, bool want_new) {
    Lane<T> lane(p);
    uint32_t seen = *lane.word;
    T before, after;
    do {
        before = lane.of(seen);
        after = op(before);
    } while (!lane.swap(seen, lane.with(seen, after)));
    return want_new ? after : before;
}

template <typename T> bool compare_exchange(volatile void *p, T *expected, T desired) {
    Lane<T> lane(p);
    uint32_t seen = *lane.word;
    for (;;) {
        T now = lane.of(seen);
        if (now != *expected) { *expected = now; return false; }
        if (lane.swap(seen, lane.with(seen, desired))) return true;
    }
}
}  // namespace
}  // extern "C++"

#define ENAGA_ATOMIC_OPS(N, T)                                                                                        \
    T enaga_atomic_exchange_##N(volatile void *p, T v, int) __asm__("__atomic_exchange_" #N);                        \
    T enaga_atomic_exchange_##N(volatile void *p, T v, int) { return change<T>(p, [v](T) { return v; }, false); }   \
    bool enaga_atomic_compare_exchange_##N(volatile void *p, void *e, T d, bool, int, int)                          \
        __asm__("__atomic_compare_exchange_" #N);                                                                    \
    bool enaga_atomic_compare_exchange_##N(volatile void *p, void *e, T d, bool, int, int) {                        \
        return compare_exchange<T>(p, static_cast<T *>(e), d);                                                       \
    }                                                                                                                 \
    T enaga_sync_val_cas_##N(volatile void *p, T o, T n) __asm__("__sync_val_compare_and_swap_" #N);                 \
    T enaga_sync_val_cas_##N(volatile void *p, T o, T n) { compare_exchange<T>(p, &o, n); return o; }               \
    bool enaga_sync_bool_cas_##N(volatile void *p, T o, T n) __asm__("__sync_bool_compare_and_swap_" #N);           \
    bool enaga_sync_bool_cas_##N(volatile void *p, T o, T n) { return compare_exchange<T>(p, &o, n); }              \
    T enaga_sync_lock_tas_##N(volatile void *p, T v) __asm__("__sync_lock_test_and_set_" #N);                        \
    T enaga_sync_lock_tas_##N(volatile void *p, T v) { return change<T>(p, [v](T) { return v; }, false); }
#define ENAGA_ATOMIC_OP(N, T, NAME, EXPR)                                                                             \
    T enaga_atomic_fetch_##NAME##_##N(volatile void *p, T v, int) __asm__("__atomic_fetch_" #NAME "_" #N);           \
    T enaga_atomic_fetch_##NAME##_##N(volatile void *p, T v, int) {                                                  \
        return change<T>(p, [v](T x) { return T(EXPR); }, false);                                                    \
    }                                                                                                                 \
    T enaga_atomic_##NAME##_fetch_##N(volatile void *p, T v, int) __asm__("__atomic_" #NAME "_fetch_" #N);           \
    T enaga_atomic_##NAME##_fetch_##N(volatile void *p, T v, int) {                                                  \
        return change<T>(p, [v](T x) { return T(EXPR); }, true);                                                     \
    }                                                                                                                 \
    T enaga_sync_fetch_##NAME##_##N(volatile void *p, T v) __asm__("__sync_fetch_and_" #NAME "_" #N);                \
    T enaga_sync_fetch_##NAME##_##N(volatile void *p, T v) { return change<T>(p, [v](T x) { return T(EXPR); }, false); } \
    T enaga_sync_##NAME##_fetch_##N(volatile void *p, T v) __asm__("__sync_" #NAME "_and_fetch_" #N);                \
    T enaga_sync_##NAME##_fetch_##N(volatile void *p, T v) { return change<T>(p, [v](T x) { return T(EXPR); }, true); }
#define ENAGA_ATOMIC_SIZE(N, T)                                                                                       \
    ENAGA_ATOMIC_OPS(N, T)                                                                                            \
    ENAGA_ATOMIC_OP(N, T, add, x + v)                                                                                 \
    ENAGA_ATOMIC_OP(N, T, sub, x - v)                                                                                 \
    ENAGA_ATOMIC_OP(N, T, and, x & v)                                                                                 \
    ENAGA_ATOMIC_OP(N, T, or, x | v)                                                                                  \
    ENAGA_ATOMIC_OP(N, T, xor, x ^ v)                                                                                 \
    ENAGA_ATOMIC_OP(N, T, nand, ~(x & v))
ENAGA_ATOMIC_SIZE(1, uint8_t)
ENAGA_ATOMIC_SIZE(2, uint16_t)
#undef ENAGA_ATOMIC_SIZE
#undef ENAGA_ATOMIC_OP
#undef ENAGA_ATOMIC_OPS

// C++ ABI. Guards assume one context (statics are not initialised from the audio callback).
void __cxa_pure_virtual(void) { enaga::fatal("pure virtual call"); }
void __cxa_deleted_virtual(void) { enaga::fatal("deleted virtual call"); }
int __cxa_guard_acquire(uint64_t *guard) { return *reinterpret_cast<unsigned char *>(guard) == 0; }
void __cxa_guard_release(uint64_t *guard) { *reinterpret_cast<unsigned char *>(guard) = 1; }
void __cxa_guard_abort(uint64_t *) {}
int __cxa_atexit(void (*)(void *), void *, void *) { return 0; }   // destructors never run
void *__dso_handle = &__dso_handle;
}

namespace enaga {
const enaga_host_t &host() { return *g_host; }
[[noreturn]] void fatal(const char *reason) {
    g_host->fatal(reason);
    for (;;) {}
}
}  // namespace enaga

void *operator new(size_t bytes) { return checked_alloc(bytes); }
void *operator new[](size_t bytes) { return checked_alloc(bytes); }
namespace std {
const nothrow_t nothrow{};                      // libsupc++'s, which apps do not link
}

void *operator new(size_t bytes, const std::nothrow_t &) noexcept { return heap_alloc(bytes); }      // nullptr when out
void *operator new[](size_t bytes, const std::nothrow_t &) noexcept { return heap_alloc(bytes); }
void operator delete(void *pointer) noexcept { heap_free(pointer); }
void operator delete[](void *pointer) noexcept { heap_free(pointer); }
void operator delete(void *pointer, size_t) noexcept { heap_free(pointer); }
void operator delete[](void *pointer, size_t) noexcept { heap_free(pointer); }
