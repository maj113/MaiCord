// The startup trace of the Android image (--option startup_trace, rules/android.txt): every other source is
// compiled with -finstrument-functions-after-inlining, and this unit records the first call of each function of the
// image in order. 2, 5, 10 and 30 s after the first call it writes the list to logcat (tag maicord-order, one line of
// up to 400 offsets from the image start), which tools/android_startup_order.py turns into rules/android_startup.order.
// A trace build is never shipped.

extern "C" {
extern char __ehdr_start[];
int __android_log_write(int priority, const char* tag, const char* text);
int pthread_create(unsigned long* thread, const void* attr, void* (*start)(void*), void* arg);
}

namespace {

constexpr unsigned kMaxOrder = 1u << 17;
// One bit for each 4-byte code offset of the first 16 MiB of the image.
unsigned g_seen[(16u << 20) / 4 / 32];
unsigned g_order[kMaxOrder];
unsigned g_count;

__attribute__((no_instrument_function)) void sleep_ms(long ms) {
    long time[2] = {ms / 1000, (ms % 1000) * 1000000};
    register long x8 __asm__("x8") = 101; // nanosleep
    register long x0 __asm__("x0") = reinterpret_cast<long>(time);
    register long x1 __asm__("x1") = 0;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1) : "memory");
}

__attribute__((no_instrument_function)) void append_hex(char* line, unsigned* at, unsigned value, unsigned digits) {
    static const char hex[] = "0123456789abcdef";
    for (unsigned shift = digits * 4; shift;) {
        shift -= 4;
        line[(*at)++] = hex[(value >> shift) & 15];
    }
}

__attribute__((no_instrument_function)) void write_trace(unsigned pass) {
    const unsigned count = __atomic_load_n(&g_count, __ATOMIC_ACQUIRE);
    const unsigned total = count < kMaxOrder ? count : kMaxOrder;
    char line[3600];
    for (unsigned start = 0; start < total; start += 400) {
        unsigned at = 0;
        line[at++] = 'P';
        line[at++] = static_cast<char>('0' + pass);
        line[at++] = ' ';
        append_hex(line, &at, start, 8);
        line[at++] = ':';
        for (unsigned i = start; i < total && i < start + 400; ++i) {
            line[at++] = ' ';
            append_hex(line, &at, __atomic_load_n(&g_order[i], __ATOMIC_RELAXED), 6);
        }
        line[at] = 0;
        __android_log_write(4, "maicord-order", line);
    }
}

__attribute__((no_instrument_function)) void* trace_thread(void*) {
    static const long kAt[] = {2000, 5000, 10000, 30000};
    long now = 0;
    for (unsigned i = 0; i < 4; ++i) {
        sleep_ms(kAt[i] - now);
        now = kAt[i];
        write_trace(i + 1);
    }
    return nullptr;
}

} // namespace

// Called after inlining, so only for the functions the image keeps. Kept visible: the calls appear after the link's
// internalization.
extern "C" __attribute__((no_instrument_function, used, retain, visibility("default"))) void
__cyg_profile_func_enter(void* function, void*) {
    const unsigned long offset = static_cast<unsigned long>(static_cast<char*>(function) - __ehdr_start);
    unsigned* word = &g_seen[(offset >> 7) & (sizeof(g_seen) / 4 - 1)];
    const unsigned bit = 1u << ((offset >> 2) & 31);
    if ((__atomic_load_n(word, __ATOMIC_RELAXED) & bit) || (__atomic_fetch_or(word, bit, __ATOMIC_RELAXED) & bit))
        return;
    const unsigned index = __atomic_fetch_add(&g_count, 1, __ATOMIC_ACQ_REL);
    if (index < kMaxOrder)
        __atomic_store_n(&g_order[index], static_cast<unsigned>(offset), __ATOMIC_RELEASE);
    if (index == 0) {
        unsigned long thread;
        pthread_create(&thread, nullptr, trace_thread, nullptr);
    }
}

extern "C" __attribute__((no_instrument_function, used, retain, visibility("default"))) void
__cyg_profile_func_exit(void*, void*) {}
