/* MaiCord's build tool, freestanding C++ as MaiCord itself (include/maicord: core/win32_*.hpp, sys/linux):
 * build {--checkout DIR | --source DIR --tree DIR --out DIR --llvm DIR} [--rules DIR] [--system SYSTEM]
 * [--jobs N] [--option NAME]... [--dump FILE] [--times] [--verbose] [OPTION]... [TARGET...]
 * tools/build.cmd and tools/build.sh run it with --checkout: it finds the toolchain (Windows: also Visual
 * Studio and the SDK), hands the run to the checkout's own tool and takes the build directory's lock. Zap's
 * utils/zap/build/build.cmd and build.sh add --out, --rules and the layout of its checkout: --tool (this
 * source) and --pin (the toolchain pin). The
 * OPTIONs are AGENTS.md's table (is_option). It reads rules/ (build.txt describes them) and runs the
 * commands of the requested targets whose inputs or command changed, in parallel, longest chain first.
 * -KeepIntermediates keeps the objects, depfiles and compile_commands.json; else a run leaves the client,
 * its assets, the tool and TREE/state.txt. -Test also runs the test cases. --dump writes the planned
 * commands and runs none; --times shows the phases; --format prints the newest rules format it reads. */
#include "maicord/sys/libc/stddef.h"
#include "maicord/sys/libc/stdint.h"
#include "maicord/sys/initializer_list.hpp"
#if defined(_WIN32)
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/core/win32_process_launch.hpp"
#include "maicord/sys/process_info.hpp"
/* ntdll's calls beyond winternl.h, as wdm.h, ntifs.h and phnt declare them; the only other import is
   kernel32's CreateProcessW, which registers the child with the Win32 subsystem as Python needs. */
struct DirectoryEntry { /* FILE_DIRECTORY_INFORMATION */
    ULONG next, index;
    int64_t creation, access, last_write, change, end_of_file, allocation;
    ULONG attributes, name_bytes;
    WCHAR name[1];
};
struct NetworkOpenInformation { /* FILE_NETWORK_OPEN_INFORMATION */
    int64_t creation, access, last_write, change, allocation, end_of_file;
    ULONG attributes;
};
#define NTCALL extern "C" __declspec(dllimport) NTSTATUS NTAPI
NTCALL NtReadFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, PLARGE_INTEGER, PULONG);
NTCALL NtWriteFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, PLARGE_INTEGER, PULONG);
NTCALL NtQueryDirectoryFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG, BOOLEAN,
                            PUNICODE_STRING, BOOLEAN);
