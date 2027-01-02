/*
 * CONFIG_SAPP_SCAN_WIPE: every `delete` overwrites the block before it is freed. zxing-cpp keeps a code's bits and text
 * in strings and vectors, all from std::allocator, which comes here; and a growing string frees its old block here too.
 * It replaces the operators of the whole app (the C++ standard allows that), libstdc++'s own strings included. The
 * array and nothrow forms in libstdc++ call these.
 */
#include <cstddef>
#include <cstdlib>
#include <new>
#include "esp_heap_caps.h"

extern "C" void sapp_scan_wipe_linked(void) {}      /* see CMakeLists.txt */

static void wipe_free(void *p) noexcept
{
    if (!p) {
        return;
    }
    volatile unsigned char *v = static_cast<volatile unsigned char *>(p);
    for (size_t n = heap_caps_get_allocated_size(p); n; n--) {
        *v++ = 0;
    }
    free(p);
}

void operator delete(void *p) noexcept { wipe_free(p); }
void operator delete(void *p, std::size_t) noexcept { wipe_free(p); }
void operator delete(void *p, std::align_val_t) noexcept { wipe_free(p); }
void operator delete(void *p, std::size_t, std::align_val_t) noexcept { wipe_free(p); }
