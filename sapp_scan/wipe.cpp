/*
 * CONFIG_SAPP_SCAN_WIPE: every `delete` overwrites the block before it is freed. zxing-cpp keeps a code's bits and text
 * in strings and vectors, all from std::allocator, which comes here; and a growing string frees its old block here too.
 * It replaces the operators of the whole app (the C++ standard allows that), also for ESP-IDF's own C++ such as NVS. The
 * array and nothrow forms in libstdc++ call these.
 *
 * `new` notes the size in front of the block. heap_caps_get_allocated_size() is no help: it gives the rounded size, and with
 * heap poisoning on, the canary stands between the size asked for and that one. Overwriting it stops the app at the free().
 */
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

extern "C" void sapp_scan_wipe_linked(void) {}      /* see CMakeLists.txt */

namespace {
struct head_t {
    void *raw;              /* what malloc() gave */
    std::size_t size;
};

void *get(std::size_t n, std::size_t align)
{
    std::size_t more = sizeof(head_t) + (align > sizeof(head_t) ? align : 0);
    void *raw = n <= SIZE_MAX - more ? std::malloc(n + more) : nullptr;
    if (!raw) {
        throw std::bad_alloc();
    }
    std::uintptr_t p = reinterpret_cast<std::uintptr_t>(raw) + sizeof(head_t);
    if (align > sizeof(head_t)) {
        p = (p + align - 1) & ~static_cast<std::uintptr_t>(align - 1);
    }
    head_t *h = reinterpret_cast<head_t *>(p) - 1;
    h->raw = raw;
    h->size = n;
    return reinterpret_cast<void *>(p);
}

void put(void *p) noexcept
{
    if (!p) {
        return;
    }
    head_t *h = static_cast<head_t *>(p) - 1;
    volatile unsigned char *v = static_cast<volatile unsigned char *>(p);
    for (std::size_t n = h->size; n; n--) {
        *v++ = 0;
    }
    std::free(h->raw);
}
}   // namespace

void *operator new(std::size_t n) { return get(n, 0); }
void *operator new(std::size_t n, std::align_val_t a) { return get(n, static_cast<std::size_t>(a)); }
void operator delete(void *p) noexcept { put(p); }
void operator delete(void *p, std::size_t) noexcept { put(p); }
void operator delete(void *p, std::align_val_t) noexcept { put(p); }
void operator delete(void *p, std::size_t, std::align_val_t) noexcept { put(p); }