NTCALL NtQueryFullAttributesFile(POBJECT_ATTRIBUTES, NetworkOpenInformation*);
NTCALL NtSetInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
NTCALL NtQueryInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
NTCALL NtAllocateVirtualMemory(HANDLE, PVOID*, ULONG_PTR, PSIZE_T, ULONG, ULONG);
NTCALL NtTerminateProcess(HANDLE, NTSTATUS);
NTCALL NtSetInformationObject(HANDLE, ULONG, PVOID, ULONG);
NTCALL NtCreateMutant(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, BOOLEAN);
NTCALL NtWaitForMultipleObjects(ULONG, HANDLE[], int, BOOLEAN, PLARGE_INTEGER);
NTCALL NtCreateSection(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PLARGE_INTEGER, ULONG, ULONG, HANDLE);
NTCALL NtMapViewOfSection(HANDLE, HANDLE, PVOID*, ULONG_PTR, SIZE_T, PLARGE_INTEGER, PSIZE_T, ULONG, ULONG, ULONG);
NTCALL NtUnmapViewOfSection(HANDLE, PVOID);
NTCALL NtCreateEvent(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG, BOOLEAN);
NTCALL NtSetEvent(HANDLE, LONG*);
NTCALL NtDuplicateObject(HANDLE, HANDLE, HANDLE, PHANDLE, ACCESS_MASK, ULONG, ULONG);
NTCALL NtCreateJobObject(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
NTCALL NtSetInformationJobObject(HANDLE, ULONG, PVOID, ULONG);
NTCALL NtAssignProcessToJobObject(HANDLE, HANDLE);
NTCALL NtResumeThread(HANDLE, PULONG);
NTCALL RtlCreateUserThread(HANDLE, PVOID, BOOLEAN, ULONG, SIZE_T, SIZE_T, NTSTATUS(NTAPI*)(PVOID), PVOID,
                           PHANDLE, PVOID);
extern "C" __declspec(dllimport) __declspec(noreturn) void NTAPI RtlExitUserThread(NTSTATUS);
NTCALL NtOpenKey(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
NTCALL NtQueryValueKey(HANDLE, PUNICODE_STRING, ULONG, PVOID, ULONG, PULONG);
NTCALL RtlSetEnvironmentVariable(PVOID*, PUNICODE_STRING, PUNICODE_STRING);
extern "C" __declspec(dllimport) ULONG NTAPI RtlQueryPerformanceCounter(PLARGE_INTEGER);
extern "C" __declspec(dllimport) ULONG NTAPI RtlQueryPerformanceFrequency(PLARGE_INTEGER);
NTCALL RtlUTF8ToUnicodeN(PWSTR, ULONG, PULONG, const CHAR*, ULONG);
NTCALL RtlUnicodeToUTF8N(CHAR*, ULONG, PULONG, const WCHAR*, ULONG);
#else
#include "maicord/sys/linux/calls.hpp"
using namespace maicord;
#endif

/* The memory functions the compiler calls */
extern "C" void* memcpy(void* to, const void* from, size_t n) {
    void* r = to;
    asm volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(n) : : "memory");
    return r;
}
extern "C" void* memset(void* to, int c, size_t n) {
    void* r = to;
    asm volatile("rep stosb" : "+D"(to), "+c"(n) : "a"(c) : "memory");
    return r;
}

/* Memory: arenas that only grow, one for the tool and one per listing thread; fresh pages start zeroed. */
[[noreturn]] static void die(const char* format, ...);
struct Arena {
    char *base, *end, *committed;
    void* take(size_t n) {
        if (!base) {
#if defined(_WIN32)
            SIZE_T size = (size_t)1 << 36;
            void* p = nullptr;
            NtAllocateVirtualMemory((HANDLE)-1, &p, 0, &size, MEM_RESERVE, PAGE_READWRITE);
#else
            long r = sys_mmap(nullptr, (size_t)1 << 34, kProtectRead | kProtectWrite,
                              kMapPrivate | kMapAnonymous | kMapNoReserve);
            void* p = r < 0 ? nullptr : (void*)r;
#endif
            base = end = committed = (char*)p;
        }
        char* p = end;
        end += (n + 15) & ~(size_t)15;
#if defined(_WIN32)
        if (end > committed) { /* commit in steps of 64 KiB: the private bytes stay what the tool uses */
            void* at = committed;
            SIZE_T more = ((size_t)(end - committed) + 0xFFFF) & ~(size_t)0xFFFF;
            if (NtAllocateVirtualMemory((HANDLE)-1, &at, 0, &more, MEM_COMMIT, PAGE_READWRITE) < 0)
                die("out of memory");
            committed += more;
        }
#endif
        return p;
    }
};
static Arena memory;
static void* alloc(size_t n) { return memory.take(n); }
/* The last allocation grows in place. */
static void* grow(void* p, size_t old, size_t n) {
    if (p && (char*)p + ((old + 15) & ~(size_t)15) == memory.end) {
        memory.end = (char*)p;
        return alloc(n);
    }
    void* q = alloc(n);
    if (old) memcpy(q, p, old);
    return q;
}
template <class T> static T* make() { return (T*)alloc(sizeof(T)); }

template <class T> struct Vec {
    T* v;
    int n, cap;
    void push(T x) {
        if (n == cap) {
            int c = cap ? cap * 2 : 8;
            v = (T*)grow(v, sizeof(T) * (size_t)cap, sizeof(T) * (size_t)c);
            cap = c;
        }
        v[n++] = x;
    }
    void add(const Vec& o) {
        for (int i = 0; i < o.n; ++i) push(o.v[i]);
    }
    T* begin() const { return v; }
    T* end() const { return v + n; }
};
typedef Vec<char*> Words;

static size_t len(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}
struct Buf {
    char* s;
    size_t n, cap;
    void put(const char* t, size_t k) {
        if (n + k + 1 > cap) {
            size_t c = (n + k + 1) * 2;
            s = (char*)grow(s, cap, c);
            cap = c;
        }
        memcpy(s + n, t, k);
        s[n += k] = 0;
    }
    void put(const char* t) { put(t, len(t)); }
    void put(char c) { put(&c, 1); }
};

/* Strings */
static int compare(const char* a, const char* b) {
    while (*a && *a == *b) ++a, ++b;
    return (unsigned char)*a - (unsigned char)*b;
}
static bool same(const char* a, const char* b) { return !compare(a, b); }
static bool starts(const char* s, const char* prefix) {
    while (*prefix)
        if (*s++ != *prefix++) return false;
    return true;
}
static bool ends(const char* s, const char* suffix) {
    size_t a = len(s), b = len(suffix);
    return a >= b && same(s + a - b, suffix);
}
static char* find_char(const char* s, char c) {
    for (; *s; ++s)
        if (*s == c) return (char*)s;
    return nullptr;
}
static char* find_last(const char* s, char c) {
    char* last = nullptr;
    for (; *s; ++s)
        if (*s == c) last = (char*)s;
    return last;
}
static char* find(const char* s, const char* what) {
    for (; *s; ++s)
        if (starts(s, what)) return (char*)s;
    return nullptr;
}
static char* find_any(const char* s, const char* set) {
    for (; *s; ++s)
        if (find_char(set, *s)) return (char*)s;
    return nullptr;
}
static size_t span_not(const char* s, const char* set) {
    size_t n = 0;
    while (s[n] && !find_char(set, s[n])) ++n;
    return n;
}
static char* dup_n(const char* s, size_t n) {
    char* r = (char*)alloc(n + 1);
    memcpy(r, s, n);
    return r;
}
static char* dup(const char* s) { return dup_n(s, len(s)); }
static int64_t parse_number(char** p, int base = 10) {
    while (**p == ' ') ++*p;
    int negative = **p == '-';
    *p += negative;
    int64_t v = 0;
    for (;; ++*p) {
        int c = **p, d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * base + d;
    }
    return negative ? -v : v;
}
/* printf's %s %.*s %c %d %u %x, with ll, 0 and a width */
static void vformat(Buf* b, const char* f, __builtin_va_list a) {
    for (; *f; ++f) {
        if (*f != '%') {
            b->put(*f);
            continue;
        }
        int zero = 0, width = 0, precision = -1, wide = 0;
        if (*++f == '0') zero = 1, ++f;
        while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (f[0] == '.' && f[1] == '*') precision = __builtin_va_arg(a, int), f += 2;
        while (*f == 'l') wide = 1, ++f;
        if (*f == 's') {
            const char* s = __builtin_va_arg(a, const char*);
            b->put(s, precision >= 0 ? (size_t)precision : len(s));
        } else if (*f == 'c') b->put((char)__builtin_va_arg(a, int));
        else if (*f == 'd' || *f == 'u' || *f == 'x') {
            uint64_t v;
            int negative = 0, k = 0, base = *f == 'x' ? 16 : 10;
            char digits[24];
            if (*f == 'd') {
                int64_t x = wide ? __builtin_va_arg(a, long long) : __builtin_va_arg(a, int);
                negative = x < 0;
                v = negative ? 0 - (uint64_t)x : (uint64_t)x;
            } else v = wide ? __builtin_va_arg(a, unsigned long long) : __builtin_va_arg(a, unsigned);
            do digits[k++] = "0123456789abcdef"[v % (unsigned)base];
            while (v /= (unsigned)base);
            if (negative) b->put('-');
            for (; width > k + negative; --width) b->put(zero ? '0' : ' ');
            while (k) b->put(digits[--k]);
        } else b->put(*f);
    }
}
/* vformat of the arguments after f, into b */
#define FORMAT(b, f)                                                                                       \
    __builtin_va_list a;                                                                                   \
    __builtin_va_start(a, f);                                                                              \
    vformat(b, f, a);                                                                                      \
    __builtin_va_end(a)
static char* fmt(const char* format, ...) {
    Buf b = {};
    FORMAT(&b, format);
    return b.s ? b.s : dup("");
}
static void put_format(Buf* b, const char* format, ...) { FORMAT(b, format); }

/* String-keyed hash map */
static uint64_t hash_n(const char* s, size_t n, uint64_t h = 1469598103934665603ull) {
    for (size_t i = 0; i < n; ++i) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
    return h;
}
static uint64_t hash(const char* s, uint64_t h = 1469598103934665603ull) { return hash_n(s, len(s), h); }
template <class V> struct Map {
    char** keys;
    V* values;
    int n, cap;
    V* slot(const char* key, bool insert) {
        if (insert && (n + 1) * 2 > cap) {
            Map bigger = {(char**)alloc(sizeof(char*) * (size_t)(cap ? cap * 2 : 256)), nullptr, 0,
                          cap ? cap * 2 : 256};
            bigger.values = (V*)alloc(sizeof(V) * (size_t)bigger.cap);
            for (int i = 0; i < cap; ++i)
                if (keys[i]) *bigger.slot(keys[i], true) = values[i];
            *this = bigger;
        }
        if (!cap) return nullptr;
        for (uint64_t i = hash(key) & (uint64_t)(cap - 1);; i = (i + 1) & (uint64_t)(cap - 1)) {
            if (!keys[i]) {
                if (!insert) return nullptr;
                keys[i] = dup(key);
                ++n;
                return &values[i];
            }
            if (same(keys[i], key)) return &values[i];
        }
    }
    V get(const char* key) {
        V* p = slot(key, false);
        return p ? *p : V();
    }
    V& at(const char* key) { return *slot(key, true); }
};

/* The host: output, environment, files and processes */
#if defined(_WIN32)
/* RTL_USER_PROCESS_PARAMETERS at PEB+0x20: standard handles at +0x20, +0x28, +0x30, environment at +0x80 */
static const unsigned char* parameters() {
    return *(const unsigned char* const*)(__readgsqword(0x60) + 0x20);
}
static HANDLE standard_handle(int which) { return *(HANDLE const*)(parameters() + 0x20 + 8 * which); }
static void write_to(int which, const char* s, size_t n) {
    IO_STATUS_BLOCK io;
    NtWriteFile(standard_handle(which), nullptr, nullptr, nullptr, &io, (void*)s, (ULONG)n, nullptr, nullptr);
}
[[noreturn]] static void quit(int status) {
    for (;;) NtTerminateProcess((HANDLE)-1, status);
}
#else
static char** environment;
static void write_to(int which, const char* s, size_t n) { sys_write(which, s, n); }
[[noreturn]] static void quit(int status) { sys_exit_group(status); }
#endif
static void write_error(const char* s, size_t n) { write_to(2, s, n); }
static void say(const char* format, ...) {
    static Buf b;
    b.n = 0;
    FORMAT(&b, format);
    write_error(b.s, b.n);
}
[[noreturn]] static void die(const char* format, ...) {
    Buf b = {};
    b.put("build: ");
    FORMAT(&b, format);
    b.put('\n');
    write_error(b.s, b.n);
    quit(1);
}

#if defined(_WIN32)
/* UTF-8 to UTF-16, terminated, in one of three buffers (a command line has at most 32,767 characters) */
static wchar_t* wide(const char* s, int which = 0) {
    static wchar_t buffers[3][32768];
    ULONG bytes = 0;
    if (RtlUTF8ToUnicodeN(buffers[which], sizeof buffers[0] - 2, &bytes, s, (ULONG)len(s)) < 0)
        die("too long: %s", s);
    buffers[which][bytes / 2] = 0;
    return buffers[which];
}
static char* narrow(const wchar_t* w, size_t bytes) {
    ULONG n = 0;
    RtlUnicodeToUTF8N(nullptr, 0, &n, w, (ULONG)bytes);
    char* text = (char*)alloc(n + 1);
    RtlUnicodeToUTF8N(text, n, &n, w, (ULONG)bytes);
    return text;
}
/* The NT name of an absolute path ("\??\C:\dir\name") in buffer, 32,768 characters, without the . and ..
   and the final \ that the native calls do not take. */
static UNICODE_STRING nt_name(const char* path, wchar_t* buffer) {
    ULONG bytes = 0;
    buffer[0] = buffer[3] = '\\', buffer[1] = buffer[2] = '?';
    if (RtlUTF8ToUnicodeN(buffer + 4, 2 * 32760, &bytes, path, (ULONG)len(path)) < 0)
        die("too long: %s", path);
    wchar_t *out = buffer + 4, *end = out + bytes / 2;
    for (wchar_t* in = out, *segment; in < end; ++in) {
        for (segment = in; in < end && *in != '/' && *in != '\\';) ++in;
        if (in - segment == 2 && segment[0] == '.' && segment[1] == '.')
            while (out > buffer + 4 && *--out != '\\') {
            }
        else if (in > segment && (in - segment != 1 || segment[0] != '.')) {
            if (out > buffer + 4) *out++ = '\\';
            while (segment < in) *out++ = *segment++;
        }
    }
    USHORT n = (USHORT)(2 * (out - buffer));
    return {n, n, buffer};
}
static OBJECT_ATTRIBUTES object(UNICODE_STRING* name, ULONG attributes = OBJ_CASE_INSENSITIVE) {
    return {sizeof(OBJECT_ATTRIBUTES), nullptr, name, attributes, nullptr, nullptr};
}
/* The attributes of a path's NT name, made in a buffer of the main thread */
static OBJECT_ATTRIBUTES* object_of(const char* path, ULONG attributes = OBJ_CASE_INSENSITIVE) {
    static wchar_t buffer[32768];
    static UNICODE_STRING name;
    static OBJECT_ATTRIBUTES attributes_of;
    name = nt_name(path, buffer);
    attributes_of = object(&name, attributes);
    return &attributes_of;
}
static char* env(const char* name) {
    for (const wchar_t* e = *(const wchar_t* const*)(parameters() + 0x80); *e;) {
        const wchar_t* p = e;
        const char* n = name;
        while (*n && (*p | 32) == (*n | 32)) ++p, ++n;
        size_t k = 0;
        while (e[k]) ++k;
        if (!*n && *p == '=') return narrow(p + 1, 2 * (size_t)(e + k - p - 1));
        e += k + 1;
    }
    return nullptr;
}
/* Modification time in 100 ns units; 0 when missing. */
static int64_t file_time(const char* path, int64_t* size = nullptr) {
    NetworkOpenInformation info;
    if (NtQueryFullAttributesFile(object_of(path), &info) < 0) return 0;
    if (size) *size = info.end_of_file;
    return info.last_write;
}
static int64_t now_ms() {
    static LARGE_INTEGER frequency;
    if (!frequency.QuadPart) RtlQueryPerformanceFrequency(&frequency);
    LARGE_INTEGER t;
    RtlQueryPerformanceCounter(&t);
    return t.QuadPart * 1000 / frequency.QuadPart;
}
static HANDLE open_file(OBJECT_ATTRIBUTES* name, ACCESS_MASK access, ULONG disposition, ULONG options) {
    IO_STATUS_BLOCK io;
    HANDLE h;
    return NtCreateFile(&h, access | SYNCHRONIZE, name, &io, nullptr, FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disposition,
                        options | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0) < 0
               ? nullptr
               : h;
}
static void make_dir(const char* path) {
    if (HANDLE h = open_file(object_of(path), FILE_LIST_DIRECTORY, FILE_OPEN_IF, FILE_DIRECTORY_FILE))
        NtClose(h);
}
/* Deletes a file or an empty directory at once, with POSIX semantics as DeleteFileW (a name pending
   deletion would keep the next command from creating it): FileDispositionInformationEx (64). */
static void remove_file(const char* path) {
    if (HANDLE h = open_file(object_of(path), DELETE, FILE_OPEN, 0)) {
        IO_STATUS_BLOCK io;
        ULONG flags = 3;
        NtSetInformationFile(h, &io, &flags, sizeof flags, 64);
        NtClose(h);
    }
}
static void remove_dir(const char* path) { remove_file(path); }
/* Sets a file's modification time (FILE_BASIC_INFORMATION: a zero time stays as it is). */
static bool set_file_time(const char* path, int64_t time) {
    int64_t basic[5] = {0, 0, time, 0, 0};
    HANDLE h = open_file(object_of(path), 0x100 /* FILE_WRITE_ATTRIBUTES */, FILE_OPEN, 0);
    IO_STATUS_BLOCK io;
    bool ok = h && NtSetInformationFile(h, &io, basic, sizeof basic, 4 /* FileBasicInformation */) >= 0;
    if (h) NtClose(h);
    return ok;
}
/* A running image: Windows maps it so that no one opens it for writing. */
static bool in_use(const char* path) {
    HANDLE h = open_file(object_of(path), 2 /* FILE_WRITE_DATA */, FILE_OPEN, FILE_NON_DIRECTORY_FILE);
    if (h) NtClose(h);
    return !h && file_time(path);
}
static void pause_second() {
    LARGE_INTEGER second = {.QuadPart = -10000000};
    HANDLE self = (HANDLE)-1; /* the process: signaled only once it ends */
    NtWaitForMultipleObjects(1, &self, 0, FALSE, &second);
}
/* Calls each with the entries of a directory, but . and ..; buffer holds 64 KiB. */
template <class Each> static void read_directory(OBJECT_ATTRIBUTES* name, void* buffer, Each each) {
    HANDLE h = open_file(name, FILE_LIST_DIRECTORY, FILE_OPEN, FILE_DIRECTORY_FILE);
    IO_STATUS_BLOCK io;
    while (h && NtQueryDirectoryFile(h, nullptr, nullptr, nullptr, &io, buffer, 65536, 1, FALSE, nullptr,
                                     FALSE) >= 0)
        for (DirectoryEntry* e = (DirectoryEntry*)buffer;; e = (DirectoryEntry*)((char*)e + e->next)) {
            if (e->name[0] != '.' || (e->name_bytes != 2 && (e->name_bytes != 4 || e->name[1] != '.')))
                each(e);
            if (!e->next) break;
        }
    if (h) NtClose(h);
}
static void* directory_buffer() {
    static void* buffer;
    if (!buffer) buffer = alloc(65536);
    return buffer;
}
/* The names in a directory (not . and ..), subdirectories with a trailing /, and each one's time. */
static Words list_dir(const char* dir, Vec<int64_t>* times = nullptr) {
    Words names = {};
    read_directory(object_of(dir), directory_buffer(), [&](DirectoryEntry* e) {
        char* name = narrow(e->name, e->name_bytes);
        names.push(e->attributes & FILE_ATTRIBUTE_DIRECTORY ? fmt("%s/", name) : name);
        if (times) times->push(e->last_write);
    });
    return names;
}
/* A file's bytes, terminated, read sequentially with FILE_READ_DATA only; remove deletes it through the
   same handle (POSIX semantics, as remove_file). */
static char* read_file(const char* path, size_t* size = nullptr, Buf* into = nullptr, bool remove = false) {
    HANDLE f = open_file(object_of(path), 0x81 | (remove ? DELETE : 0), FILE_OPEN,
                         FILE_NON_DIRECTORY_FILE | 4 /* FILE_SEQUENTIAL_ONLY */);
    if (!f) return nullptr;
    IO_STATUS_BLOCK io;
    int64_t standard[3] = {}; /* FILE_STANDARD_INFORMATION: the allocation size, then the end of the file */
    NtQueryInformationFile(f, &io, standard, sizeof standard, 5);
    Buf local = {}, *b = into ? into : &local;
    b->n = 0;
    b->put("", 0);
    if (b->cap < (size_t)standard[1] + 1) {
        b->s = (char*)grow(b->s, b->cap, (size_t)standard[1] + 1);
        b->cap = (size_t)standard[1] + 1;
    }
    io.Information = 0;
    if (standard[1])
        NtReadFile(f, nullptr, nullptr, nullptr, &io, b->s, (ULONG)standard[1], nullptr, nullptr);
    ULONG flags = 3;
    IO_STATUS_BLOCK deleted;
    if (remove) NtSetInformationFile(f, &deleted, &flags, sizeof flags, 64);
    NtClose(f);
    b->s[b->n = io.Information] = 0;
    if (size) *size = b->n;
    return b->s;
}
static bool write_bytes(const char* path, const char* data, size_t n) {
    HANDLE f = open_file(object_of(path), GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE);
    IO_STATUS_BLOCK io = {};
    bool ok =
        f && NtWriteFile(f, nullptr, nullptr, nullptr, &io, (void*)data, (ULONG)n, nullptr, nullptr) >= 0 &&
        io.Information == n;
    return f && NtClose(f) >= 0 && ok;
}
static bool copy_file(const char* from, const char* to) {
    static Buf data;
    return read_file(from, nullptr, &data) && write_bytes(to, data.s, data.n);
}
static int processors() {
    /* Ninja's default count, capped at one per free GiB of commit past the first:
       SYSTEM_BASIC_INFORMATION's page size (+8) and CPUs (+56), SYSTEM_PERFORMANCE_INFORMATION's commit
       (+48) and limit (+52). */
    ULONG basic[16] = {}, performance[256] = {};
    NtQuerySystemInformation(SystemBasicInformation, basic, sizeof basic, nullptr);
    int64_t jobs = (basic[14] & 0xFF) + 2 > 32 ? 32 : (basic[14] & 0xFF) + 2;
    if (NtQuerySystemInformation(SystemPerformanceInformation, performance, sizeof performance, nullptr) <
        0)
        return (int)jobs;
    int64_t free = ((int64_t)performance[13] - performance[12]) * basic[2];
    int64_t by_memory = (free >> 30) - 1;
    return (int)(by_memory < jobs ? (by_memory < 1 ? 1 : by_memory) : jobs);
}
#else
static char* env(const char* name) {
    for (char** e = environment; *e; ++e)
        if (starts(*e, name) && (*e)[len(name)] == '=') return *e + len(name) + 1;
    return nullptr;
}
static int64_t file_time(const char* path, int64_t* size = nullptr) {
    Statx st;
    if (sys_statx(kAtCurrentDirectory, path, 0, kStatxMtime | kStatxSize, &st) < 0) return 0;
    if (size) *size = (int64_t)st.size;
    return st.modify.seconds * 1000000000 + st.modify.nanoseconds;
}
static int64_t now_ms() {
    TimeSpec t;
    sys_clock_gettime(kClockMonotonic, &t);
    return t.seconds * 1000 + t.nanoseconds / 1000000;
}
static void make_dir(const char* path) { sys_mkdir(path, 0777); }
static void remove_file(const char* path) { sys_unlink(path); }
static void remove_dir(const char* path) { sys_remove_directory(path); }
static bool set_file_time(const char* path, int64_t time) {
    TimeSpec times[2] = {{0, (1l << 30) - 2 /* UTIME_OMIT */}, {time / 1000000000, time % 1000000000}};
    return syscall4(kSysUtimensat, kAtCurrentDirectory, (long)path, (long)times, 0) >= 0;
}
static bool in_use(const char* path) { /* ETXTBSY: a running image */
    long fd = sys_open(path, kOpenWriteOnly);
    if (fd >= 0) sys_close((int)fd);
    return fd == -26;
}
static void pause_second() {
    TimeSpec second = {1, 0};
    sys_nanosleep(&second);
}
static Words list_dir(const char* dir, Vec<int64_t>* times = nullptr) {
    Words names = {};
    long fd = sys_open(dir, kOpenReadOnly | kOpenDirectory);
    char buffer[16384];
    for (long n; fd >= 0 && (n = sys_getdents((int)fd, buffer, sizeof buffer)) > 0;)
        for (long at = 0; at < n;) {
            Dirent64* d = (Dirent64*)(buffer + at);
            at += d->record_length;
            if (same(d->name, ".") || same(d->name, "..")) continue;
            char* full = fmt("%s/%s", dir, d->name);
            Statx st;
            bool directory =
                d->type == 4 ||
                (d->type == 0 && sys_statx(kAtCurrentDirectory, full, 0, kStatxType, &st) >= 0 &&
                 (st.mode & kModeTypeMask) == 0040000);
            names.push(directory ? fmt("%s/", d->name) : dup(d->name));
            if (times) times->push(file_time(full));
        }
    if (fd >= 0) sys_close((int)fd);
    return names;
}
static char* read_file(const char* path, size_t* size = nullptr, Buf* into = nullptr, bool remove = false) {
    long fd = sys_open(path, kOpenReadOnly);
    if (fd < 0) return nullptr;
    Buf local = {}, *b = into ? into : &local;
    b->n = 0;
    b->put("", 0);
    for (;;) {
        if (b->cap - b->n < 65537) {
            b->s = (char*)grow(b->s, b->cap, b->cap * 2 + 65537);
            b->cap = b->cap * 2 + 65537;
        }
        long got = sys_read((int)fd, b->s + b->n, b->cap - b->n - 1);
        if (got <= 0) break;
        b->n += (size_t)got;
    }
    sys_close((int)fd);
    if (remove) sys_unlink(path);
    b->s[b->n] = 0;
    if (size) *size = b->n;
    return b->s;
}
static bool write_bytes(const char* path, const char* data, size_t n) {
    long fd = sys_open(path, kOpenWriteOnly | kOpenCreate | kOpenTruncate, 0644);
    for (long done = 0; fd >= 0 && n; data += done, n -= (size_t)done)
        if ((done = sys_write((int)fd, data, n)) <= 0) break;
    if (fd >= 0) sys_close((int)fd);
    return fd >= 0 && !n;
}
/* A copy keeps the source's permissions: a copied program stays executable. */
static bool copy_file(const char* from, const char* to) {
    size_t n;
    Statx st;
    char* data = read_file(from, &n);
    return data && write_bytes(to, data, n) && sys_statx(kAtCurrentDirectory, from, 0, kStatxMode, &st) >= 0 &&
           sys_chmod(to, st.mode & 07777) >= 0;
}
static int processors() {
    uint64_t mask[16] = {};
    sys_sched_getaffinity(0, sizeof mask, mask);
    int n = 0;
    for (uint64_t m : mask) n += __builtin_popcountll(m);
    return n + 2;
}
#endif
static void make_dirs(const char* path) {
    char* p = dup(path);
    for (char* s = p + (p[0] && p[1] == ':' ? 3 : 1); *s; ++s)
        if (*s == '/') {
            *s = 0;
            make_dir(p);
            *s = '/';
        }
    make_dir(p);
}
static void make_parent(const char* path) {
    static Map<bool> made;
    char *dir = dup(path), *slash = find_last(dir, '/');
    if (!slash) return;
    *slash = 0;
    if (!made.get(dir)) make_dirs(dir);
    made.at(dir) = true;
}
/* Whether the file holds exactly these bytes */
static bool holds(const char* path, const char* data, size_t n) {
    static Buf old;
    size_t old_n, i = 0;
    if (!read_file(path, &old_n, &old) || old_n != n) return false;
    while (i < n && old.s[i] == data[i]) ++i;
    return i == n;
}
/* Writes the file only when its content differs, so that what depends on it is not rebuilt. */
static void write_file(const char* path, const char* data, size_t n) {
    if (holds(path, data, n)) return;
    make_parent(path);
    if (!write_bytes(path, data, n)) die("cannot write %s", path);
}
/* Removes the directory path; with keep, only its entries that keep rejects. */
static void remove_tree(const char* path, bool (*keep)(const char*) = nullptr) {
    for (char* name : list_dir(path)) {
        if (keep && keep(name)) continue;
        char* full = fmt("%s/%s", path, name);
        if (ends(name, "/")) full[len(full) - 1] = 0, remove_tree(full);
        else remove_file(full);
    }
    if (!keep) remove_dir(path);
}

/* A command line for the host (Windows: CommandLineToArgvW quoting). */
static void quote(Buf* b, const char* arg) {
#if defined(_WIN32)
    if (*arg && !find_any(arg, " \t\"")) return b->put(arg);
    bool spaces = find_any(arg, " \t") || !*arg;
    if (spaces) b->put('"');
    for (const char* p = arg;; ++p) {
        int slashes = 0;
        while (*p == '\\') ++p, ++slashes;
        if (!*p) {
            for (int i = 0; i < (spaces ? slashes * 2 : slashes); ++i) b->put('\\');
            break;
        }
        for (int i = 0; i < (*p == '"' ? slashes * 2 + 1 : slashes); ++i) b->put('\\');
        b->put(*p);
    }
    if (spaces) b->put('"');
#else
    if (*arg && !find_any(arg, " \t\"'\\$`;&|<>()*?")) return b->put(arg);
    b->put('\'');
    for (const char* p = arg; *p; ++p) *p == '\'' ? b->put("'\\''") : b->put(*p);
    b->put('\'');
#endif
}
static char* join_command(const Words& args, Buf* into = nullptr) {
    Buf local = {}, *b = into ? into : &local;
    b->n = 0;
    for (int i = 0; i < args.n; ++i) {
        if (i) b->put(' ');
        quote(b, args.v[i]);
    }
    return b->s ? b->s : dup("");
}

/* Child processes: each writes stdout and stderr into its own output, a file in TREE/out deleted when the
   tool closes it (Linux: a memfd). env (NAME=value words, NAME= drops NAME) changes the tool's environment
   for it. A path to an .exe goes as the image, which spares kernelbase its search. */
struct Worker;
struct Child {
#if defined(_WIN32)
    HANDLE process, output;
#else
    long pid, output;
#endif
    Worker* worker; /* the pool's worker that runs the command, or null (a process of its own) */
    Words* args;
    const char* cwd;
    char* output_path;
    Words* env;
    int64_t deadline; /* now_ms() when the child is stopped, or 0 */
    bool stopped;
};
/* Whether the NAME=value entry names the variable of change (NAME=...), case-insensitive on Windows */
template <class C> static bool changes(const C* entry, const char* change) {
    for (; *change != '='; ++entry, ++change)
#if defined(_WIN32)
        if ((*entry | 32) != (*change | 32)) return false;
#else
        if (*entry != *change) return false;
#endif
    return *entry == '=';
}
#if !defined(_WIN32)
/* What a child runs before the command: its directory, its output and the command's program (a name without
   / is searched in PATH). */
struct Spawn {
    char **args, **envp;
    const char *cwd, *path;
    int output, keep; /* keep: a descriptor the command keeps (a worker's socket), or -1 */
};
[[noreturn]] static void spawned(Spawn* s) {
    if ((s->cwd && sys_chdir(s->cwd) < 0) || sys_dup3(s->output, 1, 0) < 0 || sys_dup3(s->output, 2, 0) < 0 ||
        (s->keep >= 0 && sys_fcntl(s->keep, 2 /* F_SETFD */, 0) < 0))
        sys_exit_group(127);
    static char full[4096];
    char* name = s->args[0];
    size_t k = len(name);
    if (find_char(name, '/')) sys_execve(name, s->args, s->envp);
    else
        for (const char* p = s->path; p && *p; p += *p == ':') {
            size_t n = span_not(p, ":");
            if (n + k + 2 <= sizeof full) {
                memcpy(full, p, n), full[n] = '/', memcpy(full + n + 1, name, k + 1);
                sys_execve(full, s->args, s->envp);
            }
            p += n;
        }
    sys_exit_group(127);
}
/* Starts a child that shares the tool's memory until it runs the command (clone with CLONE_VM and
   CLONE_VFORK, on a stack of its own: the tool waits, and no page of the tool is copied); returns its pid,
   or a negative error. */
static long spawn(Spawn* s) {
    alignas(16) static char stack[65536];
    register long flags asm("rdi") = 0x4000 | 0x100 | 17; /* CLONE_VFORK | CLONE_VM | SIGCHLD */
    register char* top asm("rsi") = stack + sizeof stack;
    register long parent_tid asm("rdx") = 0, child_tid asm("r10") = 0, tls asm("r8") = 0;
    register void (*run)(Spawn*) asm("r12") = spawned;
    register Spawn* argument asm("r13") = s;
    long r = kSysClone;
    asm volatile("syscall\n\t"
                 "test %%rax, %%rax\n\t"
                 "jnz 1f\n\t"
                 "mov %%r13, %%rdi\n\t"
                 "call *%%r12\n\t"
                 "ud2\n"
                 "1:"
                 : "+a"(r)
                 : "r"(flags), "r"(top), "r"(parent_tid), "r"(child_tid), "r"(tls), "r"(run), "r"(argument)
                 : "rcx", "r11", "memory");
    return r;
}
#endif
/* The compile pool: a compile (clang[++][.exe] -c) runs in one of Zap's compile workers (clang -zap-worker,
   clang/tools/driver/driver.cpp), a process that runs one compile after another, which spares the process
   start-up of each. A worker serves one image, the command's own (the driver takes its paths from it, as in a
   process of its own); it gets the command's words, directory and environment changes and its output, runs it
   as a process of its own would, with the same output, and replies with the exit status (Slot). Windows: the
   job and the reply are in a section of the worker's, two events say that they are there; the workers live in
   a job object that ends them with the tool. Linux: the job goes over a socket with the output's descriptor
   attached, the reply comes back on it, and the tool's end closing ends the worker. A worker whose compile
   crashed or failed fatally ends, and the next compile starts another; one that holds more than pool_retained
   after its compile is ended. An image whose worker ends before it is ready (no worker mode: not Zap's clang) serves no more
   pool: the compile that waited for it and those after start processes of their own. A worker has no standard
   output: a job brings its own. MAICORD_POOL=0 turns the pool off. */
struct Slot { /* clang's ZapWorkerSlot, then (Windows) the text */
    uint32_t version, bytes, env_count, arg_count;
    uint64_t output;
    int32_t status;
    uint32_t sequence;
    uint64_t cycles, peak_commit;
    uint32_t replied, ready;
    uint64_t retained;
#if defined(_WIN32)
    char text[(1 << 20) - 64]; /* the directory, the changes and the words, each NUL-ended */
#endif
};
struct Worker {
    char* image;
#if defined(_WIN32)
    HANDLE process, request, done;
    Slot* slot;
#else
    long pid;
    int socket;
    bool ready;
#endif
    uint32_t sequence;
    bool busy;
};
static Vec<Worker*> workers;
static Words unpooled;
static int pool = -1, live_children, busy_workers;
/* The memory above which a worker ends after its compile: what it still holds then (commit; Linux: resident
   size, the image's code too), which follows the largest compile it ran, as the allocator keeps what that compile
   freed. In Zap's own build 41 of 1,578 compiles peak above 256 MB as processes of their own (MaiCord's: none),
   so a worker serves hundreds of compiles and holds at most about that much between them. */
#if defined(_WIN32)
static const uint64_t pool_retained = (uint64_t)256 << 20;
#else
static const uint64_t pool_retained = (uint64_t)320 << 20;
#endif
/* Whether a command goes to the pool, and its image: args[0] (Windows: with .exe when it has none). */
static char* pooled_image(Words& args) {
    if (pool < 0) {
        char* setting = env("MAICORD_POOL");
        pool = !setting || !same(setting, "0");
    }
    /* Windows: each busy worker takes two of NtWaitForMultipleObjects' 64 handles. */
    if (!pool || live_children + busy_workers + 2 > 64) return nullptr;
    const char* name = args.v[0];
    for (const char* p = name; *p; ++p)
        if (*p == '/' || *p == '\\') name = p + 1;
    if (!same(name, "clang") && !same(name, "clang++") && !same(name, "clang.exe") && !same(name, "clang++.exe"))
        return nullptr;
    bool compile = false;
    for (char* w : args) compile = compile || same(w, "-c");
    if (!compile || name == args.v[0]) return nullptr;
#if defined(_WIN32)
    char* image = ends(args.v[0], ".exe") ? args.v[0] : fmt("%s.exe", args.v[0]);
#else
    char* image = args.v[0];
#endif
    for (char* u : unpooled)
        if (same(u, image)) return nullptr;
    return image;
}
/* Takes a worker out of the pool; end: it is alive and must be ended (else it ends itself or has ended). */
static void retire(Worker* w, bool end) {
    for (int i = 0; i < workers.n; ++i)
        if (workers.v[i] == w) workers.v[i] = workers.v[--workers.n];
#if defined(_WIN32)
    if (end) NtTerminateProcess(w->process, 1);
    NtUnmapViewOfSection((HANDLE)-1, w->slot);
    NtClose(w->process), NtClose(w->request), NtClose(w->done);
#else
    if (end) syscall2(kSysKill, w->pid, 9);
    sys_close(w->socket);
#endif
}
/* A compile's reply: its status; its worker goes back to the pool, or ends. */
static void finish_pooled(Child* c, const Slot* reply, int* status) {
    Worker* w = c->worker;
    *status = reply->status;
    w->busy = false;
    --busy_workers;
    if (*status != 0 && *status != 1) retire(w, false); /* it ends: its state can't be trusted */
    else if (reply->retained > pool_retained) retire(w, true);
    c->worker = nullptr;
    --live_children;
}
#if defined(_WIN32)
static Worker* start_worker(char* image) {
    static HANDLE job;
    if (!job) { /* JOBOBJECT_EXTENDED_LIMIT_INFORMATION with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE */
        uint64_t limits[18] = {};
        ((ULONG*)limits)[4] = 0x2000;
        if (NtCreateJobObject(&job, 0x1F001F, nullptr) < 0 ||
            NtSetInformationJobObject(job, 9 /* JobObjectExtendedLimitInformation */, limits, sizeof limits) < 0)
            return nullptr;
    }
    /* Inherited by this worker alone, as a child's output */
    OBJECT_ATTRIBUTES inherit = object(nullptr, OBJ_INHERIT);
    HANDLE section = nullptr, request = nullptr, done = nullptr;
    LARGE_INTEGER size;
    size.QuadPart = sizeof(Slot);
    void* view = nullptr;
    SIZE_T view_size = 0;
    Worker* w = nullptr;
    if (NtCreateSection(&section, 0xF001F, &inherit, &size, PAGE_READWRITE, 0x8000000 /* SEC_COMMIT */,
                        nullptr) >= 0 &&
        NtMapViewOfSection(section, (HANDLE)-1, &view, 0, 0, nullptr, &view_size, 2 /* ViewUnmap */, 0,
                           PAGE_READWRITE) >= 0 &&
        NtCreateEvent(&request, 0x1F0003, &inherit, 1 /* SynchronizationEvent */, FALSE) >= 0 &&
        NtCreateEvent(&done, 0x1F0003, &inherit, 1, FALSE) >= 0) {
        static Buf line;
        Words args = {};
        args.push(image);
        args.push((char*)"-zap-worker");
        args.push(fmt("%llx:%llx:%llx", (unsigned long long)section,
                      (unsigned long long)request, (unsigned long long)done));
        char* dir = dup(image);
        for (char* p = dir + len(dir); p > dir && p[-1] != '/' && p[-1] != '\\';) *--p = 0;
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES; /* none: a clang without worker mode complains to no one */
        PROCESS_INFORMATION pi;
        if (CreateProcessW(wide(image, 2), wide(join_command(args, &line)), nullptr, nullptr, TRUE,
                           0x4 /* CREATE_SUSPENDED */, nullptr, *dir ? wide(dir, 1) : nullptr, &si, &pi)) {
            if (NtAssignProcessToJobObject(job, pi.hProcess) >= 0 && NtResumeThread(pi.hThread, nullptr) >= 0) {
                w = make<Worker>();
                *w = {image, pi.hProcess, request, done, (Slot*)view, 0, false};
                workers.push(w);
            } else NtTerminateProcess(pi.hProcess, 1), NtClose(pi.hProcess);
            NtClose(pi.hThread);
        }
    }
    BOOLEAN flags[2] = {};
    for (HANDLE h : {request, done})
        if (h) NtSetInformationObject(h, 4 /* ObjectHandleFlagInformation */, flags, sizeof flags);
    if (section) NtClose(section); /* the views keep it */
    if (!w) {
        if (view) NtUnmapViewOfSection((HANDLE)-1, view);
        if (request) NtClose(request);
        if (done) NtClose(done);
    }
    return w;
}
#else
/* The environment of a command: the tool's. A build command's glibc malloc asks for transparent huge pages
   unless GLIBC_TUNABLES is set: the client's LTO link takes 4% less time (44.3 s against 46.2 s) and writes the
   same bytes. The test cases keep the tool's environment. */
static char** command_environment() {
    static Words build = {};
    if (!build.n) {
        for (char** e = environment; *e; ++e) build.push(*e);
        if (!env("GLIBC_TUNABLES")) build.push((char*)"GLIBC_TUNABLES=glibc.malloc.hugetlb=1");
        build.push(nullptr);
    }
    return build.v;
}
static Worker* start_worker(char* image) {
    static int nothing = -1;
    if (nothing < 0 && (nothing = (int)sys_open("/dev/null", kOpenWriteOnly)) < 0) return nullptr;
    int sockets[2];
    if (syscall4(53 /* socketpair */, 1 /* AF_UNIX */, 1 /* SOCK_STREAM */ | 0x80000 /* SOCK_CLOEXEC */, 0,
                 (long)sockets) < 0)
        return nullptr;
    Words args = {};
    args.push(image);
    args.push((char*)"-zap-worker");
    args.push(fmt("%d", sockets[1]));
    args.push(nullptr);
    Spawn s = {args.v, command_environment(), nullptr, env("PATH"), nothing, sockets[1]};
    long pid = spawn(&s);
    sys_close(sockets[1]);
    if (pid <= 0) {
        sys_close(sockets[0]);
        return nullptr;
    }
    Worker* w = make<Worker>();
    *w = {image, pid, sockets[0], false, 0, false};
    workers.push(w);
    return w;
}
/* The descriptor the job's first byte carries (struct msghdr and a cmsghdr with SCM_RIGHTS) */
struct Part {
    const void* base;
    size_t bytes;
};
struct Message {
    void* name;
    uint32_t name_bytes;
    Part* parts;
    size_t part_count;
    void* control;
    size_t control_bytes;
    int flags;
};
struct Attached {
    size_t bytes;
    int level, type, fd, pad;
};
static bool send_job(int socket, const char* data, size_t n, int fd) {
    Part part = {data, n};
    Attached attached = {20 /* CMSG_LEN(sizeof(int)) */, 1 /* SOL_SOCKET */, 1 /* SCM_RIGHTS */, fd, 0};
    Message message = {nullptr, 0, &part, 1, &attached, sizeof attached, 0};
    long sent = syscall3(46 /* sendmsg */, socket, (long)&message, 0x4000 /* MSG_NOSIGNAL */);
    while (sent > 0 && (size_t)sent < n) {
        long more = sys_send(socket, data + sent, n - (size_t)sent, 0x4000);
        if (more <= 0) return false;
        sent += more;
    }
    return sent > 0;
}
static bool read_reply(int socket, Slot* reply) {
    for (size_t got = 0; got < sizeof *reply;) {
        long n = sys_read(socket, (char*)reply + got, sizeof *reply - got);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    return true;
}
static int exit_status(int st) { return (st & 0x7f) ? 128 + (st & 0x7f) : (st >> 8) & 0xff; }
#endif
/* Hands a compile to a free worker of its image (started when there is none); false when it can't. */
static bool start_pooled(Child* c, Words& args, const char* cwd, char* image) {
    Worker* w = nullptr;
    for (Worker* x : workers)
        if (!x->busy && same(x->image, image)) w = x;
    if (!w && !(w = start_worker(image))) return false;
#if defined(_WIN32)
    Slot* s = w->slot;
    char *text = s->text, *end = s->text + sizeof s->text;
#else
    static char job[1 << 20];
    Slot* s = (Slot*)job;
    char *text = job + sizeof(Slot), *end = job + sizeof job;
#endif
    char* at = text;
    auto put = [&](const char* word) {
        size_t k = len(word) + 1;
        if ((size_t)(end - at) < k) return false;
        memcpy(at, word, k);
        at += k;
        return true;
    };
    bool fits = true;
#if defined(_WIN32)
    if (cwd) fits = put(cwd);
    else { /* the tool's directory, RTL_USER_PROCESS_PARAMETERS.CurrentDirectory: "C:\dir\" */
        const UNICODE_STRING* current = (const UNICODE_STRING*)(parameters() + 0x38);
        char* dir = narrow(current->Buffer, current->Length);
        size_t k = len(dir);
        if (k > 3 && (dir[k - 1] == '\\' || dir[k - 1] == '/')) dir[k - 1] = 0;
        fits = put(dir);
    }
#else
    fits = put(cwd ? cwd : "."); /* the worker's directory is the tool's */
#endif
    s->env_count = c->env ? (uint32_t)c->env->n : 0;
    if (c->env)
        for (char* v : *c->env) fits = fits && put(v);
    s->arg_count = (uint32_t)args.n;
    for (char* v : args) fits = fits && put(v);
    if (!fits) return false;
#if defined(_WIN32)
    HANDLE remote = nullptr;
    c->output = open_file(object_of(c->output_path), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_OVERWRITE_IF,
                          FILE_NON_DIRECTORY_FILE | 0x1000 /* FILE_DELETE_ON_CLOSE */);
    if (!c->output ||
        NtDuplicateObject((HANDLE)-1, c->output, w->process, &remote, 0, 0, 2 /* DUPLICATE_SAME_ACCESS */) < 0) {
        if (c->output) NtClose(c->output);
        return false;
    }
    s->output = (uint64_t)remote;
#else
    if ((c->output = sys_memfd_create("output", kMemfdCloseOnExec)) < 0) return false;
    s->output = 0;
#endif
    s->version = 1;
    s->bytes = (uint32_t)(at - text);
    s->sequence = ++w->sequence;
#if defined(_WIN32)
    NtSetEvent(w->request, nullptr);
#else
    if (!send_job(w->socket, job, (size_t)(at - job), (int)c->output)) {
        sys_close((int)c->output);
        retire(w, true);
        return false;
    }
#endif
    w->busy = true;
    ++busy_workers;
    c->worker = w, c->args = &args, c->cwd = cwd;
    return true;
}
static bool start_child(Child* c, Words& args, const char* cwd) {
    if (char* image = pooled_image(args))
        if (start_pooled(c, args, cwd, image)) return ++live_children, true;
#if defined(_WIN32)
    static Buf line;
    wchar_t* block = nullptr;
    if (c->env) { /* the tool's block without the variables env changes, then env's values */
        const wchar_t *parent = *(const wchar_t* const*)(parameters() + 0x80), *e = parent;
        size_t n = 2;
        while (e[n - 2] || e[n - 1]) ++n;
        for (char* v : *c->env) n += len(v) + 1;
        wchar_t* out = block = (wchar_t*)alloc(2 * n);
        for (size_t k; *e; e += k + 1) {
            bool changed = false;
            for (k = 0; e[k]; ++k) {
            }
            for (char* v : *c->env) changed = changed || changes(e, v);
            if (!changed) memcpy(out, e, 2 * (k + 1)), out += k + 1;
        }
        for (char* v : *c->env) {
            ULONG bytes = 0;
            if (ends(v, "=")) continue;
            RtlUTF8ToUnicodeN(out, (ULONG)(2 * len(v)), &bytes, v, (ULONG)len(v));
            out += bytes / 2;
            *out++ = 0;
        }
        *out = 0;
    }
    /* Inherited by this child alone: the tool's copy stops being inheritable once the child has started. */
    HANDLE output = c->output = open_file(object_of(c->output_path, OBJ_CASE_INSENSITIVE | OBJ_INHERIT),
                                          GENERIC_READ | GENERIC_WRITE | DELETE, FILE_OVERWRITE_IF,
                                          FILE_NON_DIRECTORY_FILE | 0x1000 /* FILE_DELETE_ON_CLOSE */);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = standard_handle(0);
    si.hStdOutput = si.hStdError = output;
    PROCESS_INFORMATION pi;
    wchar_t* image = find_any(args.v[0], "/\\") && ends(args.v[0], ".exe") ? wide(args.v[0], 2) : nullptr;
    BOOL ok = output && CreateProcessW(image, wide(join_command(args, &line)), nullptr, nullptr, TRUE,
                                       block ? 0x400 /* CREATE_UNICODE_ENVIRONMENT */ : 0, block,
                                       cwd ? wide(cwd, 1) : nullptr, &si, &pi);
    BOOLEAN flags[2] = {}; /* OBJECT_HANDLE_FLAG_INFORMATION: neither inherit nor protect from close */
    if (output) NtSetInformationObject(output, 4 /* ObjectHandleFlagInformation */, flags, sizeof flags);
    if (!ok) return false;
    NtClose(pi.hThread);
    c->process = pi.hProcess;
    ++live_children;
    return true;
#else
    args.push(nullptr);
    --args.n;
    char** envp = command_environment();
    if (c->env) {
        Words list = {};
        for (char** e = environment; *e; ++e) {
            bool changed = false;
            for (char* v : *c->env) changed = changed || changes(*e, v);
            if (!changed) list.push(*e);
        }
        for (char* v : *c->env)
            if (!ends(v, "=")) list.push(v);
        list.push(nullptr);
        envp = list.v;
    }
    c->output = sys_memfd_create("output", kMemfdCloseOnExec);
    Spawn s = {args.v, envp, cwd, env("PATH"), (int)c->output, -1};
    if (c->output < 0 || (c->pid = spawn(&s)) <= 0) return false;
    ++live_children;
    return true;
#endif
}
static void stop_child(Child* c) {
    c->stopped = true;
#if defined(_WIN32)
    NtTerminateProcess(c->worker ? c->worker->process : c->process, 1);
#else
    syscall2(kSysKill, c->worker ? c->worker->pid : c->pid, 9);
#endif
}
/* Waits for any of the n children, those with a deadline stopped at it; returns its index and stores its
   exit status. */
static int wait_child(Child* children, int n, int* status) {
    for (;;) {
        int64_t now = now_ms(), wait = -1;
        for (int i = 0; i < n; ++i)
            if (children[i].deadline && !children[i].stopped) {
                if (children[i].deadline <= now) stop_child(&children[i]);
                else if (wait < 0 || children[i].deadline - now < wait) wait = children[i].deadline - now;
            }
#if defined(_WIN32)
        HANDLE handles[64]; /* a pooled child's worker's reply event, then its process */
        int owner[64];
        ULONG m = 0;
        for (int i = 0; i < n; ++i) {
            if (Worker* w = children[i].worker) owner[m] = i, handles[m++] = w->done;
            owner[m] = i, handles[m++] = children[i].worker ? children[i].worker->process : children[i].process;
        }
        LARGE_INTEGER timeout;
        timeout.QuadPart = -wait * 10000;
        int k = NtWaitForMultipleObjects(m, handles, 1 /* WaitAny */, FALSE, wait < 0 ? nullptr : &timeout);
        if (k == 0x102) continue; /* STATUS_TIMEOUT */
        int i = owner[k];
        Worker* w = children[i].worker;
        if (w && handles[k] == w->done) {
            if (w->slot->replied != w->sequence) continue; /* the worker's ready signal */
            finish_pooled(&children[i], w->slot, status);
            return i;
        }
        int64_t basic[6] =
            {}; /* PROCESS_BASIC_INFORMATION, whose first field (phnt's ExitStatus) is the exit code */
        NtQueryInformationProcess(handles[k], ProcessBasicInformation, basic, sizeof basic, nullptr);
        *status = (int)basic[0];
        if (w) { /* the worker ended during the compile */
            bool ready = w->slot->ready;
            --busy_workers;
            retire(w, false);
            children[i].worker = nullptr;
            if (!ready && !children[i].stopped) { /* no worker mode: the compile and the image's next ones
                                                     start processes of their own */
                unpooled.push(w->image);
                NtClose(children[i].output);
                --live_children;
                if (!start_child(&children[i], *children[i].args, children[i].cwd))
                    die("cannot start %s", children[i].args->v[0]);
                continue;
            }
        } else NtClose(children[i].process);
        --live_children;
        return i;
#else
        /* Children of the tool that ended while it waited for others (a post-step waits for its own): pid
           and status */
        static Vec<int64_t> ended;
        for (int k = 0; k < ended.n; k += 2)
            for (int i = 0; i < n; ++i)
                if (!children[i].worker && children[i].pid == ended.v[k]) {
                    *status = (int)ended.v[k + 1];
                    ended.v[k] = ended.v[ended.n - 2], ended.v[k + 1] = ended.v[ended.n - 1], ended.n -= 2;
                    --live_children;
                    return i;
                }
        if (busy_workers) { /* a reply or a worker's end (its socket), or a child's end (a pidfd each) */
            PollFd fds[64];
            int owner[64];
            uint32_t m = 0;
            bool every = true;
            for (int i = 0; i < n; ++i) {
                int fd = children[i].worker ? children[i].worker->socket
                                            : (int)syscall2(434 /* pidfd_open */, children[i].pid, 0);
                every = every && fd >= 0;
                owner[m] = i, fds[m++] = {fd, kPollIn, 0};
            }
            int64_t limit = !every && (wait < 0 || wait > 5) ? 5 : wait; /* no pidfd: look again within 5 ms */
            TimeSpec pause = {limit / 1000, limit % 1000 * 1000000};
            sys_ppoll(fds, m, limit < 0 ? nullptr : &pause);
            for (uint32_t k = 0; k < m; ++k)
                if (!children[owner[k]].worker && fds[k].fd >= 0) sys_close(fds[k].fd);
            for (uint32_t k = 0; k < m; ++k) {
                int i = owner[k];
                Worker* w = children[i].worker;
                if (!w || !fds[k].revents) continue;
                Slot reply;
                if (read_reply(w->socket, &reply)) {
                    if (reply.replied != w->sequence) { /* the worker's ready message */
                        w->ready = true;
                        continue;
                    }
                    finish_pooled(&children[i], &reply, status);
                    return i;
                }
                /* the worker ended during the compile */
                *status = -1;
                for (int e = 0; e < ended.n && *status < 0; e += 2)
                    if (ended.v[e] == w->pid) {
                        *status = (int)ended.v[e + 1];
                        ended.v[e] = ended.v[ended.n - 2], ended.v[e + 1] = ended.v[ended.n - 1], ended.n -= 2;
                    }
                if (*status < 0) {
                    int st = 0;
                    syscall4(kSysWait4, w->pid, (long)&st, 0, 0);
                    *status = exit_status(st);
                }
                --busy_workers;
                retire(w, false);
                children[i].worker = nullptr;
                --live_children;
                if (w->ready || children[i].stopped) return i;
                /* no worker mode: the compile and the image's next ones start processes of their own */
                unpooled.push(w->image);
                sys_close((int)children[i].output);
                if (!start_child(&children[i], *children[i].args, children[i].cwd))
                    die("cannot start %s", children[i].args->v[0]);
                break;
            }
            for (int st = 0;;) { /* children that ended */
                long pid = syscall4(kSysWait4, -1, (long)&st, 1 /* WNOHANG */, 0);
                if (pid <= 0) break;
                ended.push(pid);
                ended.push(exit_status(st));
            }
            continue;
        }
        int st = 0;
        long pid = syscall4(kSysWait4, -1, (long)&st, wait < 0 ? 0 : 1 /* WNOHANG */, 0);
        if (pid < 0) die("no child to wait for");
        if (!pid) { /* a deadline is near: look again within 5 ms */
            TimeSpec pause = {0, (wait < 5 ? wait : 5) * 1000000};
            sys_nanosleep(&pause);
            continue;
        }
        ended.push(pid);
        ended.push(exit_status(st));
#endif
    }
}
/* The output of an ended child, into out (emptied first); closing it deletes it. */
static void read_output(Child* c, Buf* out) {
    out->n = 0;
    out->put("", 0);
    for (uint64_t at = 0;; at = out->n) {
        if (out->cap - out->n < 65537) {
            out->s = (char*)grow(out->s, out->cap, out->cap * 2 + 65537);
            out->cap = out->cap * 2 + 65537;
        }
#if defined(_WIN32)
        IO_STATUS_BLOCK io = {};
        LARGE_INTEGER offset;
        offset.QuadPart = (int64_t)at;
        if (NtReadFile(c->output, nullptr, nullptr, nullptr, &io, out->s + at, (ULONG)(out->cap - at - 1),
                       &offset, nullptr) < 0 ||
            !io.Information)
            break;
        out->n += io.Information;
#else
        long got = sys_pread((int)c->output, out->s + at, out->cap - at - 1, at);
        if (got <= 0) break;
        out->n += (size_t)got;
#endif
    }
    out->s[out->n] = 0;
#if defined(_WIN32)
    NtClose(c->output);
#else
    sys_close((int)c->output);
#endif
}

/* Glob patterns: * (any run, / too) and ?; {a,b} (nested) is expanded first into one pattern per
 * alternative. Path-wise (a target's EXCLUDE), * stays inside one path component and ** crosses /. */
static bool glob_match(const char* p, const char* s, bool path = false) {
    for (; *p; ++p, ++s) {
        if (*p == '*') {
            bool any = !path || p[1] == '*';
            p += p[1] == '*';
            for (const char* t = s;; ++t) {
                if (glob_match(p + 1, t, path)) return true;
                if (!*t || (!any && *t == '/')) return false;
            }
        }
        if (!*s || (*p != '?' && *p != *s)) return false;
    }
    return !*s;
}
static void expand_braces(Words* out, char* p) {
    char *open = find_char(p, '{'), *close = open;
    if (!open) return out->push(p);
    for (int depth = 0; *close; ++close)
        if ((depth += *close == '{' ? 1 : *close == '}' ? -1 : 0) == 0) break;
    for (char* alt = open + 1; alt <= close;) {
        char* end = alt;
        for (int depth = 0; end < close && (depth || *end != ','); ++end)
            depth += *end == '{' ? 1 : *end == '}' ? -1 : 0;
        expand_braces(out, fmt("%.*s%.*s%s", (int)(open - p), p, (int)(end - alt), alt, close + 1));
        alt = end + 1;
    }
}
static bool glob_any(const Words& patterns, const char* s, bool path = false) {
    for (char* p : patterns)
        if (glob_match(p, s, path)) return true;
    return false;
}
template <class T, class Less> static void sort(T* v, int n, Less less) {
    for (int i = 1; i < n; ++i) {
        T x = v[i];
        int j = i;
        for (; j > 0 && less(x, v[j - 1]); --j) v[j] = v[j - 1];
        v[j] = x;
    }
}
static bool before(char* a, char* b) { return compare(a, b) < 0; }

/* The model */

enum { CXX, C, RC, ASM, HEADER, OTHER };
struct Source {
    char* path; /* as the rules name it: relative to the source directory, or absolute */
    Words flags, defines, depends;
    int mark;             /* the options statement that saw it last */
    struct Target* owner; /* the first target of the client's build that compiles it */
};
enum { LIBRARY, OBJECTS, PROGRAM, IMPORT };
enum { SDK = 1, TEST = 2 }; /* a target's traits, which the sdk and test tags read */
struct Edge;
struct Target {
    char* name;
    int kind, win32, shared, bare, crt, traits, bundle, planned;
    Vec<Source*> sources;
    Words libs, includes, depends, flags, defines, link, link_objects, resource;
    Vec<Words*> posts;
    char *entry, *std, *def, *output;
    Words entries;                      /* a bundle's: the entries of its test cases */
    Words objects;                      /* the object paths, in source order */
    Words includes_of[2], arguments[2]; /* for CXX and C: the -I options; the standard, the target's options
                           and the contract's */
    Edge* edge;                         /* the archive or link edge */
};
struct Node {
    char* path;
    uint64_t name; /* the hash of the path, once a stamp needs it */
    int64_t time;
    bool stated, fresh; /* fresh: written by this run, so not as its directory was listed */
    int id;             /* its number in the state file being written */
    int uses; /* without -KeepIntermediates, a scratch output: the needed commands that still read it */
    Edge* producer;
    struct Record* record;
    Vec<Edge*> consumers;
};
/* A test case (the test statement): its command, timeout, SKIP status, lock, labels and environment. */
struct Test {
    char *name, *target, *lock, *profile, *disabled, *pass;
    Words command, env, labels, depends;
    int timeout, skip, client;
};
struct Edge {
    Vec<Node*> inputs, order, outputs;
    Words args;        /* the command */
    Vec<Words*> posts; /* commands run after it in the same step */
    char *rsp, *rsp_content, *depfile, *cwd, *label;
    char* tool; /* a generator's TOOL: the program target whose image its command runs */
    Test* test;
    uint64_t hash;
    int64_t weight, duration, work; /* work: the compile time behind it */
    int64_t old_time;               /* a compile's object before it ran again, and its hash */
    uint64_t old_hash;
    int pending, needed, compile, heavy;
    bool scratch, /* without -KeepIntermediates its outputs (an object, a PCH, an archive, a test image) go
                     once read */
        replace;  /* its command adds to its output (llvm-ar qc), which goes first */
};

static struct {
    char *source, *tree, *out, *llvm, *system, *rules, *dump, *shard, *capture, *client, *cases, *tool,
        *pin, *msvc;
    int keep, jobs, verbose, times, test, deadline, scale, skip_client, client_wait;
    Words options, test_names, exclude_names, skip_labels;
} config;
static Vec<Test*> tests;
static Map<Words*> variables;
static Map<Target*> targets;
static Map<Source*> sources;
static Map<Node*> nodes;
static Vec<Edge*> edges;
static Words contract_flags, contract_includes, contract_link, contract_defines;

static Node* node(const char* path) {
    Node*& n = nodes.at(path);
    if (!n) {
        n = make<Node>();
        n->path = dup(path);
    }
    return n;
}
/* The modification time of a file (0 when missing), from one listing of its directory: a query costs about
   as much as a listing, so the run first lists the build's directories at once, on several threads. */
#if defined(_WIN32)
struct Listing {
    UNICODE_STRING name; /* the directory's NT name */
    uint64_t* entries;   /* for each entry, the hash of its lowercase name, then its time */
    int count;
    bool filled;
};
static Map<Listing*> listed; /* lowercase directory, with its final / */
static Vec<Listing*> listings;
static volatile long next_listing;
static char* lowercase(char* s) {
    for (char* p = s; *p; ++p) *p = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
    return s;
}
/* Lists a directory into an arena: the tool's, or a listing thread's own. */
static void fill(Listing* l, Arena* arena, void* buffer) {
    OBJECT_ATTRIBUTES name = object(&l->name);
    l->entries = (uint64_t*)arena->take(0);
    read_directory(&name, buffer, [&](DirectoryEntry* e) {
        uint64_t* entry = (uint64_t*)arena->take(16);
        char text[MAX_PATH * 3];
        ULONG n = 0;
        RtlUnicodeToUTF8N(text, sizeof text - 1, &n, e->name, e->name_bytes);
        text[n] = 0;
        entry[0] = hash(lowercase(text));
        entry[1] = (uint64_t)e->last_write;
        ++l->count;
    });
    l->filled = true;
}
static NTSTATUS NTAPI list_worker(void*) {
    Arena own = {};
    void* buffer = own.take(65536);
    for (long i; (i = InterlockedIncrement(&next_listing) - 1) < listings.n;)
        if (!listings.v[i]->filled) fill(listings.v[i], &own, buffer);
    RtlExitUserThread(0);
}
/* The listing of the directory of path; *name is the name after the / in lower (path in lowercase). */
static Listing* listing_of(const char* path, char* lower, char** name) {
    char* slash = find_last(lower, '/');
    char saved = slash[1];
    slash[1] = 0;
    Listing*& l = listed.at(lower);
    slash[1] = saved;
    *name = slash + 1;
    if (!l) {
        l = make<Listing>();
        char* dir = dup_n(path, (size_t)(slash - lower));
        l->name = nt_name(dir, (wchar_t*)alloc(2 * (len(dir) + 8)));
        listings.push(l);
    }
    return l;
}
static void list_directories() {
    char* name;
    for (int i = 0; i < nodes.cap; ++i)
        if (nodes.keys[i] && find_char(nodes.keys[i], '/'))
            listing_of(nodes.keys[i], lowercase(dup(nodes.keys[i])), &name);
    HANDLE threads[16];
    int count = config.jobs < 16 ? config.jobs : 16;
    for (int i = 0; i < count; ++i)
        RtlCreateUserThread((HANDLE)-1, nullptr, FALSE, 0, 0, 0, list_worker, nullptr, &threads[i],
                            nullptr);
    NtWaitForMultipleObjects((ULONG)count, threads, 0 /* WaitAll */, FALSE, nullptr);
    for (int i = 0; i < count; ++i) NtClose(threads[i]);
}
static int64_t input_time(const char* path) {
    char *lower = lowercase(dup(path)), *name;
    if (!find_char(lower, '/')) return file_time(path);
    Listing* l = listing_of(path, lower, &name);
    if (!l->filled) fill(l, &memory, directory_buffer());
    uint64_t h = hash(name);
    for (int i = 0; i < l->count; ++i)
        if (l->entries[2 * i] == h) return (int64_t)l->entries[2 * i + 1];
    return 0;
}
/* A command wrote into the directory of path, maybe files it does not name (tablegen's split sections, which
   an output includes): the next query there lists the directory again. */
static void relist(const char* path) {
    if (!find_char(path, '/')) return;
    char *lower = lowercase(dup(path)), *name;
    Listing* l = listing_of(path, lower, &name);
    l->filled = false;
    l->count = 0;
}
#else
static void list_directories() {}
static int64_t input_time(const char* path) { return file_time(path); }
static void relist(const char*) {}
#endif
static int64_t node_time(Node* n) {
    if (!n->stated) {
        n->time = n->fresh ? file_time(n->path) : input_time(n->path);
        n->stated = true;
    }
    return n->time;
}
static Edge* new_edge() {
    Edge* e = make<Edge>();
    edges.push(e);
    return e;
}
static void add_output(Edge* e, const char* path) {
    Node* n = node(path);
    if (n->producer && n->producer != e) die("two commands write %s", path);
    n->producer = e;
    e->outputs.push(n);
}

/* Rules: tokens, tags and variables */

struct Statement {
    Words tokens;
    char* file;
    int line;
};
static Vec<Statement*> statements;

static bool tag_active(const char* word, int lang, int traits) {
    if (word[0] == '!') return !tag_active(word + 1, lang, traits);
    if (same(word, config.system)) return true;
    if (same(word, "c")) return lang == C;
    if (same(word, "cxx")) return lang == CXX;
    if (same(word, "sdk")) return traits & SDK;
    if (same(word, "nosdk")) return !(traits & SDK);
    if (same(word, "test")) return traits & TEST;
    for (char* o : config.options)
        if (same(o, word)) return true;
    return false;
}
/* The end of the tag groups at the start of t: lowercase words (! negates one) separated by commas, ending
   in ':'. "c:/" or "c:\" is a drive, not the C language tag, and "mc::" a C++ scope. */
static char* skip_tags(char* t) {
    for (;;) {
        char* p = t;
        while ((*p >= 'a' && *p <= 'z') || *p == ',' || *p == '!' || *p == '_') ++p;
        if (p == t || *p != ':' || p[1] == ':' || (p == t + 1 && (p[1] == '/' || p[1] == '\\'))) return t;
        t = p + 1;
    }
}
/* The token without its tag groups when every group has an active tag, else null. Language, SDK and test
   tags stay on the token while lang < 0 (not known yet). */
static char* untag(char* token, int lang, int traits) {
    char* t = token;
    for (char* p = skip_tags(t); t < p;) {
        char* colon = find_char(t, ':');
        bool active = false, deferred = false;
        for (char* w = t; w < colon;) {
            char* end = w;
            while (end < colon && *end != ',') ++end;
            char* word = dup_n(w + (*w == '!'), (size_t)(end - w - (*w == '!')));
            if (lang < 0 && (same(word, "c") || same(word, "cxx") || same(word, "sdk") ||
                             same(word, "nosdk") || same(word, "test")))
                deferred = true;
            else if (tag_active(dup_n(w, (size_t)(end - w)), lang, traits)) active = true;
            w = end + 1;
        }
        if (deferred) return t;
        if (!active) return nullptr;
        t = colon + 1;
    }
    return t;
}
static Words* variable(const char* name) {
    Words* v = variables.get(name);
    if (!v) die("unknown variable ${%s}", name);
    return v;
}
static void set_word(const char* name, const char* value) {
    Words* l = make<Words>();
    if (value) l->push(dup(value));
    variables.at(name) = l;
}
/* Appends text to b with each ${name} replaced by the variable's words, joined by blanks. */
static void substitute(Buf* b, const char* p, const char* end) {
    while (p < end) {
        if (p[0] == '$' && p[1] == '{') {
            char* close = find_char(p, '}');
            if (!close) die("unclosed ${ in %s", p);
            Words* v = variable(dup_n(p + 2, (size_t)(close - p - 2)));
            for (int i = 0; i < v->n; ++i) {
                if (i) b->put(' ');
                b->put(v->v[i]);
            }
            p = close + 1;
        } else b->put(*p++);
    }
}
/* Expands one token into out: tags first, then ${name}. A token ending in ${name} splices the list: one
   word for each item, behind the token's text before it (tags still deferred go first). */
static void expand(Words* out, char* token, int lang, int traits) {
    char* tags = untag(token, lang, traits);
    if (!tags) return;
    char *t = skip_tags(tags), *last = nullptr;
    size_t n = len(t);
    for (char* p = find(t, "${"); p; p = find(p + 2, "${")) last = p;
    Buf b = {};
    b.put(tags, (size_t)(t - tags));
    if (last && find_char(last, '}') == t + n - 1) {
        size_t kept = b.n;
        substitute(&b, t, last);
        Words* v = variable(dup_n(last + 2, (size_t)(t + n - 1 - last - 2)));
        for (char* word : *v) {
            char* item = untag(word, -1, 0);
            if (!item) continue;
            char* text = skip_tags(item);
            expand(
                out,
                fmt("%.*s%.*s%s%s", (int)kept, b.s, (int)(text - item), item, b.s ? b.s + kept : "", text),
                lang, traits);
        }
        return;
    }
    substitute(&b, t, t + n);
    out->push(b.s ? b.s : dup(""));
}
static Words expand_all(const Words& tokens, int first, int lang, int traits) {
    Words out = {};
    for (int i = first; i < tokens.n; ++i) expand(&out, tokens.v[i], lang, traits);
    return out;
}

static void read_rules(const char* path) {
    char* text = read_file(path);
    if (!text) die("cannot read %s", path);
    Statement* current = nullptr;
    int number = 0;
    for (char* line = text; line && *line;) {
        char* next = find_char(line, '\n');
        if (next) *next++ = 0;
        ++number;
        size_t n = len(line);
        if (n && line[n - 1] == '\r') line[--n] = 0;
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p && *p != '#') {
            if (p == line) {
                current = make<Statement>();
                current->file = dup(path);
                current->line = number;
                statements.push(current);
            } else if (!current) die("%s:%d: continuation without a statement", path, number);
            while (*p) {
                Buf token = {};
                for (int quoted = 0; *p && (quoted || (*p != ' ' && *p != '\t')); ++p) {
                    if (*p == '"' && (p == line || p[-1] != '\\')) quoted = !quoted;
                    else if (*p == '\\' && p[1] == '"') token.put(*++p);
                    else token.put(*p);
                }
                current->tokens.push(token.s ? token.s : dup(""));
                while (*p == ' ' || *p == '\t') ++p;
            }
        }
        line = next;
    }
}

static Source* source(const char* path) {
    Source*& s = sources.at(path);
    if (!s) {
        s = make<Source>();
        s->path = dup(path);
    }
    return s;
}
static int kind_of(const char* path) {
    if (ends(path, ".cpp")) return CXX;
    if (ends(path, ".c")) return C;
    if (ends(path, ".rc")) return RC;
    if (ends(path, ".asm") || ends(path, ".S")) return ASM;
    if (ends(path, ".hpp") || ends(path, ".h") || ends(path, ".inc")) return HEADER;
    return OTHER;
}
static char* absolute(const char* path) {
    if (path[0] == '/' || (path[0] && path[1] == ':')) return (char*)path;
    return fmt("%s/%s", config.source, path);
}
static void walk(const char* dir, Words* out);
/* Expands a pattern with * in its last component into the matching names, sorted; ** also in subfolders */
static void add_sources(Vec<Source*>* out, const char* pattern, const Words* exclude = nullptr) {
    char* slash = find_last(pattern, '/');
    if (!find_char(slash ? slash : pattern, '*')) return out->push(source(pattern));
    char* dir = dup_n(pattern, slash ? (size_t)(slash - pattern) : 0);
    Words names = {};
    if (find(slash ? slash : pattern, "**")) {
        char* root = fmt("%s/", absolute(dir));
        walk(root, &names);
        for (char*& name : names) name += len(root);
    } else names = list_dir(absolute(dir));
    sort(names.v, names.n, before);
    for (char* name : names)
        if (char* path = fmt("%s/%s", dir, name); !ends(name, "/") &&
                                                  glob_match(slash ? slash + 1 : pattern, name) &&
                                                  !(exclude && glob_any(*exclude, path, true)))
            out->push(source(path));
}

/* A list of sources or source patterns: a word ending in / is the directory of the relative words after it,
   and a name without an extension or a wildcard is a .cpp file. */
static Words source_words(const Words& words) {
    Words out = {};
    char* dir = nullptr;
    for (char* w : words) {
        if (ends(w, "/")) {
            dir = w;
            continue;
        }
        char* path = dir && w[0] != '*' && w[0] != '/' && w[1] != ':' ? fmt("%s%s", dir, w) : w;
        char* name = find_last(path, '/');
        out.push(find_any(name ? name : path, ".*{") ? path : fmt("%s.cpp", path));
    }
    return out;
}
/* Splits a statement's words at the keywords: the words before the first keyword go to part[0]. */
static const char* const keywords[] = {"",     "LIBS",   "INCLUDES", "DEPENDS", "FLAGS",   "DEFINES",
                                       "LINK", "ENTRY",  "STD",      "TARGETS", "FILES",   "EXCLUDE",
                                       "IF",   "UNLESS", "FROM",     "RUN",     "DEPFILE", "TO",
                                       "POST", "DEF",    "OUTPUT",   "OBJECTS", "TOOL",    "RESOURCE"};
enum {
    kHead,
    kLibs,
    kIncludes,
    kDepends,
    kFlags,
    kDefines,
    kLink,
    kEntry,
    kStd,
    kTargets,
    kFiles,
    kExclude,
    kIf,
    kUnless,
    kFrom,
    kRun,
    kDepfile,
    kTo,
    kPost,
    kDef,
    kOutput,
    kObjects,
    kTool,
    kResource,
    kKeywords
};
struct Parts {
    Words part[kKeywords];
    char* first(int k) { return part[k].n ? part[k].v[0] : nullptr; }
};
static Parts split(const Words& words) {
    Parts p = {};
    int k = kHead;
    for (char* w : words) {
        int kw = kKeywords;
        while (--kw > 0 && !same(w, keywords[kw])) {
        }
        if (kw && k != kRun) k = kw;
        else p.part[k].push(w);
    }
    return p;
}

static Target* target(const char* name) {
    Target* t = targets.get(name);
    if (!t) die("unknown target %s", name);
    return t;
}
/* A program marked TEST links the test twins of its libraries. */
static Target* define_target(int kind, const Words& words) {
    Target* t = make<Target>();
    t->kind = kind;
    t->name = words.v[0];
    Words rest = {};
    for (int i = 1; i < words.n; ++i) {
        char* w = words.v[i];
        if (same(w, "WIN32")) t->win32 = 1;
        else if (same(w, "SHARED")) t->shared = 1;
        else if (same(w, "BARE")) t->bare = 1; /* without the compile contract's options */
        else if (same(w, "CRT")) t->crt = 1; /* Windows: the C runtime's entry; LINK names the subsystem */
        else if (same(w, "SDK")) t->traits |= SDK;
        else if (same(w, "TEST")) t->traits |= TEST;
        else rest.push(w);
    }
    Parts p = split(rest);
    /* EXCLUDE: the sources a pattern matches or a target (defined before) holds */
    Words patterns = {}, names = {};
    Map<bool> held = {};
    for (char* w : p.part[kExclude])
        if (Target* other = targets.get(w))
            for (Source* s : other->sources) held.at(s->path) = true;
        else names.push(w);
    for (char* f : source_words(names)) expand_braces(&patterns, f);
    for (char* pattern : source_words(p.part[kHead])) add_sources(&t->sources, pattern, &patterns);
    if (held.n) {
        Vec<Source*> kept = {};
        for (Source* s : t->sources)
            if (!held.get(s->path)) kept.push(s);
        t->sources = kept;
    }
    for (Source* s : t->sources)
        if (!s->owner && !(t->traits & TEST)) s->owner = t;
    t->libs = p.part[kLibs];
    t->includes = p.part[kIncludes];
    t->depends = p.part[kDepends];
    t->flags = p.part[kFlags];
    t->defines = p.part[kDefines];
    t->link = p.part[kLink];
    t->link_objects = p.part[kObjects];
    t->resource = p.part[kResource];
    t->entry = p.first(kEntry);
    t->std = p.first(kStd);
    t->def = p.first(kDef);
    t->output = p.first(kOutput);
    Target*& slot = targets.at(t->name);
    if (slot) die("target %s defined twice", t->name);
    return slot = t;
}

/* options FLAG... [TARGETS t...] [FILES pattern...] [EXCLUDE pattern...] [IF flag] [UNLESS flag] [DEFINES
   d...] [DEPENDS file...]: the flags each source lacks and the definitions, on the .cpp sources of TARGETS
   and every source matching FILES, whose compiles then wait for the files. */
static bool has_flag(Source* s, const char* flag) {
    for (char* f : s->flags)
        if (same(skip_tags(f), flag)) return true;
    return false;
}
static void apply_options(const Words& words) {
    static int pass;
    Parts p = split(words);
    Vec<Source*> candidates = {};
    Words files = {}, exclude = {}, patterns = {};
    for (char* name : p.part[kTargets])
        if (Target* t = targets.get(name))
            for (Source* s : t->sources)
                if (kind_of(s->path) == CXX) candidates.push(s);
    for (char* f : source_words(p.part[kFiles])) expand_braces(&files, f);
    for (char* f : source_words(p.part[kExclude])) expand_braces(&exclude, f);
    /* A name without a wildcard is the source itself, compiled or not (yet). */
    for (char* f : files)
        if (find_any(f, "*?")) patterns.push(f);
        else candidates.push(source(f));
    for (int i = 0; patterns.n && i < sources.cap; ++i)
        if (sources.keys[i] && glob_any(patterns, sources.keys[i])) candidates.push(sources.values[i]);
    ++pass;
    for (Source* s : candidates) {
        if (s->mark == pass) continue;
        s->mark = pass;
        bool skip = glob_any(exclude, s->path) || (p.first(kIf) && !has_flag(s, p.first(kIf)));
        for (char* flag : p.part[kUnless]) skip = skip || has_flag(s, flag);
        if (skip) continue;
        for (char* flag : p.part[kHead])
            if (!has_flag(s, flag)) s->flags.push(flag);
        s->defines.add(p.part[kDefines]);
        s->depends.add(p.part[kDepends]);
    }
}

/* Paths of the outputs. A target's objects share one directory: the source's path with its / as . names
   one, so a no-op lists one directory per target, not one per source directory. */
static bool elf() { return !same(config.system, "windows"); }
static char* object_path(Target* t, Source* s) {
    char* name = dup(starts(s->path, config.tree) ? s->path + len(config.tree) + 1 : s->path);
    for (char* p = name; *p; ++p) *p = *p == '/' ? '.' : *p;
    return fmt("%s/obj/%s/%s.%s", config.tree, t->name, name,
               kind_of(name) == RC ? "res"
               : elf()             ? "o"
                                   : "obj");
}
static char* library_path(Target* t) {
    return fmt("%s/%s/%s.%s", config.tree, t->kind == IMPORT ? "generated" : "lib", t->name,
               elf() ? "a" : "lib");
}
/* The PCH a target's compile of a source includes (plan_pch), or null */
static Map<char*> pchs;
static char* pch_of(Target* t, Source* s) { return pchs.get(fmt("%s|%s", t->name, s->path)); }
/* precompile TARGET HEADER [TARGETS user...] [EXCLUDE pattern...]: TARGET compiles HEADER once, on a source
   of its own written in the tree (stub), with ${precompile_create}: a compile that writes an object and the
   precompiled header pch. Every C++ source of TARGET and of the users but the EXCLUDE patterns compiles
   with
   ${precompile_use} and waits for pch ($header and $pch in their words). The object goes first into
   TARGET's archive and after a using program's own objects (CMake's model of clang-cl's /Yc and /Yu). A
   create command that does not name $pch writes the PCH as its output, and no object (clang's -emit-pch).
 */
struct Precompiled {
    char *header, *pch;
    Source* stub;
    Target* owner;
    Words exclude;
    bool object; /* the create compile writes an object beside the PCH */
};
static Map<Precompiled*> precompiled; /* by the name of each target that uses it */
static Precompiled* precompiled_for(Target* t, Source* s, int lang) {
    Precompiled* p = lang == CXX ? precompiled.get(t->name) : nullptr;
    return p && (s == p->stub || !glob_any(p->exclude, s->path)) ? p : nullptr;
}
/* The word with each $name of names (not followed by a letter, digit or _) replaced by the value of the
 * same index */
static char* fill(const char* word, const char* const* names, const char* const* values, int n) {
    auto letter = [](char c) {
        return c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
    };
    Buf b = {};
    for (const char* p = word; *p;) {
        int k = 0;
        while (*p == '$' && k < n && !(starts(p + 1, names[k]) && !letter(p[1 + len(names[k])]))) ++k;
        if (*p == '$' && k < n) b.put(values[k]), p += len(names[k]) + 1;
        else b.put(*p++);
    }
    return b.s ? b.s : dup("");
}
static char* native(const char* path) {
    char* r = dup(path);
#if defined(_WIN32)
    for (char* p = r; *p; ++p)
        if (*p == '/') *p = '\\';
#endif
    return r;
}

static void add_words(Words* l, const char* first, ...) {
    __builtin_va_list a;
    __builtin_va_start(a, first);
    for (const char* w = first; w; w = __builtin_va_arg(a, const char*)) l->push((char*)w);
    __builtin_va_end(a);
}
/* The compile command of a source: the driver (${cxx}, ${cc} for C), the definitions (the target's, the
   contract's and with SDK the Win32 ones, sorted, then the source's, sorted), the target's arguments for
   the language, the source's options. BARE: without the contract's options. A test program compiles a src/
   source with its owner's include directories, so alike programs share one compile (Linux: if two do). */
static Map<int> alike;
static bool counting;
static char* alike_key(Source* s, const Words& args) {
    uint64_t h = 1;
    for (char* a : args)
        if (!starts(a, "-I")) h = hash(" ", hash(a, h));
    return fmt("%s|%llx", s->path, h);
}
static Words compile_command(Target* t, Source* s, const char* object) {
    int lang = kind_of(s->path) == C ? C : CXX;
    Target* from = t;
    if (t->traits & TEST && s->owner && starts(s->path, "src/") && !counting) {
        if (!elf()) from = s->owner;
        else {
            counting = true;
            if (alike.get(alike_key(s, compile_command(t, s, ""))) >= 2) from = s->owner;
            counting = false;
        }
    }
    Words *arguments = &t->arguments[lang], *includes = &from->includes_of[lang], args = {},
          defines = expand_all(t->defines, 0, lang, t->traits);
    if (!includes->n) {
        Words all = expand_all(from->includes, 0, lang, from->traits);
        all.add(expand_all(contract_includes, 0, lang, from->traits));
        Map<bool> seen = {};
        for (char* include : all) {
            char* option = fmt("-I%s", absolute(include));
            if (!seen.get(option)) includes->push(option);
            seen.at(option) = true;
        }
    }
    if (!arguments->n) {
        /* ${std}: the rules' standard option when the target names none (STD) */
        Words* standard = t->std ? nullptr : variables.get("std");
        if (lang == CXX && standard) arguments->add(*standard);
        else if (lang == CXX) arguments->push(fmt("-std=%s", t->std ? t->std : "c++23"));
        arguments->add(expand_all(t->flags, 0, lang, t->traits));
        if (!t->bare) arguments->add(expand_all(contract_flags, 0, lang, t->traits));
    }
    Words own = {};
    own.add(s->defines);
    defines.add(expand_all(contract_defines, 0, lang, t->traits));
    if (t->traits & SDK) defines.add(*variable("sdk_defines"));
    sort(defines.v, defines.n, before);
    sort(own.v, own.n, before);
    args.add(*variable(lang == C ? "cc" : "cxx"));
    for (int i = 0; i < defines.n; ++i)
        if (!i || !same(defines.v[i], defines.v[i - 1])) args.push(fmt("-D%s", defines.v[i]));
    for (int i = 0; i < own.n; ++i) {
        bool known = i && same(own.v[i], own.v[i - 1]);
        for (char* d : defines) known = known || same(d, own.v[i]);
        if (!known) args.push(fmt("-D%s", own.v[i]));
    }
    if (elf() && t->shared) args.push(fmt("-D%s_EXPORTS", t->name)); /* the export macro, last */
    args.add(*includes);
    args.add(*arguments);
    args.add(expand_all(s->flags, 0, lang, t->traits));
    if (char* pch = pch_of(t, s)) add_words(&args, "-include-pch", pch, nullptr);
    if (Precompiled* p = precompiled_for(t, s, lang)) {
        const char *names[] = {"header", "pch"}, *values[] = {p->header, native(p->pch)};
        for (char* w : *variable(s == p->stub ? "precompile_create" : "precompile_use"))
            args.push(fill(w, names, values, 2));
    }
    /* A depfile only for a kept tree: the next run without -KeepIntermediates builds every object again.
       ${compile_tail}: the rules' spelling of the depfile ($depfile), object ($out) and source ($in). */
    const char *names[] = {"depfile", "out", "in"},
               *values[] = {fmt("%s.d", object), native(object), native(absolute(s->path))};
    if (Words* tail = variables.get("compile_tail")) {
        for (char* w : *tail)
            if (config.keep || !find(w, "$depfile")) args.push(fill(w, names, values, 3));
        return args;
    }
    const char* tail[] = {"-MD", "-MF", values[0], "-o", values[1], "-c", values[2]};
    for (int i = config.keep ? 0 : 3; i < 7; ++i) args.push((char*)tail[i]);
    return args;
}

static void plan_target(Target* t);
/* The test twin of a library (no LTO, the test trait), with the sources its twin statement adds. */
static Target* twin(Target* lib) {
    Target*& w = targets.at(fmt("%s_test", lib->name));
    if (!w) {
        w = make<Target>();
        *w = *lib;
        w->name = fmt("%s_test", lib->name);
        w->traits |= TEST;
        w->planned = 0, w->edge = nullptr, w->objects = w->arguments[0] = w->arguments[1] = {};
        w->sources = {};
        w->sources.add(lib->sources);
        if (Words* extra = variables.get(fmt("twin:%s", lib->name)))
            for (char* pattern : source_words(*extra)) add_sources(&w->sources, pattern);
    }
    return w;
}
/* A program's libraries: its LIBS in their order, each one a library's archive (a test program's: its
   twin's) or import library, else a system library or a file. */
static Words link_order(Target* t) {
    Words result = {};
    for (char* item : expand_all(t->libs, 0, -1, 0)) {
        Target* lib = targets.get(item);
        if (lib && lib->kind == LIBRARY && (t->traits & TEST)) lib = twin(lib);
        if (lib) plan_target(lib);
        result.push(lib                    ? library_path(lib)
                    : find_any(item, "/.") ? item
                    : elf()                ? fmt("-l%s", item)
                                           : fmt("%s.lib", item));
    }
    return result;
}

/* Planning */

static uint64_t command_hash(const Words& args, uint64_t h) {
    for (char* a : args) h = hash(" ", hash(a, h));
    return h;
}
/* The generated inputs a target's objects wait for: its generated sources and headers; with headers, only
   the headers (a library's, which the sources of a target that links it may include). */
static void generated_inputs(Target* t, Vec<Node*>* out, bool headers = false) {
    for (Source* s : t->sources)
        if (!headers || kind_of(s->path) == HEADER)
            if (Node* n = nodes.get(absolute(s->path)); n && n->producer) out->push(n);
}
/* An edge run in the tree, with its output and its first input. */
static Edge* tree_edge(const char* output, const char* input, char* label) {
    Edge* e = new_edge();
    add_output(e, output);
    if (input) e->inputs.push(node(input));
    e->cwd = config.tree;
    e->label = label;
    return e;
}
/* A resource script compiled by rc, with the target's RESOURCE options. */
static void plan_resources(Target* t, Source* s, const char* object) {
    Edge* e = tree_edge(object, absolute(s->path), s->path);
    e->scratch = true;
    for (char* d : s->depends) e->inputs.push(node(d));
    add_words(&e->args, variable("rc")->v[0], "/nologo", nullptr);
    e->args.add(expand_all(t->resource, 0, -1, t->traits));
    add_words(&e->args, "/fo", native(object), native(absolute(s->path)), nullptr);
}

static void configure_file(const char* in, const char* out);
static char* first(const char* name);
/* A bundle's entry (${bundle_template}): it runs the member that MAICORD_TEST_ENTRY names. */
static void plan_bundle(Target* t) {
    Words *declarations = make<Words>(), *table = make<Words>();
    for (char* e : t->entries) {
        declarations->push(fmt("unsigned %s();\n", e));
        table->push(fmt("    {%s\"%s\", %s},\n", same(config.system, "windows") ? "L" : "", e, e));
    }
    variables.at("declarations") = declarations;
    variables.at("table") = table;
    char* path = fmt("%s/obj/%s/bundle.cpp", config.tree, t->name);
    configure_file(first("bundle_template"), path);
    t->sources.push(source(path));
}
/* A Zap toolchain on Windows (no llvm-lib.exe): its lld-link and llvm-ar take GNU options; an llvm-pe release's
   take MSVC's (/out:) */
static bool gnu_toolchain() {
    static int gnu = -1;
    if (gnu < 0) gnu = !elf() && !file_time(fmt("%s/llvm-lib.exe", config.llvm));
    return gnu;
}
static void plan_target(Target* t) {
    if (t->planned) return;
    t->planned = 1;
    if (t->entries.n) plan_bundle(t);
    Vec<Node*> order = {};
    Words linked = {}, depends = expand_all(t->depends, 0, -1, 0), objects = {};
    generated_inputs(t, &order);
    for (char* d : depends) {
        plan_target(target(d));
        generated_inputs(target(d), &order);
    }
    for (char* name : expand_all(t->libs, 0, -1, 0))
        if (Target* lib = targets.get(name)) generated_inputs(lib, &order, true);
    /* A program links its OBJECTS targets' objects first (the runtime). A test program starts in
       maicord_test_start (${test_objects}), which runs its ENTRY as maicord_test_main. */
    char* test_entry = t->traits & TEST && t->kind == PROGRAM && !t->shared ? t->entry : nullptr;
    if (test_entry) objects.add(*variable("test_objects"));
    objects.add(t->link_objects);
    for (char* o : objects) {
        plan_target(target(o));
        linked.add(target(o)->objects);
    }
    /* A program links the object of another target's precompiled header after its own (an archive's member
       of it would never load: it defines only COMDAT data every source that includes the header defines).
     */
    Precompiled* used = precompiled.get(t->name);
    char* used_object =
        used && used->object && used->owner != t ? object_path(used->owner, used->stub) : nullptr;
    if (used_object) plan_target(used->owner);
    /* Commands that differ only in their outputs (a source two test programs build alike) run once. */
    static Map<Edge*> compiles;
    for (Source* s : t->sources) {
        int kind = kind_of(s->path);
        if (kind != CXX && kind != C && kind != RC && kind != ASM) continue;
        char* object = object_path(t, s);
        if (kind == RC) {
            t->objects.push(object);
            plan_resources(t, s, object);
            continue;
        }
        if (kind ==
            ASM) { /* an assembly source: ${asm}, its object ($out), source ($in) and options ($flags) */
            Edge* e = tree_edge(object, absolute(s->path), s->path);
            const char *names[] = {"out", "in"}, *values[] = {native(object), native(absolute(s->path))};
            for (char* w : *variable("asm"))
                if (same(w, "$flags")) e->args.add(expand_all(s->flags, 0, C, t->traits));
                else e->args.push(fill(w, names, values, 2));
            e->scratch = true;
            t->objects.push(object);
            continue;
        }
        Words args = compile_command(t, s, object);
        uint64_t h = 1; /* the command without the words that name the object (it, its depfile) */
        char* native_object = native(object);
        for (char* a : args)
            if (!find(a, object) && !find(a, native_object)) h = hash(" ", hash(a, h));
        Edge*& e = compiles.at(fmt("%llx", h));
        if (!e) {
            e = tree_edge(object, absolute(s->path), s->path);
            if (char* pch = pch_of(t, s)) e->inputs.push(node(pch));
            if (Precompiled* p = precompiled_for(t, s, kind)) {
                if (s == p->stub && p->object) add_output(e, p->pch);
                else if (s != p->stub) e->inputs.push(node(p->pch));
            }
            e->args = args;
            e->depfile = config.keep ? fmt("%s.d", object) : nullptr;
            e->compile = e->scratch = true;
        }
        e->order.add(order);
        for (char* d : s->depends) e->order.push(node(d));
        Precompiled* own =
            precompiled.get(t->name); /* a PCH without an object is none of the target's objects */
        if (!own || s != own->stub || own->object) t->objects.push(e->outputs.v[0]->path);
    }
    linked.add(t->objects);
    if (used_object && t->kind == PROGRAM) linked.push(used_object);
    if (t->kind == OBJECTS) return;
    char *lib = library_path(t), *out = lib;
    if (t->kind == PROGRAM)
        out = fmt("%s/%s%s", config.out, t->output ? t->output : t->name,
                  elf()       ? (t->shared ? ".so" : "")
                  : t->shared ? ".dll"
                              : ".exe");
    Edge* e = t->edge = tree_edge(out, t->def ? absolute(t->def) : nullptr, t->name);
    e->scratch = t->kind == LIBRARY || (t->kind == PROGRAM && t->traits & TEST);
    bool gnu = gnu_toolchain();
    if (t->kind == IMPORT) {
        if (gnu)
            add_words(&e->args, fmt("%s/llvm-ar.exe", config.llvm), fmt("--def=%s", absolute(t->def)),
                      "--machine=x86-64", lib, nullptr);
        else
            add_words(&e->args, fmt("%s/llvm-lib.exe", config.llvm), "/MACHINE:X64",
                      fmt("/DEF:%s", absolute(t->def)), fmt("/OUT:%s", lib), nullptr);
        return;
    }
    Buf rsp = {}; /* ELF: / in paths, as clang's driver reads \ in a response file as an escape */
    for (char* object : linked) {
        e->inputs.push(node(object));
        rsp.put(elf() ? object : native(object));
        rsp.put('\n');
    }
    for (char* name : depends) {
        Target* d = target(name);
        if (d->edge) e->order.push(d->edge->outputs.v[0]);
        for (char* object : d->objects) e->order.push(node(object));
    }
    e->rsp = fmt("%s/obj/%s.rsp", config.tree, t->name);
    e->rsp_content = rsp.s ? rsp.s : dup("");
    if (t->kind == LIBRARY) { /* ELF: llvm-ar writes the symbol index itself; qc adds to an archive */
        if (elf())
            e->replace = true, add_words(&e->args, first("ar"), "qc", lib, fmt("@%s", e->rsp), nullptr);
        else if (gnu)
            e->replace = true, add_words(&e->args, fmt("%s/llvm-ar.exe", config.llvm), "qc", "--format=coff",
                                         native(lib), fmt("@%s", native(e->rsp)), nullptr);
        else
            add_words(&e->args, fmt("%s/llvm-lib.exe", config.llvm), "/nologo", fmt("/out:%s", native(lib)),
                      fmt("@%s", native(e->rsp)), nullptr);
        return;
    }
    /* A program: its objects, its link options, the contract's, then its libraries in their LIBS order. */
    Words libs = link_order(t);
    for (char* l : libs) /* a system library is the linker's to find, not a file of the build */
        if (find_char(l, '/')) e->inputs.push(node(l));
    if (elf()) { /* the driver's link (a C image links with ${cc}) */
        bool c_only = true;
        for (Source* s : t->sources) c_only = c_only && kind_of(s->path) != CXX;
        e->args.add(*variable(c_only ? "cc" : "cxx"));
        if (t->shared) e->args.push((char*)"-fPIC");
        /* src/core/linux/start.cpp's _start calls maicord_program_entry */
        if (same(config.system, "linux") && (test_entry || (t->entry && !t->shared)))
            add_words(
                &e->args, "-Xlinker",
                fmt("--defsym=maicord_program_entry=%s", test_entry ? "maicord_test_start" : t->entry),
                nullptr);
        /* Android's test start (tests/support/test_start_android.cpp) runs an executable's ENTRY too */
        char* main = test_entry;
        if (!main && !t->shared && same(config.system, "android")) main = t->entry;
        if (main) add_words(&e->args, "-Xlinker", fmt("--defsym=maicord_test_main=%s", main), nullptr);
        Words items = expand_all(t->link, 0, -1, 0);
        if (!t->bare) items.add(expand_all(contract_link, 0, -1, 0));
        for (char* item : items) /* @file: a file the link reads (the libc stub, the symbol order) */
            if (item[0] == '@') e->inputs.push(node(item + 1));
            else e->args.push(item);
        if (t->shared)
            add_words(&e->args, "-shared", fmt("-Wl,-soname,%s", find_last(out, '/') + 1), "-o", out,
                      fmt("@%s", e->rsp), nullptr);
        else add_words(&e->args, fmt("@%s", e->rsp), "-o", out, nullptr);
        e->args.add(libs);
        e->posts.add(t->posts);
        return;
    }
    /* No import library: no link reads one (the plugins and fixtures load by name; GNU's default). */
    if (gnu)
        add_words(&e->args, fmt("%s/lld-link.exe", config.llvm), fmt("@%s", native(e->rsp)), "-o", native(out),
                  nullptr);
    else
        add_words(&e->args, fmt("%s/lld-link.exe", config.llvm), "/nologo", fmt("@%s", native(e->rsp)),
                  fmt("/out:%s", native(out)), "/noimplib", nullptr);
    if (t->shared) e->args.push((char*)(gnu ? "-shared" : "/dll"));
    if (!t->crt && gnu) {
        e->args.push(test_entry ? (char*)"--entry=maicord_test_start"
                     : t->entry ? fmt("--entry=%s", t->entry)
                                : (char*)"--no-entry");
        e->args.push((char*)(t->win32 || t->shared ? "--subsystem=windows:6.02" : "--subsystem=console:6.02"));
    } else if (!t->crt) {
        e->args.push(test_entry ? (char*)"/ENTRY:maicord_test_start"
                     : t->entry ? fmt("/ENTRY:%s", t->entry)
                                : (char*)"/NOENTRY");
        e->args.push(
            (char*)(t->win32 || t->shared ? "/SUBSYSTEM:WINDOWS,6.02" : "/SUBSYSTEM:CONSOLE,6.02"));
    }
    if (test_entry)
        e->args.push(fmt(gnu ? "--alternatename=maicord_test_main=%s" : "/ALTERNATENAME:maicord_test_main=%s",
                         test_entry));
    for (char* item : expand_all(t->link, 0, -1, 0)) {
        if (item[0] == '@') e->order.push(node(item + 1)); /* a file the link waits for */
        else if (kind_of(item) == RC) { /* a resource script: its compiled resources, at this place */
            char* res = object_path(t, source(item));
            plan_resources(t, source(item), res);
            e->inputs.push(node(res));
            e->args.push(res);
        } else e->args.push(item);
    }
    e->args.add(expand_all(contract_link, 0, -1, 0));
    e->args.add(libs);
    if (gnu) add_words(&e->args, "--manifest=embed", t->shared ? "--manifest-id=2" : "--manifest-id=1", nullptr);
    else e->args.push((char*)(t->shared ? "/MANIFEST:EMBED,ID=2" : "/MANIFEST:EMBED,ID=1"));
    for (Source* s : t->sources)
        if (ends(s->path, ".manifest")) {
            e->args.push(fmt(gnu ? "--manifest-input=%s" : "/MANIFESTINPUT:%s", native(absolute(s->path))));
            e->inputs.push(node(absolute(s->path)));
        }
    e->posts.add(t->posts);
}

/* generate OUTPUT... FROM INPUT... [DEPENDS file...] [DEPFILE file] [TOOL program] RUN command...: a
   generator command. TOOL: the command runs the image of a program target of the rules (built first) with
   the RUN words. */
static void define_generator(const Words& words) {
    Parts p = split(words);
    Edge* e = new_edge();
    for (char* output : p.part[kHead]) add_output(e, output);
    for (char* from : p.part[kFrom]) {
        Vec<Source*> files = {};
        char* eq = find_char(from, '=');
        add_sources(&files, eq && find_char(from, '/') > eq ? eq + 1 : from); /* name=path: the path */
        for (Source* s : files) e->inputs.push(node(absolute(s->path)));
    }
    int from = e->inputs.n;
    for (char* file : p.part[kDepends]) e->inputs.push(node(absolute(file)));
    /* $out and $in: the first output and the first input, in RUN and DEPFILE; $depfile: the depfile in RUN;
       $inputs: every input FROM names */
    const char *names[] = {"out", "in", "depfile"}, *values[] = {e->outputs.v[0]->path, "", ""};
    if (e->inputs.n) values[1] = e->inputs.v[0]->path;
    if (char* depfile = p.first(kDepfile)) values[2] = e->depfile = fill(depfile, names, values, 2);
    if ((e->tool = p.first(kTool))) e->args.push(e->tool);
    for (char* a : p.part[kRun])
        if (same(a, "$inputs"))
            for (int i = 0; i < from; ++i) e->args.push(e->inputs.v[i]->path);
        else e->args.push(fill(a, names, values, 3));
    /* With MAICORD_UPDATE_DEFLATE_CACHE=1 every generator runs (its input of that name is missing): the
       packs search the streams that tools/deflate_cache.txt lacks. */
    if (char* update = env("MAICORD_UPDATE_DEFLATE_CACHE"); update && same(update, "1"))
        e->inputs.push(node("MAICORD_UPDATE_DEFLATE_CACHE"));
    e->cwd = config.source;
    e->label = e->outputs.v[0]->path;
}
/* copy FILE... TO DIR [OUTPUT name]: copies each file into DIR; the copies are ${copied}. */
static void define_copy(const Words& words) {
    Parts p = split(words);
    Words*& copied = variables.at("copied");
    if (!copied) copied = make<Words>();
    for (char* pattern : p.part[kHead]) {
        Vec<Source*> files = {};
        add_sources(&files, pattern);
        for (Source* s : files) {
            char *from = absolute(s->path),
                 *to = fmt("%s/%s", p.first(kTo),
                           p.first(kOutput) ? p.first(kOutput) : find_last(from, '/') + 1);
            Edge* e = new_edge();
            add_output(e, to);
            e->inputs.push(node(from));
            add_words(&e->args, "=copy", from, to, nullptr);
            e->label = from;
            copied->push(to);
        }
    }
}
/* stubs IMPORTS DIR RUN COMMAND...: for each library of IMPORTS ("lib<name>.so <symbol> [data]" lines), a
   stub DIR/lib<name>.so that defines its names: COMMAND -Wl,-soname,lib<name>.so -o STUB SOURCE on a C
   source written here. ${stub_libs} is -l<name> for each in order, ${stub_files} the stubs. */
static void define_stubs(const Words& words) {
    Parts p = split(words);
    char *dir = p.part[kHead].v[1], *text = read_file(absolute(p.first(kHead)));
    Words names = {}, *libs = make<Words>(), *files = make<Words>();
    Map<Buf*> bodies = {};
    for (char *line = text ? text : (char*)"", *next; *line; line = next) {
        size_t n = span_not(line, "\r\n");
        next = line + n + (line[n] == '\r' && line[n + 1] == '\n') + (line[n] != 0);
        if (!n || *line == '#') continue;
        char *library = dup_n(line, n), *symbol = find_char(library, ' '), *data = nullptr;
        if (symbol) *symbol++ = 0, data = find_char(symbol, ' ');
        if (data) *data++ = 0;
        if (!symbol || !*symbol || !starts(library, "lib") || !ends(library, ".so") ||
            (data && !same(data, "data")))
            die("%s: not \"<library>.so <symbol> [data]\": %s", p.first(kHead), library);
        Buf*& body = bodies.at(library);
        if (!body) body = make<Buf>(), names.push(library);
        put_format(body, data ? "void* %s;\n" : "void %s(void) {}\n", symbol);
    }
    for (char* name : names) {
        char *stub = fmt("%s/%s", dir, name), *c = fmt("%.*s.c", (int)len(stub) - 3, stub);
        write_file(c, bodies.get(name)->s, bodies.get(name)->n);
        Edge* e = tree_edge(stub, c, stub);
        e->scratch = true;
        e->args.add(p.part[kRun]);
        add_words(&e->args, fmt("-Wl,-soname,%s", name), "-o", stub, c, nullptr);
        libs->push(fmt("-l%.*s", (int)len(name) - 6, name + 3));
        files->push(stub);
    }
    variables.at("stub_libs") = libs;
    variables.at("stub_files") = files;
}

static Target* twin(Target* lib);
/* The application PCH: the sources of the targets that =application_state_sources names and that have no
   definitions of their own use a PCH of header for their mode, built with the first target's settings
   (_test: a test twin). Without EXACT: Os for the -Oz sources, else O2. With EXACT: one mode per option
   set, none for a source with its own -I or -W options. A mode needs `minimum` sources. */
static void plan_pch(const Words& names, const char* header, char* scan, bool exact, int minimum) {
    Map<bool> scanned = {};
    for (char* p = scan; *p;) {
        size_t n = span_not(p, "|\r\n");
        if (n) scanned.at(dup_n(p, n)) = true;
        p += n + (p[n] != 0);
    }
    Vec<Target*> users = {};
    for (char* name : names) {
        Target* u = targets.get(name);
        users.push(u || !ends(name, "_test") ? target(name) : twin(target(dup_n(name, len(name) - 5))));
    }
    auto mode_of = [&](Source* s) -> char* {
        if (kind_of(s->path) != CXX || s->defines.n || !scanned.get(absolute(s->path))) return nullptr;
        if (!exact) return (char*)(has_flag(s, "-Oz") ? "Os" : "O2");
        Buf b = {};
        for (char* f : expand_all(s->flags, 0, CXX, 0)) {
            if (starts(f, "-I") || starts(f, "-W")) return nullptr;
            for (char* c = f; *c; ++c)
                if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9'))
                    b.put(*c);
        }
        return b.s ? b.s : (char*)"O2";
    };
    Words modes = {};
    Map<int> count = {};
    if (!exact) add_words(&modes, "O2", "Os", nullptr);
    for (Target* u : users)
        for (Source* s : u->sources)
            if (char* mode = mode_of(s)) {
                if (exact && !count.get(mode)) modes.push(mode);
                ++count.at(mode);
            }
    Target* t = users.v[0];
    for (char* mode : modes) {
        if (count.get(mode) < minimum) continue;
        char* pch = fmt("%s/obj/%s/application_pch_%s.pch", config.tree, t->name, mode);
        Source* example = nullptr;
        for (Target* u : users)
            for (Source* s : u->sources)
                if (char* m = mode_of(s); m && same(m, mode) && !pch_of(u, s)) {
                    pchs.at(fmt("%s|%s", u->name, s->path)) = pch;
                    example = s;
                }
        if (!example) continue;
        Source* stub = source(fmt("%s/obj/%s/application_pch_%s.cpp", config.tree, t->name, mode));
        char* content = fmt("#include \"%s\"\n", absolute(header));
        write_file(stub->path, content, len(content));
        stub->flags.n = 0;
        if (exact) stub->flags.add(example->flags);
        else if (same(mode, "Os")) stub->flags.add(*variable("size"));
        add_words(&stub->flags, "-x", "c++-header", nullptr);
        Edge* e = tree_edge(pch, stub->path, stub->path);
        e->args = compile_command(t, stub, pch);
        e->depfile = config.keep ? fmt("%s.d", pch) : nullptr;
        e->compile = e->scratch = true;
    }
}

/* State: per output, the hash of its command and its inputs as they were when it last succeeded, its run
   time and the depfile's inputs. */
struct Record {
    Node* output;
    uint64_t hash;
    int64_t duration;
    Vec<Node*> deps;
};
static Vec<Record*> records;
static Record* record(Node* n) {
    if (!n->record) {
        n->record = make<Record>();
        n->record->output = n;
        records.push(n->record);
    }
    return n->record;
}
static void load_state() {
    char* text = read_file(fmt("%s/state.txt", config.tree));
    Vec<Node*> paths = {};
    for (char* line = text; line && *line;) {
        char* next = find_char(line, '\n');
        if (next) *next++ = 0;
        if (line[0] == 'p') paths.push(node(line + 2));
        else if (line[0] == 's') { /* an older state's 'r' and 'e' lines read as no record */
            char* p = line + 2;
            uint64_t hash = (uint64_t)parse_number(&p, 16);
            int64_t duration = parse_number(&p), out = parse_number(&p);
            if (out < 0 || out >= paths.n) die("damaged %s/state.txt", config.tree);
            Record* r = record(paths.v[out]);
            r->hash = hash;
            r->duration = duration;
            while (*p == ' ')
                if (int64_t d = parse_number(&p); d >= 0 && d < paths.n) r->deps.push(paths.v[d]);
        }
        line = next;
    }
}
static void save_state() {
    Buf b = {}, lines = {};
    int count = 0;
    for (Record* r : records) {
        /* A record no rule makes now (a renamed object, say) goes after a run that planned every target. A
           run without --test keeps the times of the test cases for the next run with it. */
        if (!r->output->producer && config.test && !config.test_names.n && !config.skip_labels.n) continue;
        for (int j = -1; j < r->deps.n; ++j) {
            Node* n = j < 0 ? r->output : r->deps.v[j];
            if (n->id) continue;
            n->id = ++count;
            put_format(&b, "p %s\n", n->path);
        }
        put_format(&lines, "s %llx %lld %d", r->hash, r->duration, r->output->id - 1);
        for (Node* d : r->deps) put_format(&lines, " %d", d->id - 1);
        lines.put('\n');
    }
    if (lines.s) b.put(lines.s, lines.n);
    write_file(fmt("%s/state.txt", config.tree), b.s ? b.s : "", b.n);
}
/* Reads a Makefile-style depfile into the record's inputs and deletes it. */
static void read_depfile(Record* r, const char* path) {
    static Buf text, name;
    r->deps.n = 0;
    if (!read_file(path, nullptr, &text, true)) return;
    char* p = find_char(text.s, ':');
    while (p && p[1] && p[1] != ' ' && p[1] != '\n' && p[1] != '\r')
        p = find_char(p + 1, ':'); /* a drive's colon */
    for (p = p ? p + 1 : text.s; *p;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ||
               (*p == '\\' && (p[1] == '\n' || p[1] == '\r')))
            ++p;
        if (!*p) break;
        name.n = 0;
        for (; *p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r'; ++p) {
            if (*p == '\\' && p[1] == ' ') name.put(*++p);
            else if (*p == '\\' && (p[1] == '\n' || p[1] == '\r')) break;
            else if (*p == '$' && p[1] == '$') name.put(*++p);
            else name.put(*p == '\\' ? '/' : *p);
        }
        for (char *up, *start; name.n && (up = find(name.s, "/../")) && up > name.s;) { /* dir/../ goes */
            for (start = up; start > name.s && start[-1] != '/';) --start;
            for (char* from = up + 3; (*start++ = *++from);) {
            }
            name.n = len(name.s);
        }
        if (name.n) r->deps.push(node(name.s));
    }
}

