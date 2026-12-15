#include "maicord/core/log.hpp"
#include "maicord/core/shared_library.hpp"
#include "gpu/gles/internal.hpp"

namespace maicord::gles {
// The libraries by their names on the system: Android's are the NDK's public libEGL.so and libGLESv3.so, which zygote
// has loaded already.
#if defined(__ANDROID__)
#define MAICORD_EGL_LIBRARY "libEGL.so"
#define MAICORD_GLES_LIBRARY "libGLESv3.so"
#else
#define MAICORD_EGL_LIBRARY "libEGL.so.1"
#define MAICORD_GLES_LIBRARY "libGLESv2.so.2"
#endif

namespace {

SharedLibrary g_egl_library;
SharedLibrary g_gles_library;

// The function tables as data: every name after the last, NUL terminated, in the order of the Api's members (the
// functions come first in each Api, the extension ones after them). The loader is one loop over them, not a lookup, a
// check and a log line of code per function.
#define MAICORD_EGL_NAME(result, name, arguments) #name "\0"
#define MAICORD_GLES_NAME(result, name, arguments) #name "\0"
constexpr char kEglNames[] = MAICORD_EGL_FUNCTIONS(MAICORD_EGL_NAME);
constexpr char kGlesNames[] = MAICORD_GLES_FUNCTIONS(MAICORD_GLES_NAME);
#undef MAICORD_EGL_NAME
#undef MAICORD_GLES_NAME
static_assert(shared_library_name_count(kEglNames) * sizeof(void*) <= sizeof(egl::Api) &&
              shared_library_name_count(kGlesNames) * sizeof(void*) <= sizeof(gl::Api));

void fail(const char* message) noexcept {
    log_write(LogLevel::error, "gpu", message);
    const char* detail = shared_library_error();
    if (detail) log_write(LogLevel::error, "gpu", detail);
}

// Fills the first `bytes` of `api` from `library` and logs "<lacks><name>" for the first function it does not have;
// false when any is missing.
__declspec(noinline) bool resolve(const SharedLibrary& library, void* api, usize bytes, const char* names,
                                  const char* lacks) noexcept {
    const char* missing = shared_library_resolve(library, api, bytes, names);
    if (missing) {
        char message[64];
        const u32 prefix = c_string_length(lacks);
        copy_bytes(message, lacks, prefix);
        copy_bytes(message + prefix, missing, c_string_length(missing) + 1);
        log_write(LogLevel::error, "gpu", message);
    }
    return !missing;
}

} // namespace

GpuStatus load_libraries(GpuDevice* device) noexcept {
    if (!shared_library_open(&g_egl_library, MAICORD_EGL_LIBRARY)) {
        fail(MAICORD_EGL_LIBRARY " is not available");
        return kGpuUnsupported;
    }
    if (!shared_library_open(&g_gles_library, MAICORD_GLES_LIBRARY)) {
        fail(MAICORD_GLES_LIBRARY " is not available");
        shared_library_close(&g_egl_library);
        return kGpuUnsupported;
    }
    device->egl_library = g_egl_library.handle;

    const bool egl_complete = resolve(g_egl_library, &device->egl, shared_library_name_count(kEglNames) * sizeof(void*),
                                      kEglNames, MAICORD_EGL_LIBRARY " lacks ");
    const bool complete = resolve(g_gles_library, &device->gl, shared_library_name_count(kGlesNames) * sizeof(void*),
                                  kGlesNames, MAICORD_GLES_LIBRARY " lacks ") &&
                          egl_complete;
    if (!complete) {
        unload_libraries(device);
        return kGpuUnsupported;
    }
    return kGpuOk;
}

void unload_libraries(GpuDevice* device) noexcept {
    shared_library_close(&g_gles_library);
    shared_library_close(&g_egl_library);
    device->egl_library = nullptr;
}

bool string_has_word(const char* list, const char* word) noexcept {
    if (!list) return false;
    const u32 length = c_string_length(word);
    while (*list) {
        while (*list == ' ') ++list;
        const char* end = list;
        while (*end && *end != ' ') ++end;
        if (static_cast<u32>(end - list) == length && bytes_equal(list, word, length)) return true;
        list = end;
    }
    return false;
}

// OpenGL ES 3 keeps the space-separated list of glGetString(GL_EXTENSIONS) (only desktop core profiles dropped it): one
// call per query, where glGetStringi takes one for each extension the driver has.
bool has_extension(const gl::Api& api, const char* name) noexcept {
    return string_has_word(reinterpret_cast<const char*>(api.glGetString(gl::kExtensions)), name);
}

} // namespace maicord::gles
