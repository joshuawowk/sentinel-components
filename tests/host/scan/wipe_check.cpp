/* What `delete` of sapp_scan/wipe.cpp hands to free(): every block from `new` must be all zero behind its header. Runs before main(). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

static const char *volatile s_block;     /* volatile: the compiler thinks that nobody looks into a block being deleted */
static volatile size_t s_len;
static volatile int s_seen, s_dirty;
extern "C" void __real_free(void *p);
extern "C" void __wrap_free(void *p)
{
    if (s_block && p && s_block >= (char *)p && s_block < (char *)p + 300) {
        s_seen = s_seen + 1;
        for (size_t i = 0; i < s_len; i++) {
            s_dirty = s_dirty + (s_block[i] != 0);
        }
        s_block = nullptr;
    }
    __real_free(p);
}

static struct check_t {
    check_t()
    {
        for (size_t n : {1, 3, 7, 16, 61, 1000}) {
            char *p = static_cast<char *>(::operator new(n));       /* not new char[n]: ASan has its own new[] */
            memset(p, 'x', n);
            s_block = p;
            s_len = n;
            ::operator delete(p);
        }
        for (size_t a : {16, 64, 256}) {
            void *p = ::operator new(77, std::align_val_t(a));
            if ((size_t)p % a) {
                printf("FAIL not aligned to %zu\n", a);
                exit(1);
            }
            memset(p, 'x', 77);
            s_block = (char *)p;
            s_len = 77;
            ::operator delete(p, std::align_val_t(a));
        }
        {
            std::vector<int> v(40, 7);
            s_block = (char *)v.data();
            s_len = 160;
            v.resize(4000);                         /* grows: the old block goes */
        }
        {
            std::string *t = new std::string(100, 's');
            s_block = t->data();
            s_len = 100;
            delete t;
        }
        printf("wipe: %d blocks, %d bytes left\n", s_seen, s_dirty);
        if (s_seen != 11 || s_dirty) {
            printf("FAIL wipe\n");
            exit(1);
        }
    }
} s_check;