/* Commands of the tool's own: a command whose first word is =name runs in the tool, at once (the ports of
   the build's Python scripts). Each appends its messages to out and returns its exit status. */
typedef int (*Builtin)(const Words& args, Buf* out);
static int copy_builtin(const Words& args, Buf* out) {
    if (copy_file(args.v[1], args.v[2])) return 0;
    out->put(fmt("cannot copy %s\n", args.v[1]));
    return 1;
}
/* =stamp_identity IMAGE VERSION [COMMIT] STAMP writes the build identity after the marker in the linked
   image (kBuildIdentity, src/app/update/entry.cpp), so a new commit relinks nothing: the version (u64,
   little-endian), then the commit's 40 hex digits or 40 zero bytes. The image changes only when its bytes
   do; STAMP always. */
static int stamp_identity_builtin(const Words& args, Buf* out) {
    static const char marker[] = "MaiCord build identity:"; /* with its NUL: 24 bytes */
    char *image = args.v[1], *number = args.v[2], *commit = args.n == 5 ? args.v[3] : (char*)"";
    size_t size = 0, at = 0, found = 0;
    char* data = read_file(image, &size);
    bool hex = !*commit || len(commit) == 40, changed = false;
    for (char* c = commit; *c; ++c) hex &= (*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f');
    for (size_t i = 0; data && i + sizeof marker + 48 <= size; ++i)
        if (data[i] == 'M' && starts(data + i, marker) && !data[i + sizeof marker - 1])
            at = i + sizeof marker, ++found;
    if (!hex || found != 1) {
        out->put(fmt("stamp_identity: %s: %s\n", image,
                     hex ? "no build identity marker, or more than one"
                         : "the commit is not 40 lowercase hex digits"));
        return 1;
    }
    uint64_t version = (uint64_t)parse_number(&number);
    for (int i = 0; i < 48; ++i) {
        char c = i < 8 ? (char)(version >> 8 * i) : *commit ? commit[i - 8] : 0;
        changed |= data[at + i] != c;
        data[at + i] = c;
    }
    if ((!changed || write_bytes(image, data, size)) && write_bytes(args.v[args.n - 1], "", 0)) return 0;
    out->put(fmt("stamp_identity: cannot write %s\n", image));
    return 1;
}
/* =application_state_sources ROOT [--tests] prints, each between two |, the C++ sources under ROOT/src/app
   (and ROOT/tests) that include a state header (src/app/shell/state.hpp, or a src/app header that includes
   one, also through an included source) before any #define, #undef or #pragma of their own. */
static char stop_directive[] = "";
static char* blanks(char* p) { return *p == ' ' || *p == '\t' ? blanks(p + 1) : p; }
/* The quoted includes of a file and, in a source, a stop_directive for each #define, #undef and #pragma
   but once (the macros of a header do not stop). Lines end at \n or \r, as in Python's text mode. */
static Words directives(const char* path) {
    static Buf text;
    bool header = ends(path, ".h") || ends(path, ".hpp") || ends(path, ".inc") || ends(path, ".inl");
    Words found = {};
    size_t size = 0;
    char *p = read_file(path, &size, &text), *end = p + size, *q, *c;
    for (char *h = p, *b; h < end; h = q + 1) { /* each # with only blanks before it on its line */
        while (h < end && *h != '#') ++h;
        for (b = h; b > p && (b[-1] == ' ' || b[-1] == '\t');) --b;
        for (q = h; q < end && *q != '\n' && *q != '\r';) ++q;
        if (h == end || (b > p && b[-1] != '\n' && b[-1] != '\r')) continue;
        if (starts(h = blanks(h + 1), "include")) {
            if (*(h = blanks(h + 7)) == '"' && (c = find_char(h + 1, '"')) && c > h + 1 && c < q)
                found.push(dup_n(h + 1, (size_t)(c - h - 1)));
        } else if (!header &&
                   (starts(h, "pragma") ? blanks(h + 6) == h + 6 || !starts(blanks(h + 6), "once")
                                        : starts(h, "define") || starts(h, "undef")))
            found.push(stop_directive);
    }
    return found;
}
/* The path #include "spelling" names in file (posixpath.normpath(posixpath.join(dirname, spelling))). */
static char* resolve(const char* file, const char* spelling) {
    int n = (int)(find_last(file, '/') - file);
    char *p = *spelling == '/' ? dup(spelling) : fmt("%.*s/%s", n, file, spelling), *part, *slash;
    bool root = *p == '/';
    Buf b = {};
    for (b.put(""); *(part = p);) {
        size_t k = span_not(p, "/");
        p += k + (p[k] == '/'), part[k] = 0, slash = find_last(b.s, '/');
        if (same(part, "..") && slash && !same(slash + 1, "..")) b.s[b.n = (size_t)(slash - b.s)] = 0;
        else if (same(part, "..") ? !root : *part && !same(part, ".")) b.put('/'), b.put(part);
    }
    return b.n ? b.s + !root : (char*)(root ? "/" : ".");
}
/* The files under dir/ in os.walk's order: the files of a directory, then those of its subdirectories. */
static void walk(const char* dir, Words* out) {
    Words names = list_dir(dir);
    for (char* name : names)
        if (!ends(name, "/")) out->push(fmt("%s%s", dir, name));
    for (char* name : names)
        if (ends(name, "/")) walk(fmt("%s%s", dir, name), out);
}
/* =wait_for FILE SECONDS: waits for FILE, at most SECONDS (-ClientWaitSeconds). */
static int wait_for_builtin(const Words& args, Buf* out) {
    char* seconds = args.v[2];
    for (int64_t until = now_ms() + 1000 * parse_number(&seconds); !file_time(args.v[1]); pause_second())
        if (now_ms() > until) return out->put(fmt("no %s after %s s\n", args.v[1], args.v[2])), 1;
    return 0;
}
static int application_state_sources_builtin(const Words& args, Buf* out) {
    char *app = fmt("%s/src/app/", args.v[1]), *tests = fmt("%s/tests/", args.v[1]);
    char* in_app = fmt("%s-", app); /* a file in src/app: a quoted include also names one beside it */
    Words files = {};
    Vec<Words> includes = {};
    Map<bool> state = {}, names = {};
    Map<int> reached = {}; /* 1: reaches a state header, 2: a directive of its own came first, 3: neither */
    walk(app, &files);
    for (char* file : files) {
        Words* candidates = (includes.push({}), &includes.v[includes.n - 1]);
        for (char* spelling : ends(file, ".hpp") ? directives(file) : Words{})
            candidates->push(resolve(file, spelling)), candidates->push(resolve(in_app, spelling));
    }
    state.at(fmt("%sshell/state.hpp", app)) = names.at("state.hpp") = true;
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < files.n; ++i)
            for (char* c : includes.v[i])
                if (!state.get(files.v[i]) && state.get(c))
                    state.at(files.v[i]) = names.at(find_last(files.v[i], '/') + 1) = changed = true;
    }
    auto reaches = [&](auto& reaches, char* file) -> int {
        for (char* spelling : directives(file)) {
            if (spelling == stop_directive) return 2;
            char *slash = find_last(spelling, '/'), *at = resolve(file, spelling);
            if (names.get(slash ? slash + 1 : spelling)) {
                if (state.get(at) || state.get(resolve(in_app, spelling))) return 1;
            } else if ((starts(at, tests) || (starts(at, app) && ends(at, ".cpp"))) && input_time(at)) {
                if (!reached.get(at)) reached.at(at) = 3, reached.at(at) = reaches(reaches, at);
                if (reached.get(at) != 3) return reached.get(at);
            }
        }
        return 3;
    };
    if (args.n > 2 && same(args.v[2], "--tests")) walk(tests, &files);
    out->put('|');
    for (char* file : files)
        if (ends(file, ".cpp") && reaches(reaches, file) == 1) out->put(file), out->put('|');
    return 0;
}
static int run_to_end(Words& args, const char* cwd, Buf* out);
/* =unless_exists FILE COMMAND...: runs COMMAND when FILE is missing (the APK's debug key, which the
   Android build makes once and keeps). */
static int unless_exists_builtin(const Words& args, Buf* out) {
    Words command = {};
    for (int i = 2; i < args.n; ++i) command.push(args.v[i]);
    return file_time(args.v[1]) ? 0 : run_to_end(command, nullptr, out);
}
/* =android_test IMAGE pushes a test into /data/local/tmp/maicord-tests on the device adb reaches
   (ANDROID_SERIAL, else the only one), runs it there beside new files and caches and deletes the folder. */
static int android_test_builtin(const Words& args, Buf* out) {
    static int devices = -1;
    const char *remote = "/data/local/tmp/maicord-tests", *name = find_last(args.v[1], '/') + 1;
    Words adb = {};
    Buf list = {};
    if (devices < 0 && !(devices = env("ANDROID_SERIAL") ? 1 : 0)) {
        add_words(&adb, "adb", "devices", nullptr);
        run_to_end(adb, nullptr, &list);
        for (char* p = list.s ? list.s : (char*)""; (p = find(p, "\tdevice")); p += 7)
            devices += !p[7] || p[7] == '\r' || p[7] == '\n';
    }
    if (devices != 1) {
        out->put(fmt("Set ANDROID_SERIAL: the tests run on one device, and adb lists %d.\n", devices));
        return 1;
    }
    adb.n = 0;
    add_words(&adb, "adb", "push", args.v[1], fmt("%s/%s", remote, name), nullptr);
    if (int status = run_to_end(adb, nullptr, &list)) return out->put(list.s ? list.s : ""), status;
    adb.n = 0;
    add_words(&adb, "adb", "shell",
              fmt("cd %s && rm -rf files cache && mkdir files cache && chmod 755 %s && ./%s; s=$?; cd / && "
                  "rm -rf %s; exit $s",
                  remote, name, name, remote),
              nullptr);
    return run_to_end(adb, nullptr, out);
}
/* =stamp FILE COMMAND...: runs COMMAND, a check that writes nothing, and writes FILE once it passed. */
static int stamp_builtin(const Words& args, Buf* out) {
    Words command = {};
    for (int i = 2; i < args.n; ++i) command.push(args.v[i]);
    int status = run_to_end(command, nullptr, out);
    if (!status && !write_bytes(args.v[1], "", 0)) return out->put(fmt("cannot write %s\n", args.v[1])), 1;
    return status;
}
static const struct {
    const char* name;
    Builtin run;
} builtins[] = {
    {"=stamp", stamp_builtin},
    {"=copy", copy_builtin},
    {"=stamp_identity", stamp_identity_builtin},
    {"=application_state_sources", application_state_sources_builtin},
    {"=wait_for", wait_for_builtin},
    {"=unless_exists", unless_exists_builtin},
    {"=android_test", android_test_builtin},
};
/* Runs a command to its end, its output appended to out. */
static int run_to_end(Words& args, const char* cwd, Buf* out) {
    int status = 1;
    if (args.v[0][0] == '=') {
        for (const auto& b : builtins)
            if (same(args.v[0], b.name)) return b.run(args, out);
        die("unknown command %s", args.v[0]);
    }
    Child c = {};
    c.output_path = fmt("%s/out/run.txt", config.tree);
    if (!start_child(&c, args, cwd)) die("cannot start %s", args.v[0]);
    wait_child(&c, 1, &status);
    static Buf text;
    read_output(&c, &text);
    out->put(text.s, text.n);
    return status;
}

/* Running */

static uint64_t content_hash(const char* path) {
    static Buf bytes;
    size_t n = 0;
    return read_file(path, &n, &bytes) ? hash_n(bytes.s, n) : 0;
}
static Vec<Edge*> needed_edges;
static void need(Edge* e) {
    if (!e || e->needed) return;
    e->needed = 1;
    for (Node* n : e->inputs) need(n->producer);
    for (Node* n : e->order) need(n->producer);
    needed_edges.push(e);
}
/* The hash of an edge's command and of the path and time of each input and depfile input; 0 with *missing
   set when one is missing. Another hash in the record runs it again: any changed time counts, so a clock
   set back never makes a command run or leaves one out (n2's rule). */
static uint64_t stamp(Edge* e, Record* r, const char** missing) {
    uint64_t h = e->hash;
    for (Vec<Node*>* in : {&e->inputs, &r->deps})
        for (Node* n : *in) {
            int64_t t = node_time(n);
            /* made after its directory was listed, by a command that spells it otherwise (a depfile) */
            if (!t && !n->fresh) n->fresh = true, n->stated = false, t = node_time(n);
            if (!t) return *missing = n->path, 0;
            if (!n->name) n->name = hash(n->path);
            h = hash_n((const char*)&t, sizeof t, (h ^ n->name) * 1099511628211ull);
        }
    return h;
}
static const char* dirty(Edge* e) {
    Record* r = e->outputs.v[0]->record;
    if (!r || !r->hash) return "no record";
    for (Node* o : e->outputs)
        if (!node_time(o)) return "output missing";
    const char* missing = nullptr;
    if (stamp(e, r, &missing) != r->hash) return missing ? missing : "command or inputs changed";
    return nullptr;
}
/* An edge is done: its consumers whose inputs are all done become ready, and without -KeepIntermediates
   each scratch input it was the last to read goes (POSIX delete, while the other commands run). */
static Vec<Edge*> ready;
static int done, failed;
static void release(Edge* e, bool wrote) {
    for (Node* o : e->outputs) {
        o->stated = o->stated && !wrote;
        o->fresh = o->fresh || wrote;
        if (wrote && !e->compile) relist(o->path); /* a compile writes only its object and depfile */
        for (Edge* c : o->consumers)
            if (c->needed && --c->pending == 0) ready.push(c);
    }
    for (Vec<Node*>* in : {&e->inputs, &e->order})
        for (Node* n : *in)
            if (n->uses && !--n->uses) remove_file(n->path);
}
/* A command ended: its post-steps (the image audit) run as part of it; then its output and its record. */
static void finish(Edge* e, int status, Buf* output) {
    for (int p = 0; !status && p < e->posts.n; ++p) status = run_to_end(*e->posts.v[p], e->cwd, output);
    if (e->rsp && !config.keep) remove_file(e->rsp);
    ++done;
    int64_t ms = now_ms() - e->duration;
    if (config.verbose || status || output->n)
        say("[%d/%d] %s (%lld.%02lld s)\n", done, needed_edges.n, e->label, ms / 1000, ms % 1000 / 10);
    if (output->n) write_error(output->s, output->n);
    if (status) {
        say("build: failed (%d): %s\n", status, join_command(e->args));
        failed = 1;
        return;
    }
    Record* r = record(e->outputs.v[0]);
    r->duration = ms;
    if (e->depfile) read_depfile(r, e->depfile);
    /* An object with the same bytes keeps its time, so what reads it does not run again (restat). */
    bool same = e->old_time && content_hash(e->outputs.v[0]->path) == e->old_hash &&
                set_file_time(e->outputs.v[0]->path, e->old_time);
    /* =stamp_identity writes the client it reads: the stamp takes the time the file has now. */
    if (e->args.v[0][0] == '=')
        for (Node* n : e->inputs) n->stated = false, n->fresh = true;
    const char* missing = nullptr;
    r->hash = stamp(e, r, &missing);
    release(e, !same);
}
/* Test cases: at most 16 at once (Linux: --jobs), one per lock. A case fails on a status but 0 and SKIP, at
   its timeout, or when its output reports a main-thread stack overrun; it never counts as done. */
static int tests_running, tests_passed, tests_skipped, tests_failed;
static int64_t tests_since, tests_ms;
static bool startable(Edge* e, Edge** running, int active) {
    if (!e->test) return true;
    if (tests_running >= (elf() ? config.jobs : 16)) return false;
    for (int i = 0; i < active; ++i)
        if (e->test->lock && running[i]->test && running[i]->test->lock &&
            same(e->test->lock, running[i]->test->lock))
            return false;
    return true;
}
#if defined(_WIN32)
/* Waits for and holds the session's mutex Local\name (released at exit); says why it waits. */
static void hold_mutex(const char* name, const char* waiting) {
    ULONG session = *(const ULONG*)(__readgsqword(0x60) + 0x2C0); /* PEB SessionId (x64) */
    wchar_t* path = wide(session ? fmt("\\Sessions\\%u\\BaseNamedObjects\\%s", session, name)
                                 : fmt("\\BaseNamedObjects\\%s", name));
    USHORT bytes = 0;
    while (path[bytes / 2]) bytes += 2;
    UNICODE_STRING text = {bytes, bytes, path};
    OBJECT_ATTRIBUTES attributes = object(&text, 0x80 /* OBJ_OPENIF */);
    HANDLE mutex = nullptr;
    LARGE_INTEGER now = {};
    NtCreateMutant(&mutex, 0x1F0001 /* MUTANT_ALL_ACCESS */, &attributes, FALSE);
    if (NtWaitForMultipleObjects(1, &mutex, 1, FALSE, &now) == 0x102 /* STATUS_TIMEOUT */) {
        say("build: %s\n", waiting);
        NtWaitForMultipleObjects(1, &mutex, 1, FALSE, nullptr);
    }
}
#else
/* Waits for and holds the lock of the file at path (flock, released at exit); says why it waits. */
static void hold_lock(const char* path, const char* waiting) {
    long fd = sys_open(path, kOpenWriteOnly | kOpenCreate | kOpenCloseOnExec, 0644);
    if (fd >= 0 && sys_flock((int)fd, 2 | 4 /* LOCK_EX | LOCK_NB */) < 0) {
        say("build: %s\n", waiting);
        sys_flock((int)fd, 2);
    }
}
#endif
static void start_test(Edge* e, Child* c) {
    if (!tests_running++) {
        /* One test run at a time on the machine: the GPU, the audio endpoint, the focus. */
        static bool held;
        const char* waiting = "waiting for the MaiCord test run of another build directory";
#if defined(_WIN32)
        if (!held) hold_mutex("MaiCordTestRun", waiting);
#else
        if (!held) hold_lock(fmt("%s/.maicord-linux-test.lock", env("HOME")), waiting);
#endif
        held = true;
        tests_since = now_ms();
    }
    c->env = &e->test->env;
    c->deadline = now_ms() + 1000 * (int64_t)e->test->timeout;
}
static void finish_test(Edge* e, int status, bool stopped, Buf* output) {
    Test* t = e->test;
    int64_t now = now_ms(), ms = now - e->duration;
    if (!--tests_running) tests_ms += now - tests_since;
    ++done;
    record(e->outputs.v[0])->duration = ms;
    release(e, false);
    /* The test profile goes at once, but a kept Linux run keeps it (XDG_CACHE_HOME: faster GPU cases). */
    if (!elf() || !config.keep) remove_tree(t->profile);
    bool overrun = output->n && find(output->s, "FAIL main-thread stack over");
    if (t->pass) status = !glob_match(t->pass, output->n ? output->s : "");
    if (!stopped && !overrun && t->skip && status == t->skip) {
        ++tests_skipped;
        say("test %s: skipped\n", t->name);
    } else if (stopped || status || overrun) {
        ++tests_failed;
        say("test %s: failed (%s) after %lld.%02lld s: %s\n", t->name,
            stopped   ? "timeout"
            : overrun ? "stack overrun"
                      : fmt("status %d", status),
            ms / 1000, ms % 1000 / 10, join_command(e->args));
        if (output->n) write_error(output->s, output->n);
    } else ++tests_passed;
}
static int run_edges() {
    list_directories();
    /* Weight: the edge's run time (the last run's, else a compile 10 ms per KB of source, a mostly-LTO link
       a sixth of the compiles behind it, a test 1 s and one of ${long_tests} a little more, anything else
       0.1 s) plus the heaviest chain behind it. While an LTO link of 10 s or more runs (the client's), a
       third of the jobs run: the link takes 44 s beside 5 commands, 48 s beside 17. Other long commands
       (Zap's compiles of 20 s and more) do not hold the others back. */
    Words* long_tests = variables.get("long_tests");
    for (Edge* e : needed_edges) { /* inputs first: the compile time behind each edge (work) */
        Record* r = e->outputs.v[0]->record;
        int64_t size = 0, behind = 0, guess = e->test ? 1000 : 100, objects = 0, lto = 0;
        for (Node* n : e->inputs)
            if (Edge* p = n->producer; p && p->needed) {
                behind += p->work;
                objects += p->compile;
                for (int k = 0; p->compile && k < p->args.n; ++k) lto += same(p->args.v[k], "-flto");
            }
        if (e->compile && file_time(e->inputs.v[0]->path, &size)) guess = size / 100;
        if (2 * lto > objects && !starts(e->outputs.v[0]->path, config.tree)) guess = behind / 6;
        for (int k = 0; e->test && long_tests && k < long_tests->n; ++k)
            if (same(long_tests->v[k], e->test->name)) guess = 1000 + long_tests->n - k;
        e->weight = r && r->duration ? r->duration : guess;
        e->heavy = !e->test && 2 * lto > objects && e->weight >= 10000;
        e->work = behind + (e->compile ? e->weight : 0);
    }
    for (int i = needed_edges.n - 1; i >= 0; --i) {
        Edge* e = needed_edges.v[i];
        int64_t behind = 0;
        for (Node* o : e->outputs)
            for (Edge* c : o->consumers)
                if (c->needed && c->weight > behind) behind = c->weight;
        e->weight += behind;
    }
    for (Edge* e : needed_edges) {
        for (Vec<Node*>* in : {&e->inputs, &e->order})
            for (Node* n : *in)
                if (n->producer && n->producer->needed) {
                    ++e->pending;
                    n->uses += !config.keep && n->producer->scratch;
                }
        if (!e->pending) ready.push(e);
    }
    Child children[64];
    Edge* running[64];
    int active = 0, ran = 0, heavy = 0;
    static Buf output;
    while (ready.n || active) {
        while (ready.n && active < (heavy ? config.jobs / 3 : config.jobs) && !failed) {
            int best = -1;
            for (int i = 0; i < ready.n; ++i)
                if ((best < 0 || ready.v[i]->weight > ready.v[best]->weight) &&
                    startable(ready.v[i], running, active))
                    best = i;
            if (best < 0) break;
            Edge* e = ready.v[best];
            ready.v[best] = ready.v[--ready.n];
            const char* why = dirty(e);
            if (!why) {
                ++done;
                release(e, false);
                continue;
            }
            if (config.verbose) say("build: %s (%s)\n", e->label, why);
            record(e->outputs.v[0])->hash = 0; /* until it succeeds, the edge stays dirty */
            if ((e->old_time = config.keep && e->compile ? node_time(e->outputs.v[0]) : 0))
                e->old_hash = content_hash(e->outputs.v[0]->path);
            for (Node* o : e->outputs) {
                if (!e->test) make_parent(o->path);
                if (e->replace) remove_file(o->path);
            }
            if (e->rsp) write_file(e->rsp, e->rsp_content, len(e->rsp_content));
            e->duration = now_ms();
            ++ran;
            Child* c = &children[active];
            *c = {};
            c->output_path = fmt("%s/out/%d.txt", config.tree, ran);
            if (e->test) start_test(e, c);
            if (e->args.v[0][0] == '=') { /* a builtin, a test case's too (=android_test) */
                output.n = 0;
                int status = run_to_end(e->args, e->cwd, &output);
                e->test ? finish_test(e, status, false, &output) : finish(e, status, &output);
                continue;
            }
            if (!start_child(c, e->args, e->cwd)) die("cannot start %s", e->args.v[0]);
            running[active++] = e;
            heavy += e->heavy;
        }
        if (!active) break;
        int status, i = wait_child(children, active, &status);
        Edge* e = running[i];
        bool stopped = children[i].stopped;
        read_output(&children[i], &output);
        children[i] = children[--active];
        running[i] = running[active];
        heavy -= e->heavy;
        e->test ? finish_test(e, status, stopped, &output) : finish(e, status, &output);
    }
    if (!failed && done < needed_edges.n) die("%d commands wait for each other", needed_edges.n - done);
    say("build: %d of %d commands ran\n", ran, needed_edges.n);
    return failed ? -1 : ran;
}

/* The release identity: the version and commit from tools/release/maicord_release.py identity, else the
   project version with the updater off; the publisher keys of the updater and the catalog. */
static char* env_or(const char* name, char* fallback) {
    char* v = env(name);
    return v ? v : fallback;
}
static char* first(const char* name) {
    Words* v = variable(name);
    return v->n ? v->v[0] : (char*)"";
}
/* The output of a command, run again only when key changes: TREE/<name>.txt holds the key, + or - for its
   status and the output. */
static char* cached_run(const char* name, uint64_t key, Words& args) {
    char *path = fmt("%s/%s.txt", config.tree, name), *text = read_file(path), *head = fmt("%llx\n", key);
    if (key && text && starts(text, head)) return text[len(head)] == '+' ? text + len(head) + 1 : nullptr;
    Buf out = {};
    int status = run_to_end(args, config.source, &out);
    if (status && out.n) write_error(out.s, out.n);
    char* record = fmt("%s%c%s", head, status ? '-' : '+', status || !out.s ? "" : out.s);
    write_file(path, record, len(record));
    return status ? nullptr : out.s ? out.s : dup("");
}
static uint64_t mix(uint64_t h, const char* s) { return s ? hash(s, h) * 31 : h * 31 + 1; }
/* The source's HEAD file, its git directory (a worktree's own) and the common one; null without .git. */
static char* git_head(char** dir, char** common) {
    char* link = read_file(*dir = fmt("%s/.git", config.source));
    if (link && starts(link, "gitdir: ")) *dir = dup_n(link + 8, span_not(link + 8, "\r\n"));
    char *shared = read_file(fmt("%s/commondir", *dir)), *head = read_file(fmt("%s/HEAD", *dir));
    *common = shared ? fmt("%s/%.*s", *dir, (int)span_not(shared, "\r\n"), shared) : *dir;
    return head;
}
/* HEAD and the tags, read from .git without starting git (0, never cached, when there is no .git). */
static uint64_t git_key() {
    char *dir, *common, *head = git_head(&dir, &common);
    if (!head) return 0;
    uint64_t h = mix(1, head);
    if (starts(head, "ref: "))
        h = mix(h, read_file(fmt("%s/%.*s", common, (int)span_not(head + 5, "\r\n"), head + 5)));
    h = mix(h, read_file(fmt("%s/packed-refs", common)));
    for (char* tag : list_dir(fmt("%s/refs/tags", common)))
        h = mix(mix(h, tag), read_file(fmt("%s/refs/tags/%s", common, tag)));
    return h;
}
/* The value of key in the section of a git config text ("[remote \"origin\"]"), else null */
static char* git_config(char* text, const char* section, const char* key) {
    bool in = false;
    for (char *line = text, *next; line && *line; line = next) {
        size_t n = span_not(line, "\r\n");
        next = line + n + (line[n] != 0);
        char* p = blanks(line);
        if (*p == '[') in = starts(p, section) && p[len(section)] == ']';
        else if (in && starts(p, key) && *(p = blanks(p + len(key))) == '=') {
            p = blanks(p + 1);
            return dup_n(p, (size_t)(line + n - p));
        }
    }
    return nullptr;
}
/* revision: ${revision} and ${repository}, the source's commit (HEAD) and the URL of the remote of its
   branch's upstream, else origin's (LLVM's VCS headers), read from .git without starting git. */
static void revision() {
    char *dir, *common, *head = git_head(&dir, &common), *commit = head, *url = nullptr;
    if (head) head[span_not(head, "\r\n")] = 0;
    char* config_text = head ? read_file(fmt("%s/config", common)) : nullptr;
    char* remote = (char*)"origin";
    if (head && starts(head, "ref: ")) {
        char *ref = head + 5, *packed = read_file(fmt("%s/packed-refs", common)), *at;
        if ((commit = read_file(fmt("%s/%s", common, ref)))) commit[span_not(commit, "\r\n")] = 0;
        else if (packed && (at = find(packed, fmt(" %s\n", ref))) && at - packed >= 40)
            commit = dup_n(at - 40, 40);
        char* branch = starts(ref, "refs/heads/") ? ref + 11 : nullptr;
        char* upstream = branch && config_text
                             ? git_config(config_text, fmt("[branch \"%s\"", branch), "remote")
                             : nullptr;
        if (upstream) remote = upstream;
    }
    if (config_text) url = git_config(config_text, fmt("[remote \"%s\"", remote), "url");
    set_word("revision", commit ? commit : "");
    set_word("repository", url ? url : "");
}
/* The names and modification times of the files under dir. */
static uint64_t files_key(const char* dir, uint64_t h) {
    Vec<int64_t> times = {};
    Words names = list_dir(dir, &times);
    for (int i = 0; i < names.n; ++i) {
        char* full = fmt("%s/%s", dir, names.v[i]);
        if (ends(full, "/")) {
            full[len(full) - 1] = 0;
            h = files_key(full, h);
        } else h = mix(mix(h, full), fmt("%lld", times.v[i]));
    }
    return h;
}
static void identity() {
    char *version = env_or("MAICORD_UPDATE_VERSION", (char*)""),
         *commit = env_or("MAICORD_UPDATE_COMMIT", (char*)"");
    char* repository = env_or("MAICORD_UPDATE_REPOSITORY", first("update_repository"));
    char* key = env_or("MAICORD_UPDATE_PUBLIC_KEY", first("update_public_key"));
    if (tag_active("no_updater", -1, 0)) repository = key = (char*)"";
    if (!*version) {
        Words args = {};
        add_words(&args, first("python"), "-B", "tools/release/maicord_release.py", "identity",
                  "--repository", ".", nullptr);
        char* out = cached_run("identity", git_key() * 31 + (uint64_t)file_time(absolute(args.v[2])), args);
        char *v = out ? find(out, "version=") : nullptr, *c = out ? find(out, "commit=") : nullptr;
        if (v) {
            version = dup_n(v + 8, span_not(v + 8, "\r\n"));
            if (c && !*commit) commit = dup_n(c + 7, span_not(c + 7, "\r\n"));
        } else {
            say("build: no git build identity: the updater is off\n");
            repository = key = (char*)"";
        }
    }
    if (!*version) version = first("project_version");
    char* p = version;
    int64_t major = parse_number(&p), minor = *p == '.' ? (++p, parse_number(&p)) : -1;
    int64_t patch = *p == '.' ? (++p, parse_number(&p)) : -1, dev = 999;
    if (starts(p, "-dev.")) p += 5, dev = parse_number(&p);
    if (minor < 0 || patch < 0) die("bad version %s", version);
    int64_t number = ((major * 1000 + minor) * 1000 + patch) * 1000 + dev;
    set_word("update_number", fmt("%lld", number));
    set_word("update_version", version); /* the APK's versionName; versionCode is the number */
    bool android = same(config.system, "android");
    if (android && number > 2100000000) die("%s has no Android versionCode: %lld", version, number);
    Words *commits = make<Words>(), *defines = make<Words>(), *catalog = make<Words>();
    if (*commit) commits->push(commit);
    variables.at("update_commit") = commits;
    defines->push(fmt("MAICORD_UPDATE_REPOSITORY=\"%s\"", repository));
    defines->push(fmt("MAICORD_UPDATE_PUBLIC_KEY=\"%s\"", key));
    /* Linux: whether the release channels carry the Linux packages (MAICORD_LINUX_RELEASES) */
    if (same(config.system, "linux"))
        defines->push(fmt("MAICORD_LINUX_UPDATES_PUBLISHED=%d",
                          same(env_or("MAICORD_LINUX_RELEASES", (char*)""), "true")));
    /* Only an APK signed with the release key whose certificate this names updates itself. */
    if (android)
        defines->push(fmt("MAICORD_UPDATE_ANDROID_CERTIFICATE=\"%s\"",
                          env_or("MAICORD_UPDATE_ANDROID_CERTIFICATE", (char*)"")));
    variables.at("update_defines") = defines;
    const char* names[] = {"REPOSITORY", "PUBLIC_KEY", "NEXT_PUBLIC_KEY"};
    const char* rules[] = {"catalog_repository", "catalog_public_key", "catalog_next_public_key"};
    for (int i = 0; i < 3; ++i)
        catalog->push(fmt("MAICORD_PLUGIN_CATALOG_%s=\"%s\"", names[i],
                          env_or(fmt("MAICORD_PLUGIN_CATALOG_%s", names[i]), first(rules[i]))));
    variables.at("catalog_defines") = catalog;
}

/* configure IN OUT: IN with each @name@ replaced by the variable's words. */
static void configure_file(const char* in, const char* out) {
    char* text = read_file(absolute(in));
    if (!text) die("cannot read %s", in);
    Buf b = {};
    for (char* p = text; *p;) {
        char* end = p[0] == '@' ? find_char(p + 1, '@') : nullptr;
        char* name = end && end > p + 1 ? dup_n(p + 1, (size_t)(end - p - 1)) : nullptr;
        if (name && !find_any(name, " \n")) {
            for (char* w : *variable(name)) b.put(w);
            p = end + 1;
        } else b.put(*p++);
    }
    write_file(out, b.s ? b.s : "", b.n);
}

/* test TARGET|- [ENTRY symbol] [TIMEOUT s] [LABELS label...] [LOCK name] [ENV NAME=value...] [SKIP status]
   [DISABLED NAME] [PASS pattern] [CLIENT] [DEPENDS target...] CASE name [argument...] [CASE ...]...: test
   cases that run TARGET's image with each case's arguments; with -, a case's words are its whole command.
   ENTRY names the member of a bundle the cases run (MAICORD_TEST_ENTRY). ENV NAME= unsets NAME. DISABLED:
   run only when the variable NAME is set (and not 0). PASS: the case passes when its output matches the
   glob pattern, whatever its status. CLIENT cases run after the default targets (the client). */
static void define_test(const Words& words) {
    Test proto = {}, *row = nullptr;
    Target* bundle = same(words.v[0], "-") ? nullptr : target(words.v[0]);
    proto.target = bundle ? words.v[0] : nullptr;
    Words* part = nullptr;
    for (int i = 1; i < words.n; ++i) {
        char* w = words.v[i];
        if (same(w, "CASE") && i + 1 < words.n) {
            row = make<Test>();
            *row = proto;
            row->name = words.v[++i];
            tests.push(row);
            part = &row->command;
        } else if (row) part->push(w);
        else if (same(w, "ENTRY") && i + 1 < words.n && bundle && bundle->bundle) {
            bool known = false;
            for (char* e : bundle->entries) known = known || same(e, words.v[i + 1]);
            if (!known) bundle->entries.push(words.v[i + 1]);
            proto.env.push(fmt("MAICORD_TEST_ENTRY=%s", words.v[++i]));
        } else if (same(w, "TIMEOUT") && i + 1 < words.n) proto.timeout = (int)parse_number(&words.v[++i]);
        else if (same(w, "SKIP") && i + 1 < words.n) proto.skip = (int)parse_number(&words.v[++i]);
        else if (same(w, "LOCK") && i + 1 < words.n) proto.lock = words.v[++i];
        else if (same(w, "DISABLED") && i + 1 < words.n) proto.disabled = words.v[++i];
        else if (same(w, "PASS") && i + 1 < words.n) proto.pass = words.v[++i];
        else if (same(w, "CLIENT")) proto.client = 1;
        else if (same(w, "LABELS")) part = &proto.labels;
        else if (same(w, "ENV")) part = &proto.env;
        else if (same(w, "DEPENDS")) part = &proto.depends;
        else if (part) part->push(w);
        else die("test %s: unexpected %s", words.v[0], w);
    }
}

/* The format of the rules this tool reads: rules that need a newer tool say so (format N) */
static const int kRulesFormat = 1;
static void define_precompiled(const Words& words) {
    Parts p = split(words);
    Precompiled* c = make<Precompiled>();
    c->owner = target(p.part[kHead].v[0]);
    c->header = p.part[kHead].v[1];
    char* stub = fmt("%s/obj/%s/precompiled.cpp", config.tree, c->owner->name);
    write_file(stub, "", 0);
    c->stub = source(stub);
    for (char* w : *variable("precompile_create")) c->object = c->object || find(w, "$pch");
    c->pch = c->object ? fmt("%s/obj/%s/precompiled.pch", config.tree, c->owner->name)
                       : object_path(c->owner, c->stub);
    for (char* f : source_words(p.part[kExclude])) expand_braces(&c->exclude, f);
    Vec<Source*> sources = {};
    sources.push(c->stub);
    sources.add(c->owner->sources);
    c->owner->sources = sources;
    precompiled.at(c->owner->name) = c;
    for (char* user : p.part[kTargets]) precompiled.at(target(user)->name) = c;
}
static Words defaults;
static void evaluate() {
    int skip[64] = {}, depth = 0;
    for (Statement* st : statements) {
        char* word = st->tokens.v[0];
        if (same(word, "if")) {
            char* cond = st->tokens.v[1];
            int negate = cond[0] == '!';
            ++depth;
            skip[depth] = skip[depth - 1] || tag_active(cond + negate, -1, 0) == negate;
            continue;
        }
        if (same(word, "else")) {
            skip[depth] = skip[depth - 1] || !skip[depth];
            continue;
        }
        if (same(word, "end")) {
            --depth;
            continue;
        }
        if (skip[depth]) continue;
        Words words = expand_all(st->tokens, 1, -1, 0);
        if (same(word, "set") || same(word, "append")) {
            Words* v = make<Words>();
            if (word[0] == 'a') v->add(*variable(words.v[0]));
            for (int j = 1; j < words.n; ++j) v->push(words.v[j]);
            variables.at(words.v[0]) = v;
        } else if (same(word, "flags")) contract_flags.add(words);
        else if (same(word, "includes")) contract_includes.add(words);
        else if (same(word, "link")) contract_link.add(words);
        else if (same(word, "defines")) contract_defines.add(words);
        else if (same(word, "library")) define_target(LIBRARY, words);
        else if (same(word, "objects")) define_target(OBJECTS, words);
        else if (same(word, "program")) define_target(PROGRAM, words);
        else if (same(word, "bundle")) { /* a test program that runs the member MAICORD_TEST_ENTRY names */
            Target* t = define_target(PROGRAM, words);
            t->traits |= TEST;
            t->entry = (char*)"maicord_test_bundle_entry";
            t->bundle = 1;
        } else if (same(word,
                        "twin")) { /* twin LIBRARY SOURCE...: more sources of the library's test twin */
            Words* v = make<Words>();
            Vec<Source*> known = {};
            for (int j = 1; j < words.n; ++j) v->push(words.v[j]);
            for (char* pattern : source_words(*v)) add_sources(&known, pattern);
            variables.at(fmt("twin:%s", words.v[0])) = v;
        } else if (same(word, "test")) define_test(words);
        else if (same(word, "import")) define_target(IMPORT, words);
        else if (same(word, "options")) apply_options(words);
        else if (same(word, "generate")) define_generator(words);
        else if (same(word, "copy")) define_copy(words);
        else if (same(word, "stubs")) define_stubs(words);
        else if (same(word, "configure")) configure_file(words.v[0], words.v[1]);
        else if (same(word, "identity")) identity();
        else if (same(word, "revision")) revision();
        else if (same(word, "precompile")) define_precompiled(words);
        else if (same(word, "format")) { /* format N: the rules need a tool of format N */
            char* number = words.v[0];
            if (parse_number(&number) > kRulesFormat)
                die("%s:%d: the rules need format %s of the build tool, which reads format %d", st->file,
                    st->line, words.v[0], kRulesFormat);
        } else if (same(word, "default")) defaults.add(words);
        else if (same(word, "check")) {
            Parts p = split(words);
            Words* command = make<Words>();
            *command = p.part[kRun];
            target(p.first(kHead))->posts.push(command);
        } else if (same(word, "pch")) { /* pch TARGET HEADER [EXACT] [minimum] [TARGETS target...] */
            Words args = {}, users = {};
            Parts p = split(words);
            bool exact = false;
            int minimum = 1;
            for (int i = 2; i < p.part[kHead].n; ++i)
                if (same(p.part[kHead].v[i], "EXACT")) exact = true;
                else minimum = (int)parse_number(&p.part[kHead].v[i]);
            users.push(words.v[0]);
            users.add(p.part[kTargets]);
            add_words(&args, "=application_state_sources", config.source, nullptr);
            uint64_t key = files_key(fmt("%s/src/app", config.source),
                                     (uint64_t)file_time(absolute("tools/build.cpp")));
            plan_pch(users, words.v[1], cached_run("pch", key, args), exact, minimum);
        } else die("%s:%d: unknown statement %s", st->file, st->line, word);
    }
}

static void read_rules_tree(const char* path) {
    int start = statements.n;
    read_rules(path);
    /* include FILE: the statements of FILE in its place */
    for (int i = start; i < statements.n; ++i) {
        Statement* st = statements.v[i];
        if (!same(st->tokens.v[0], "include")) continue;
        Vec<Statement*> rest = {};
        for (int j = i + 1; j < statements.n; ++j) rest.push(statements.v[j]);
        statements.n = i;
        read_rules_tree(fmt("%s/%s", config.rules, st->tokens.v[1]));
        int resume = statements.n;
        statements.add(rest);
        i = resume - 1;
    }
}

static void write_compile_commands() {
    Buf b = {};
    b.put("[\n");
    bool first_entry = true;
    for (Edge* e : needed_edges) {
        if (!e->compile) continue;
        b.put(first_entry ? "" : ",\n");
        first_entry = false;
        b.put("{\"directory\": \"");
        b.put(e->cwd);
        b.put("\", \"command\": \"");
        for (char* p = join_command(e->args); *p; ++p) {
            if (*p == '\\' || *p == '"') b.put('\\');
            b.put(*p);
        }
        b.put("\", \"file\": \"");
        b.put(e->inputs.v[0]->path);
        b.put("\"}");
    }
    b.put("\n]\n");
    write_file(fmt("%s/compile_commands.json", config.tree), b.s, b.n);
}

static char* normalize(const char* path) {
    char* r = dup(path);
    for (char* p = r; *p; ++p)
        if (*p == '\\') *p = '/';
    size_t n = len(r);
    if (n > 1 && r[n - 1] == '/') r[n - 1] = 0;
    return r;
}
/* An option of AGENTS.md's table in either spelling (-TestNames or --test-names): name is the word in
   lowercase without its dashes. */
static bool is_option(const char* arg, const char* name) {
    if (*arg != '-') return false;
    for (; *arg; ++arg)
        if (*arg != '-' && (*arg | 32) != *name++) return false;
    return !*name;
}
/* The words of a comma-separated list (-TestNames a,b). */
static void add_list(Words* to, char* list) {
    for (char* p = list; *p; p += *p == ',') {
        size_t n = span_not(p, ",");
        if (n) to->push(dup_n(p, n));
        p += n;
    }
}

static int64_t started;
static void phase(const char* name) {
    if (config.times) say("build: %s at %lld ms\n", name, now_ms() - started);
}
/* The cases -Test runs (-TestNames: only those; never one excluded by name, label or shard, nor a showcase
   one unless named): never up to date, waiting for every test image, run in ${test_directory} (else the
   tree). A case's profile is TREE/test-profile/N (N its place by name); on Linux OUT/test-profile/NAME. */
static void plan_tests(Words* requested) {
    Vec<Edge*> cases = {};
    Words client = *requested;
    int index = 0;
    sort(tests.v, tests.n, [](Test* a, Test* b) { return compare(a->name, b->name) < 0; });
    /* The src/ compiles of the test programs alike but for their include directories (Linux) */
    counting = elf();
    for (int i = 0; counting && i < targets.cap; ++i)
        if (Target* t = targets.values[i];
            targets.keys[i] && t->traits & TEST && !t->shared && t->kind != OBJECTS)
            for (Source* s : t->sources)
                if (kind_of(s->path) == CXX && s->owner && starts(s->path, "src/"))
                    ++alike.at(alike_key(s, compile_command(t, s, "")));
    counting = false;
    Words* core = variables.get("test_shard_core");
    for (char* name : config.test_names) {
        bool known = false;
        for (Test* t : tests) known = known || same(name, t->name);
        if (!known) die("unknown test %s", name);
    }
    for (Test* t : tests) {
        bool run = !config.test_names.n, in_core = false;
        ++index;
        for (char* name : config.test_names) run = run || same(name, t->name);
        for (char* name : config.exclude_names) run = run && !same(name, t->name);
        for (int k = 0; config.shard && core && k < core->n; ++k)
            in_core = in_core || same(core->v[k], t->name);
        if (config.shard) run = run && in_core == same(config.shard, "core");
        for (char* label : t->labels) {
            run = run && (config.test_names.n || !same(label, "showcase"));
            for (char* skip : config.skip_labels) run = run && !same(label, skip);
        }
        /* DISABLED NAME: only when NAME is set and not 0; --dump lists the case anyway. */
        char* enabled = t->disabled ? env(t->disabled) : nullptr;
        if (t->disabled && (!enabled || !*enabled || same(enabled, "0")) && !config.dump) continue;
        if (!run) continue;
        /* -SkipClient without a client and without -ClientWaitSeconds: the cases that use it do not run */
        if (t->client && config.skip_client && !config.client_wait && !file_time(config.client)) {
            if (config.test_names.n) die("no %s for %s: run without -SkipClient", config.client, t->name);
            say("build: no %s: %s does not run (a run without -SkipClient builds it)\n", config.client,
                t->name);
            continue;
        }
        /* 20 s at most, unless an integration test asks for more, times -TestTimeoutScale */
        int integration = 0;
        for (char* label : t->labels) integration |= same(label, "integration");
        if (!t->timeout || (t->timeout > 20 && !integration)) t->timeout = 20;
        t->timeout *= config.scale;
        Words env = {};
        env.add(t->env);
        env.push((char*)"PYTHONDONTWRITEBYTECODE=1");
        char* profile = nullptr;
        if (elf()) {
            /* Private data, state and cache directories and no Secret Service, unless the case sets them */
            profile = t->profile = fmt("%s/test-profile/%s", config.out, t->name);
            const char* own[] = {
                "XDG_DATA_HOME=", "XDG_STATE_HOME=", "XDG_CACHE_HOME=", "MAICORD_SECRET_SERVICE="};
            const char* value[] = {profile, fmt("%s/state", profile), fmt("%s/cache", profile), "off"};
            for (int k = 0; k < 4; ++k) {
                bool set = false;
                for (char* v : t->env) set = set || starts(v, own[k]);
                if (!set) env.push(fmt("%s%s", own[k], value[k]));
            }
        } else {
            profile = t->profile = fmt("%s/test-profile/%d", config.tree, index);
            bool local = false;
            for (char* v : t->env) local = local || starts(v, "LOCALAPPDATA=");
            add_words(&env, fmt("TEMP=%s", native(fmt("%s/Temp", profile))),
                      fmt("TMP=%s", native(fmt("%s/Temp", profile))),
                      fmt("MAICORD_UI_PROBE_CAPTURE_DIR=%s", config.capture ? native(config.capture) : ""),
                      nullptr);
            if (!local) env.push(fmt("LOCALAPPDATA=%s", native(fmt("%s/Local", profile))));
            make_dirs(fmt("%s/Temp", profile));
            make_dirs(fmt("%s/Local", profile));
        }
        Edge* e = tree_edge(fmt("%s/tests/%s", config.tree, t->name), nullptr, t->name);
        if (Words* directory = variables.get("test_directory")) e->cwd = directory->v[0];
        e->test = t;
        if (t->target) {
            Target* image = target(t->target);
            plan_target(image);
            e->inputs.push(image->edge->outputs.v[0]);
            /* ${test_runner}: the command that runs the image elsewhere (Android: =android_test) */
            if (Words* runner = variables.get("test_runner")) e->args.add(*runner);
            e->args.push(image->edge->outputs.v[0]->path);
        }
        e->args.add(t->command);
        for (char* name : t->depends) {
            plan_target(target(name));
            e->inputs.push(target(name)->edge->outputs.v[0]);
        }
        for (char* name : client)
            if (Node* n = nodes.get(name); n && t->client) e->order.push(n);
        t->env = env;
        cases.push(e);
        requested->push(e->outputs.v[0]->path);
    }
    if (!cases.n) die("no test case matches the selection");
    /* -ClientWaitSeconds: the cases wait for the client after every test image (CI copies it in). */
    if (config.client_wait) {
        Edge* wait =
            tree_edge(fmt("%s/client.waited", config.tree), nullptr, (char*)"waiting for the client");
        add_words(&wait->args, "=wait_for", config.client, fmt("%d", config.client_wait), nullptr);
        for (Edge* e : cases) e->order.push(wait->outputs.v[0]);
        cases.push(wait);
    }
    for (int i = 0; i < targets.cap; ++i)
        if (Target* t = targets.values[i];
            targets.keys[i] && t->traits & TEST && t->kind == PROGRAM && t->edge)
            for (Edge* e : cases) e->order.push(t->edge->outputs.v[0]);
    /* ${test_audit} FILE IMAGE...: one check of the test programs the cases run, FILE written when they
       passed; none when no case runs one (--test-shard core) */
    Words* audit = variables.get("test_audit");
    Edge* e = audit ? tree_edge(fmt("%s/test_images.audited", config.tree), nullptr, (char*)"test images")
                    : nullptr;
    if (e) {
        e->args.add(*audit);
        e->args.push(e->outputs.v[0]->path);
        for (Test* t : tests)
            if (Target* image = t->profile && t->target ? target(t->target) : nullptr;
                image && !image->shared) {
                Node* n = image->edge->outputs.v[0];
                bool known = false;
                for (Node* i : e->inputs) known = known || i == n;
                if (!known) e->inputs.push(n), e->args.push(n->path);
            }
        if (e->inputs.n) requested->push(e->outputs.v[0]->path);
    }
}
/* The LLVM bin directory: MAICORD_LLVM_BIN, else the pin of tools/llvm_toolchain.json (--pin) in cache. The
   pinned release, wherever it is unpacked (ROOT/TAG/bin: CI puts its bin directory in MAICORD_LLVM_BIN),
   gets the pinned fork's options of rules/build.txt. False when it has no driver. */
static bool find_llvm(const char* cache, const char* driver) {
    char *at,
        *pin = read_file(config.pin ? config.pin : fmt("%s/tools/llvm_toolchain.json", config.source));
    char* tag = pin && (at = find(pin, "\"tag\"")) && (at = find_char(at + 5, '"')) ? at + 1 : nullptr;
    if (tag) tag[span_not(tag, "\"")] = 0;
    if (!config.llvm && (at = env("MAICORD_LLVM_BIN")) && *at)
        config.llvm = at; /* -LlvmBin, else the variable */
    if (!config.llvm && tag) config.llvm = fmt("%s/%s/bin", cache, tag);
    if (!config.llvm || !file_time(fmt("%s/%s", config.llvm, driver))) return false;
    config.llvm = normalize(config.llvm);
    if (tag && ends(config.llvm, fmt("/%s/bin", tag))) config.options.push((char*)"fork");
    return true;
}
#if defined(_WIN32)
/* s as a counted UTF-16 string in wide()'s buffer which */
static UNICODE_STRING text_of(const char* s, int which) {
    wchar_t* w = wide(s, which);
    USHORT n = 0;
    while (w[n / 2]) n += 2;
    return {n, n, w};
}
static void set_env(const char* name, const char* value) {
    UNICODE_STRING n = text_of(name, 0), v = text_of(value, 1);
    RtlSetEnvironmentVariable(nullptr, &n, &v);
}
/* Renames a file, the running image too, over the file at to. */
static bool rename_file(const char* from, const char* to) {
    static wchar_t name[32768];
    UNICODE_STRING target = nt_name(to, name);
    char* info = (char*)alloc(24 + target.Length); /* FILE_RENAME_INFORMATION */
    info[0] = 1;                                   /* ReplaceIfExists */
    *(ULONG*)(info + 16) = target.Length;
    memcpy(info + 20, target.Buffer, target.Length);
    HANDLE h = open_file(object_of(from), DELETE, FILE_OPEN, 0);
    IO_STATUS_BLOCK io;
    bool ok =
        h && NtSetInformationFile(h, &io, info, 24 + target.Length, 10 /* FileRenameInformation */) >= 0;
    if (h) NtClose(h);
    return ok;
}
/* Whether the dotted version a is below b (System.Version's order) */
static bool older(char* a, char* b) {
    while (*a || *b) {
        int64_t x = parse_number(&a), y = parse_number(&b);
        if (x != y) return x < y;
        a += *a == '.', b += *b == '.';
    }
    return false;
}
/* The Android SDK: ANDROID_HOME, else C:/Android: its newest build-tools (${android_build_tools}),
   android-36's android.jar (${android_platform}), platform-tools after PATH; java and keytool from PATH. */
static void enter_android_environment() {
    char *sdk = normalize(env_or("ANDROID_HOME", (char*)"C:/Android")), *tools = nullptr;
    for (char* name : list_dir(fmt("%s/build-tools", sdk))) /* by the version before any -suffix */
        if ((name[len(name) - 1] = 0,
             !tools || older(dup_n(tools, span_not(tools, "-")), dup_n(name, span_not(name, "-")))))
            tools = name;
    char* platform = fmt("%s/platforms/android-36/android.jar", sdk);
    if (!tools) die("no build-tools in %s/build-tools (ANDROID_HOME)", sdk);
    if (!file_time(platform)) die("the APK needs %s (sdkmanager platforms;android-36)", platform);
    /* The APK trusts the system's certificate authorities alone: no network security configuration, trust
       anchors or certificates in android/. */
    Words files = {};
    walk(fmt("%s/android/", config.source), &files);
    for (char* file : files)
        if (char* text = ends(file, ".xml") ? read_file(file) : nullptr;
            text && (find(text, "networkSecurityConfig") || find(text, "<trust-anchors") ||
                     find(text, "<certificates")))
            die("the APK must trust only the system's certificate authorities: %s", file);
    set_word("android_build_tools", fmt("%s/build-tools/%s", sdk, tools));
    set_word("android_platform", platform);
    set_env("PATH", fmt("%s;%s\\platform-tools", env("PATH"), native(sdk)));
}
/* The build environment without vswhere: the newest MSVC toolset (ProgramData's instance states), the
   newest Windows SDK under KitsRoot10, the LLVM bin directory, for Android its SDK; false if one lacks. */
static bool enter_build_environment() {
    char *msvc = nullptr, *version = nullptr, *kits = nullptr, *sdk = nullptr, *root, *text, *at, *end;
    for (char* instance :
         list_dir(root = fmt("%s/Microsoft/VisualStudio/Packages/_Instances", env("ProgramData")))) {
        if (!(text = read_file(fmt("%s/%sstate.json", root, instance))) ||
            !(at = find(text, "\"installationPath\":\"")))
            continue;
        Buf path = {};
        for (at += 20; *at && *at != '"'; ++at) path.put(*at == '\\' ? *++at : *at);
        char* tools = read_file(fmt("%s/VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt", path.s));
        if (tools && (tools[span_not(tools, "\r\n ")] = 0, !version || older(version, tools)))
            version = tools, msvc = fmt("%s\\VC\\Tools\\MSVC\\%s", path.s, tools);
    }
    UNICODE_STRING key =
        text_of("\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots", 0);
    UNICODE_STRING value = text_of("KitsRoot10", 1);
    OBJECT_ATTRIBUTES attributes = object(&key);
    HANDLE h = nullptr;
    ULONG got = 0, data[1024] = {}; /* KEY_VALUE_PARTIAL_INFORMATION: the type, the size, then the data */
    if (NtOpenKey(&h, 1 /* KEY_QUERY_VALUE */, &attributes) >= 0 &&
        NtQueryValueKey(h, &value, 2 /* KeyValuePartialInformation */, data, sizeof data - 2, &got) >= 0)
        kits = narrow((wchar_t*)(data + 3), data[2] - 2);
    if (h) NtClose(h);
    for (end = kits ? kits + len(kits) : nullptr; end && end > kits && end[-1] == '\\';) *--end = 0;
    for (char* name : kits ? list_dir(fmt("%s/Include", kits)) : Words{})
        if ((name[len(name) - 1] = 0, file_time(fmt("%s/Include/%s/um/winsdkver.h", kits, name))) &&
            file_time(fmt("%s/Lib/%s/um/x64/kernel32.lib", kits, name)) && (!sdk || older(sdk, name)))
            sdk = name;
    if (!msvc || !sdk || !find_llvm(fmt("%s/MaiCord-toolchain", env("LOCALAPPDATA")), "clang.exe"))
        return false;
    config.msvc = normalize(msvc); /* ${msvc}: the toolset's directory (its ml64) */
    set_env("PATH", fmt("%s;%s\\bin\\%s\\x64;%s", native(config.llvm), kits, sdk, env("PATH")));
    set_env("INCLUDE", fmt("%s\\include;%s\\Include\\%s\\ucrt;%s\\Include\\%s\\um;%s\\Include\\%s\\shared;"
                           "%s\\Include\\%s\\winrt",
                           msvc, kits, sdk, kits, sdk, kits, sdk, kits, sdk));
    set_env("LIB",
            fmt("%s\\lib\\x64;%s\\Lib\\%s\\ucrt\\x64;%s\\Lib\\%s\\um\\x64", msvc, kits, sdk, kits, sdk));
    if (same(config.system, "android")) enter_android_environment();
    return true;
}
#else
/* The toolchain cache: MAICORD_TOOLCHAIN_CACHE, else ${XDG_CACHE_HOME:-~/.cache}/maicord-toolchain
   (tools/build.sh fetches the pinned toolchain into it). */
static char* toolchain_cache() {
    if (char* cache = env("MAICORD_TOOLCHAIN_CACHE")) return cache;
    char* xdg = env("XDG_CACHE_HOME");
    return xdg && *xdg ? fmt("%s/maicord-toolchain", xdg) : fmt("%s/.cache/maicord-toolchain", env("HOME"));
}
static bool rename_file(const char* from, const char* to) { return sys_rename(from, to) >= 0; }
#endif
#if !defined(MAICORD_BUILD_TOOL_KEY)
#define MAICORD_BUILD_TOOL_KEY 0 /* the first compile: tools/build.cmd, tools/build.sh */
#endif
#if !defined(MAICORD_BUILD_TOOL_SOURCE)
#define MAICORD_BUILD_TOOL_SOURCE 0 /* a tool not built by Zap's rules (${tool_source}) */
#endif
/* The options of the tool's compile on Linux. A Windows tool also compiles a Linux tool with them, for the
   cases of a Linux -Test (run_cases_in_wsl). */
static const char linux_tool_options[] =
    "-Oz -std=c++23 -nostdinc -ffreestanding -fms-extensions -fno-exceptions -fno-rtti "
    "-fno-stack-protector -fno-vectorize -fno-slp-vectorize -fno-unroll-loops -Wall -Wextra -fuse-ld=lld "
    "-nostdlib -static";
/* The build-tool directory of the toolchain cache, for every checkout (%LOCALAPPDATA%/MaiCord-toolchain,
   ~/.cache/maicord-toolchain) */
static char* tool_cache() {
#if defined(_WIN32)
    return normalize(fmt("%s/MaiCord-toolchain/build-tool", env("LOCALAPPDATA")));
#else
    return fmt("%s/build-tool", toolchain_cache());
#endif
}
/* The headers of the tool: the include directory beside --tool's source, else the checkout's */
static char* tool_include() {
    return config.tool ? fmt("%.*s/include", (int)(find_last(config.tool, '/') - config.tool), config.tool)
                       : fmt("%s/include", config.source);
}
/* tools/build.cpp (--tool) and the headers it includes, in include order. Their text goes into key, and
   without carriage returns into source (a checkout with CRLF line ends has the same source). */
static Words tool_files(uint64_t* key, uint64_t* source) {
    Words files = {};
    Map<bool> seen = {};
    files.push(config.tool ? config.tool : fmt("%s/tools/build.cpp", config.source));
    *source = 1469598103934665603ull;
    for (int i = 0; i < files.n; ++i) {
        size_t n = 0;
        char* text = read_file(files.v[i], &n);
        if (!text) die("cannot read %s", files.v[i]);
        *key = hash_n(text, n, *key);
        for (size_t at = 0, end; at < n; at = end + 1) {
            for (end = at; end < n && text[end] != '\r';) ++end;
            *source = hash_n(text + at, end - at, *source);
        }
        for (char* spelling : directives(files.v[i])) {
            char* path = resolve(files.v[i], spelling);
            if (!input_time(path)) path = fmt("%s/%s", tool_include(), spelling);
            if (spelling != stop_directive && !seen.get(path)) seen.at(path) = true, files.push(path);
        }
    }
    return files;
}
/* tools/build.cpp (--tool) and the headers it includes, compiled with these options by this clang, cached
   by their hash in tool_cache() as KEY followed by suffix. Returns that path, or nullptr when KEY is this
   tool's, or when this is a toolchain's zap-build (Zap's rules: MAICORD_BUILD_TOOL_SOURCE) of the same
   source. */
static char* compile_tool(const char* options, const char* suffix) {
    Words flags = {};
    for (const char* p = options; *p; p += *p == ' ') {
        size_t n = span_not(p, " ");
        flags.push(dup_n(p, n));
        p += n;
    }
    uint64_t key = hash(config.llvm), source;
    for (char* flag : flags) key = hash(flag, key);
    Words files = tool_files(&key, &source), args = {};
    if (key == MAICORD_BUILD_TOOL_KEY || source == MAICORD_BUILD_TOOL_SOURCE) return nullptr;
    char *cache = tool_cache(), *cached = fmt("%s/%llx%s", cache, key, suffix);
    char* fresh = fmt("%s.%u.tmp", cached, (unsigned)now_ms());
    make_dirs(fmt("%s/out", config.tree)); /* run_to_end's output */
    if (!file_time(cached)) {
        say("build: compiling the build tool\n");
        make_dirs(cache);
#if defined(_WIN32)
        args.push(fmt("%s/clang.exe", config.llvm));
#else
        args.push(fmt("%s/clang", config.llvm));
#endif
        args.add(flags);
        add_words(&args, "-I", tool_include(), fmt("-DMAICORD_BUILD_TOOL_KEY=0x%llxull", key), "-o", fresh,
                  files.v[0], nullptr);
        Buf out = {};
        int status = run_to_end(args, config.source, &out);
        write_error(out.s ? out.s : "", out.n);
        if (status || !rename_file(fresh, cached)) die("cannot compile the build tool");
    }
    return cached;
}
#if defined(_WIN32)
/* Runs a command with this tool's standard handles; returns its exit status. */
static int run_attached(Words& args) {
    static Buf line;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = standard_handle(0), si.hStdOutput = standard_handle(1),
    si.hStdError = standard_handle(2);
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(nullptr, wide(join_command(args, &line)), nullptr, nullptr, TRUE, 0, nullptr,
                        nullptr, &si, &pi))
        die("cannot start %s", args.v[0]);
    NtClose(pi.hThread);
    Child c = {};
    c.process = pi.hProcess;
    ++live_children;
    int status;
    wait_child(&c, 1, &status);
    return status;
}
#endif
/* The tool of this checkout (compile_tool). Another tool puts it in the tree as the launcher (and as
   launcher[.exe] in the cache, which tools/build.cmd and tools/build.sh run in a new build directory) and
   runs it in its place. The launchers have their own name: a tool from before they handed over first
   (build[.exe]) never starts again. Returns its exit status, or -1 when this tool is the one. */
static int run_checkout_tool(Words& given) {
    /* A checkout without the tool's source runs this one: a toolchain's prebuilt zap-build (its rules'
       format statement checks that it reads them) */
    if (!file_time(config.tool ? config.tool : fmt("%s/tools/build.cpp", config.source))) return -1;
#if defined(_WIN32)
    const char* exe = ".exe";
    char* cached = compile_tool(
        fmt("-Oz -std=c++23 -nostdinc -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector "
            "-mno-stack-arg-probe -fno-vectorize -fno-slp-vectorize -fno-unroll-loops -Wall -Wextra "
            "-fuse-ld=lld -nostdlib -Wl,%s,ntdll.lib,kernel32.lib",
            gnu_toolchain() ? "--entry=start,--subsystem=console" : "/entry:start,/subsystem:console"),
        exe);
#else
    const char* exe = "";
    char* cached = compile_tool(linux_tool_options, exe);
#endif
    char *cache = tool_cache(), *tool = fmt("%s/launcher%s", config.tree, exe);
#if defined(_WIN32)
    remove_file(fmt("%s/launcher.old.exe", config.tree));
    remove_file(fmt("%s/launcher.old.exe", cache));
#endif
    if (!cached) return -1;
    Words args = {};
    args.push(tool);
    args.add(given);
#if defined(_WIN32)
    /* A running image cannot be written but can be renamed: the next run deletes it. A launcher that holds
       these bytes stays, as other builds may run it. The tree's copy runs; the cache's spares a compile. */
    static Buf image;
    size_t n;
    if (!read_file(cached, &n, &image)) die("cannot read %s", cached);
    for (char* to : {tool, fmt("%s/launcher.exe", cache)}) {
        if (holds(to, image.s, n)) continue;
        rename_file(to, fmt("%.*s.old.exe", (int)len(to) - 4, to));
        if (!write_bytes(to, image.s, n) && to == tool) die("cannot write %s", tool);
    }
    return run_attached(args);
#else
    /* A copy renamed over the image: a running one keeps its own. The tree's tool runs in this process. */
    for (char* to : {tool, fmt("%s/launcher", cache)}) {
        char* copy = fmt("%s.%u.tmp", to, (unsigned)now_ms());
        if (!copy_file(cached, copy) || sys_chmod(copy, 0755) < 0 || !rename_file(copy, to))
            die("cannot write %s", to);
    }
    args.push(nullptr);
    sys_execve(tool, args.v, environment);
    die("cannot start %s", tool);
#endif
}
/* The end of a test run: its counts and time; the run's exit status. */
static int test_summary(int ran) {
    int64_t ms = tests_ms;
    say("build: tests: %d passed, %d skipped, %d failed in %lld.%02lld s\n", tests_passed, tests_skipped,
        tests_failed, ms / 1000, ms % 1000 / 10);
    bool late = config.deadline && ms > 1000 * (int64_t)config.deadline;
    if (late) say("build: the test suite took longer than %d s\n", config.deadline);
    return ran < 0 || tests_failed || late;
}
#if defined(_WIN32)
/* s for WSL: every path on a drive X: as /mnt/x; with names, the build directory as ${out} and the LLVM bin
   directory as ${llvm}. */
static char* for_wsl(const char* s, bool names) {
    const char* name[] = {"${out}", "${llvm}"};
    const char* path[] = {config.out, config.llvm};
    Buf b = {};
    for (const char* p = s; *p;) {
        int k = 0;
        while (names && k < 2 && !starts(p, path[k])) ++k;
        if (names && k < 2) b.put(name[k]), p += len(path[k]);
        else if ((*p | 32) >= 'a' && (*p | 32) <= 'z' && p[1] == ':' && p[2] == '/' &&
                 (p == s || find_char("=@ ,;", p[-1])))
            put_format(&b, "/mnt/%c", *p | 32), p += 2;
        else b.put(*p++);
    }
    return b.s ? b.s : dup("");
}
/* The cases of a Linux -Test, after the build: one wsl.exe (the distribution MAICORD_WSL_DISTRO, else the
   default one) runs this tool compiled for Linux with --run-cases TREE/cases.txt. Each case of that file
   has its name, timeout, SKIP status and lock, then its directory, profile, PASS pattern, environment and
   command; python is ${python} and the paths are for_wsl's. Returns the exit status of the run. */
static int run_cases_in_wsl(Vec<Edge*>& cases) {
    Buf b = {};
    put_format(&b, "source %s\nout %s\nlong_tests ", for_wsl(config.source, false),
               for_wsl(config.out, false));
    for (char* name : *variable("long_tests")) put_format(&b, "%s,", name);
    char* python = first("python");
    for (Edge* e : cases) {
        Test* t = e->test;
        put_format(&b, "\ncase %s %d %d %s\ncwd %s\nprofile %s", t->name, t->timeout, t->skip,
                   t->lock ? t->lock : "-", for_wsl(e->cwd, true), for_wsl(t->profile, true));
        if (t->pass) put_format(&b, "\npass %s", t->pass);
        for (char* v : t->env) put_format(&b, "\nenv %s", for_wsl(v, true));
        for (char* a : e->args)
            put_format(&b, "\narg %s", same(a, python) ? "${python}" : for_wsl(a, true));
    }
    b.put('\n');
    char *file = fmt("%s/cases.txt", config.tree),
         *runner = compile_tool(fmt("%s --target=x86_64-unknown-linux-gnu", linux_tool_options), "-linux");
    write_file(file, b.s, b.n);
    Words args = {};
    args.push((char*)"wsl.exe");
    if (char* distro = env("MAICORD_WSL_DISTRO"); distro && *distro)
        add_words(&args, "-d", distro, nullptr);
    add_words(&args, "--exec", for_wsl(runner, false), "--run-cases", for_wsl(file, false), nullptr);
    if (config.keep) args.push((char*)"-KeepIntermediates");
    if (config.verbose) args.push((char*)"-Verbose");
    return run_attached(args);
}
#else
/* A copy of the directory from at to, its files executable, but for the tree (build.cmd's ${out}/tree) */
static void copy_tree(const char* from, const char* to) {
    make_dirs(to);
    for (char* name : list_dir(from)) {
        char *source = fmt("%s/%s", from, name), *copy = fmt("%s/%s", to, name);
        if (ends(name, "/")) {
            source[len(source) - 1] = copy[len(copy) - 1] = 0;
            if (!same(name, "tree/")) copy_tree(source, copy);
        } else if (!copy_file(source, copy) || sys_chmod(copy, 0755) < 0) die("cannot copy %s", source);
    }
}
/* --run-cases FILE: the cases of a Linux -Test that a Windows tool built (run_cases_in_wsl), here in WSL,
   in this tool's tree ${XDG_CACHE_HOME:-~/.cache}/maicord-tests/HASH (HASH that of FILE's path; the tree
   keeps the run times that order the next run). ${out} is a copy of the build directory in the tree, made
   again each run and kept after it only with -KeepIntermediates (with its test profiles): on WSL's own file
   system the cases can make FIFOs (tls_smoke). The copy takes 0.5 s; the cases take as long as from the
   Windows drive (6.7 s). ${llvm} is the pinned LLVM of the toolchain cache, ${python} python3. */
static int run_cases(const char* file) {
    char* text = read_file(file);
    if (!text) die("cannot read %s", file);
    char* xdg = env("XDG_CACHE_HOME");
    config.tree =
        fmt("%s/maicord-tests/%llx", xdg && *xdg ? xdg : fmt("%s/.cache", env("HOME")), hash(file));
    config.out = fmt("%s/out", config.tree);
    set_word("out", config.out);
    set_word("python", "python3");
    Test* t = nullptr;
    Edge* e = nullptr;
    for (char *line = text, *next; *line; line = next) {
        if ((next = find_char(line, '\n'))) *next++ = 0;
        else next = line + len(line);
        char* value = line + span_not(line, " ");
        if (*value) *value++ = 0;
        Buf b = {};
        substitute(&b, value, value + len(value));
        char* v = b.s ? b.s : dup("");
        if (same(line, "source")) {
            config.source = v;
            if (!find_llvm(toolchain_cache(), "clang++"))
                say("build: no LLVM in %s: the cases that compile fail\n", toolchain_cache());
            set_word("llvm", config.llvm ? config.llvm : "");
        } else if (same(line, "out")) {
            remove_tree(config.out, [](const char* name) { return same(name, "test-profile/"); });
            copy_tree(v, config.out);
        } else if (same(line, "long_tests")) {
            add_list(variables.at("long_tests") = make<Words>(), v);
        } else if (same(line, "case")) {
            t = make<Test>();
            char* p = v + span_not(v, " ");
            t->name = dup_n(v, (size_t)(p - v));
            t->timeout = (int)parse_number(&p);
            t->skip = (int)parse_number(&p);
            while (*p == ' ') ++p;
            t->lock = same(p, "-") ? nullptr : p;
            e = tree_edge(fmt("%s/tests/%s", config.tree, t->name), nullptr, t->name);
            e->test = t;
            e->needed = 1;
            needed_edges.push(e);
        } else if (!e) die("damaged %s", file);
        else if (same(line, "cwd")) e->cwd = v;
        else if (same(line, "profile")) t->profile = v;
        else if (same(line, "pass")) t->pass = v;
        else if (same(line, "env")) t->env.push(v);
        else if (same(line, "arg")) e->args.push(v);
        else die("damaged %s", file);
    }
    config.test = 1;
    if (!config.jobs) config.jobs = processors();
    if (config.jobs > 64) config.jobs = 64;
    load_state();
    int ran = run_edges();
    save_state();
    if (!config.keep) remove_tree(config.out);
    return test_summary(ran);
}
#endif
static int run(Words& argv) {
    started = now_ms();
    Words requested = {};
    char* checkout = nullptr;
#if defined(_WIN32)
    config.system = (char*)"windows";
#else
    config.system = (char*)"linux";
#endif
    /* --checkout DIR first runs the checkout's own tool (run_checkout_tool), before the options are read: a
       launcher of any age hands the run to the tool that knows them. -Android and -System pick the tree;
       --out the build directory, --tool and --pin the tool's source and the toolchain pin of another layout
       than MaiCord's (Zap: utils/zap/build). */
    for (int i = 0; i < argv.n; ++i) {
        char* v = i + 1 < argv.n ? argv.v[i + 1] : nullptr;
        if (is_option(argv.v[i], "format")) { /* the newest rules format it reads (a toolchain's zap-build) */
            Buf b = {};
            put_format(&b, "%d\n", kRulesFormat);
            write_to(1, b.s, b.n);
            return 0;
        }
        if (is_option(argv.v[i], "android")) config.system = (char*)"android";
        else if (v && is_option(argv.v[i], "system")) config.system = v;
        else if (v && is_option(argv.v[i], "checkout")) checkout = normalize(v);
        else if (v && is_option(argv.v[i], "out")) config.out = normalize(v);
        else if (v && is_option(argv.v[i], "tool")) config.tool = normalize(v);
        else if (v && is_option(argv.v[i], "pin")) config.pin = normalize(v);
        else if (v && (is_option(argv.v[i], "llvm") || is_option(argv.v[i], "llvmbin")))
            config.llvm = normalize(v);
    }
#if defined(_WIN32)
    /* tools/build.cmd: the checkout's tool and environment, the tree in ../MaiCord-build/Release (Android:
       ../MaiCord-build/Android, Linux: ../MaiCord-build/Linux). 100 asks build.cmd for the toolchain. */
    if (checkout) {
        config.source = checkout;
        if (!config.out)
            config.out = fmt("%.*s/MaiCord-build/%s", (int)(find_last(checkout, '/') - checkout), checkout,
                             same(config.system, "android") ? "Android"
                             : same(config.system, "linux") ? "Linux"
                                                            : "Release");
        config.tree = fmt("%s/tree", config.out);
        if (!enter_build_environment()) return 100;
        if (int status = run_checkout_tool(argv); status >= 0) return status;
    }
#else
    /* tools/build.sh: the checkout's tool and toolchain, the client in MAICORD_LINUX_BUILD (~/mc-build) and
       the tree in it. 100 asks build.sh to fetch the toolchain. */
    if (checkout) {
        config.source = checkout;
        char* build = env("MAICORD_LINUX_BUILD");
        if (!config.out) config.out = build && *build ? normalize(build) : fmt("%s/mc-build", env("HOME"));
        config.tree = fmt("%s/tree", config.out);
        if (!find_llvm(toolchain_cache(), "clang++")) return 100;
        if (int status = run_checkout_tool(argv); status >= 0) return status;
    }
#endif
    for (int i = 0; i < argv.n; ++i) {
        char *a = argv.v[i], *v = i + 1 < argv.n ? argv.v[i + 1] : nullptr;
        auto with = [&](const char* name) { return is_option(a, name) && v && ++i; };
        if (with("source")) config.source = normalize(v);
        else if (with("checkout")) checkout = normalize(v);
        else if (with("tree")) config.tree = normalize(v);
        else if (with("out")) config.out = normalize(v);
        else if (with("llvm") || with("llvmbin")) config.llvm = normalize(v);
        else if (with("rules")) config.rules = normalize(v);
        else if (with("tool")) config.tool = normalize(v);
        else if (with("pin")) config.pin = normalize(v);
        else if (with("system")) config.system = v;
        else if (with("jobs")) config.jobs = (int)parse_number(&v);
        else if (with("option")) config.options.push(v);
        else if (with("dump")) config.dump = v;
        else if (with("testnames")) add_list(&config.test_names, v);
        else if (with("excludetestnames")) add_list(&config.exclude_names, v);
        else if (with("excludetestlabels")) add_list(&config.skip_labels, v);
        else if (with("testshard")) config.shard = v;
        else if (with("testdeadlineseconds")) config.deadline = (int)parse_number(&v);
        else if (with("testtimeoutscale")) config.scale = (int)parse_number(&v);
        else if (with("clientwaitseconds")) config.client_wait = (int)parse_number(&v);
        else if (with("probecapturedirectory")) config.capture = normalize(v);
        else if (with("runcases")) config.cases = v;
        else if (is_option(a, "test")) config.test = 1;
        else if (is_option(a, "skipclient")) config.skip_client = 1;
        else if (is_option(a, "keepintermediates")) config.keep = 1;
        else if (is_option(a, "verbose")) config.verbose = 1;
        else if (is_option(a, "times")) config.times = 1;
        else if (is_option(a, "android")) config.system = (char*)"android";
        else if (is_option(a, "testhooks")) config.options.push((char*)"hooks");
        else if (is_option(a, "noupdater")) config.options.push((char*)"no_updater");
        else if (is_option(a, "perfprobe")) config.options.push((char*)"perf_probe");
        else if (is_option(a, "startupprobe")) config.options.push((char*)"startup_probe");
        else if (a[0] == '-') die("unknown option %s (AGENTS.md lists them)", a);
        else requested.push(a);
    }
    if (!config.test && (config.test_names.n || config.exclude_names.n || config.shard ||
                         config.skip_client || config.client_wait || config.capture))
        die("-TestNames, -ExcludeTestNames, -TestShard, -SkipClient, -ClientWaitSeconds and "
            "-ProbeCaptureDirectory need -Test");
    if (config.test && (tag_active("hooks", -1, 0) || tag_active("perf_probe", -1, 0) ||
                        tag_active("startup_probe", -1, 0)))
        die("-TestHooks, -PerfProbe and -StartupProbe build without the tests");
    if (config.scale < 1) config.scale = 1;
    config.skip_client |= config.client_wait > 0;
    if (config.cases) {
#if defined(_WIN32)
        die("--run-cases runs in WSL");
#else
        return run_cases(config.cases);
#endif
    }
    /* --checkout DIR: the lock of the build directory (Windows: a session mutex named by its path) */
#if defined(_WIN32)
    if (checkout)
        hold_mutex(fmt("MaiCordBuild-%llx", hash(lowercase(native(config.out)))),
                   "waiting for another build of this directory");
#else
    if (checkout) {
        make_parent(config.out);
        hold_lock(fmt("%s.lock", config.out), "waiting for another build of this directory");
    }
#endif
    if (!config.source || !config.tree || !config.out || !config.llvm)
        die("needs --source, --tree, --out and --llvm");
    if (!config.rules) config.rules = fmt("%s/rules", config.source);
    if (config.keep) config.options.push((char*)"keep");
    if (config.test) config.options.push((char*)"testing");
#if defined(_WIN32)
    config.options.push((char*)"windows_host");
    if (!same(config.system, "windows")) config.options.push((char*)"cross");
#else
    if (!same(config.system, "linux")) config.options.push((char*)"cross");
#endif
    if (!config.jobs) config.jobs = processors();
    if (config.jobs > 64) config.jobs = 64;
    /* The suite's deadline: 20 s times -TestTimeoutScale on Windows; none on Linux */
    if (!config.deadline && !elf()) config.deadline = 20 * config.scale;
    if (config.capture) make_dirs(config.capture);
    make_dirs(fmt("%s/out", config.tree));
    make_dirs(fmt("%s/generated", config.tree));
    set_word("source", config.source);
    set_word("tree", config.tree);
    set_word("out", config.out);
    set_word("llvm", config.llvm);
    set_word("generated", fmt("%s/generated", config.tree));
    if (config.msvc) set_word("msvc", config.msvc);
    if (config.tool) { /* Zap's rules build the toolchain's zap-build with its source's hash (compile_tool) */
        uint64_t key = 0, source;
        tool_files(&key, &source);
        set_word("tool_source", fmt("0x%llxull", source));
    }
    read_rules_tree(fmt("%s/build.txt", config.rules));
    phase("read");
    evaluate();
    phase("evaluate");
    for (int i = 0; i < edges.n;
         ++i) /* a generator's TOOL: the image of a program, an input of its command */
        if (Edge* e = edges.v[i]; e->tool) {
            Target* t = target(e->tool);
            plan_target(t);
            e->args.v[0] = t->edge->outputs.v[0]->path;
            e->inputs.push(t->edge->outputs.v[0]);
        }
    /* The client (the first default target) links unless -SkipClient, or -TestNames names no case that uses
       it; the defaults that read it (the identity stamp) go with it. One that runs from the build directory
       is never replaced: a test run uses it as with -SkipClient. */
    bool link_client = !config.skip_client && !requested.n;
    Target* client = targets.get(defaults.v[0]);
    plan_target(client);
    config.client = client->edge->outputs.v[0]->path;
    if (link_client && config.test_names.n) {
        bool used = false;
        for (Test* t : tests)
            for (char* name : config.test_names) used = used || (t->client && same(name, t->name));
        if (!used) say("build: %s not linked: no named test uses it\n", config.client), link_client = false;
    }
    if (link_client && !config.dump && in_use(config.client)) {
        if (!config.test) die("%s runs: close it before a build replaces it", config.client);
        say("build: %s runs: the tests use it, as with -SkipClient\n", config.client);
        link_client = false, config.skip_client = 1;
    }
    Node* image = nodes.get(config.client);
    for (int i = 0, given = requested.n; !given && i < defaults.n; ++i) {
        Node* n = nodes.get(defaults.v[i]);
        bool reads = !i;
        for (Node* in : n && n->producer ? n->producer->inputs : Vec<Node*>{}) reads = reads || in == image;
        if (link_client || !reads) requested.push(defaults.v[i]);
    }
    for (char*& name : requested)
        if (Target* t = targets.get(name)) {
            plan_target(t);
            if (t->edge) name = t->edge->outputs.v[0]->path;
        }
    if (config.test) plan_tests(&requested);
    for (Edge* e : edges) {
        for (Vec<Node*>* in : {&e->inputs, &e->order})
            for (Node* n : *in) n->consumers.push(e);
        e->hash = command_hash(e->args, e->rsp_content ? hash(e->rsp_content) : 1);
        for (Words* post : e->posts) e->hash = command_hash(*post, e->hash * 31);
    }
    for (char* name : requested)
        if (Node* n = nodes.get(name); n && n->producer) need(n->producer);
    phase("plan");
    if (config.dump) {
        Buf b = {};
        for (Edge* e : needed_edges) {
            put_format(&b, "%s\n", join_command(e->args));
            if (e->rsp) b.put(e->rsp_content);
            if (Test* t = e->test) { /* its properties */
                put_format(&b, "test: %s timeout %d skip %d lock %s cwd %s labels", t->name, t->timeout,
                           t->skip, t->lock ? t->lock : "-", e->cwd);
                for (char* label : t->labels) put_format(&b, " %s", label);
                b.put(" env");
                for (char* v : t->env) put_format(&b, " %s", v);
                if (t->disabled) put_format(&b, " disabled %s", t->disabled);
                if (t->pass) put_format(&b, " pass %s", t->pass);
                b.put('\n');
            }
            for (Words* post : e->posts) put_format(&b, "post: %s\n", join_command(*post));
        }
        write_file(config.dump, b.s ? b.s : "", b.n);
        return 0;
    }
    /* A Linux -Test on Windows: the cases run in WSL after the build (run_cases_in_wsl). The scratch files
       they read (the test images) stay until then. */
    Vec<Edge*> cases = {};
#if defined(_WIN32)
    Vec<Node*> scratch = {};
    if (config.test && same(config.system, "linux")) {
        int kept = 0;
        for (Edge* e : needed_edges)
            if (e->test) {
                cases.push(e), e->needed = 0;
                for (Vec<Node*>* in : {&e->inputs, &e->order})
                    for (Node* n : *in)
                        if (!config.keep && n->producer && n->producer->scratch && !n->uses++)
                            scratch.push(n);
            } else needed_edges.v[kept++] = e;
        needed_edges.n = kept;
    }
#endif
    load_state();
    phase("load");
    int ran = run_edges(), wsl = 1;
#if defined(_WIN32)
    if (cases.n && ran >= 0) wsl = run_cases_in_wsl(cases);
    for (Node* n : scratch) remove_file(n->path);
#endif
    phase("run");
    if (ran) save_state(); /* a run with nothing to do changes neither the state nor the compile commands */
    phase("state");
    if (config.keep && (ran || !file_time(fmt("%s/compile_commands.json", config.tree))))
        write_compile_commands();
    /* the test profile goes (a kept Linux run keeps it) */
    if (config.test && (!elf() || !config.keep))
        remove_tree(fmt("%s/test-profile", elf() ? config.out : config.tree));
    if (!config.keep) {
        /* Leave the client, the runtime assets, this tool and its state (run times order the next run) */
        remove_tree(config.tree, [](const char* name) {
            return same(name, "state.txt") || same(name, "identity.txt") || same(name, "pch.txt") ||
                   starts(name, "launcher");
        });
        for (int i = 0; i < targets.cap; ++i)
            if (Target* t = targets.values[i];
                targets.keys[i] && t->traits & TEST && t->kind == PROGRAM && t->edge) {
                char* image = t->edge->outputs.v[0]->path;
                remove_file(image);
                *find_last(image, '/') = 0;
                if (!same(image, config.out)) remove_dir(image); /* a directory of test images (plugins) */
            }
    }
    phase("save");
#if defined(_WIN32)
    /* Windows Error Reporting's dumps of crashed test programs go; those of MaiCord.exe stay. */
    char* dumps = fmt("%s/CrashDumps", env("LOCALAPPDATA"));
    for (char* name : config.test ? list_dir(dumps) : Words{})
        if (glob_match("MaiCord?*.exe.*.dmp", name)) remove_file(fmt("%s/%s", dumps, name));
#endif
    if (cases.n) return ran < 0 || wsl;
    if (config.test) return test_summary(ran);
    return ran < 0;
}

/* The entry: the arguments without the program's name. */
#if defined(_WIN32)
extern "C" void start() {
    /* CommandLineToArgvW's rules: blanks separate; "..." keeps them; 2n backslashes before " are n and the
       quote toggles; 2n+1 are n and a literal quote. */
    Words args = {};
    unsigned characters = 0;
    const wchar_t* command_line = maicord::process_command_line(&characters);
    char* line = narrow(command_line, 2 * (size_t)characters);
    for (char* p = line;;) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        Buf arg = {};
        for (bool quoted = false; *p && (quoted || (*p != ' ' && *p != '\t')); ++p) {
            int slashes = 0;
            while (*p == '\\') ++p, ++slashes;
            if (*p == '"') {
                for (int i = 0; i < slashes / 2; ++i) arg.put('\\');
                if (slashes % 2) arg.put('"');
                else quoted = !quoted;
            } else {
                for (int i = 0; i < slashes; ++i) arg.put('\\');
                if (!*p) break;
                arg.put(*p);
            }
        }
        args.push(arg.s ? arg.s : dup(""));
    }
    Words rest = {};
    for (int i = 1; i < args.n; ++i) rest.push(args.v[i]);
    quit(run(rest));
}
#else
extern "C" [[noreturn]] void start_c(long* stack) {
    Words args = {};
    for (int i = 1; i < (int)stack[0]; ++i) args.push((char*)stack[1 + i]);
    environment = (char**)(stack + 1 + stack[0] + 1);
    quit(run(args));
}
asm(".globl _start\n_start:\n\txor %ebp, %ebp\n\tmov %rsp, %rdi\n\tand $-16, %rsp\n\tcall start_c\n");
#endif
