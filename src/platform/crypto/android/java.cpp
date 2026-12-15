#include "java.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace java {
namespace {

// Held only while the table loads.
SRWLOCK g_lock = SRWLOCK_INIT;
Java g_java;
volatile u32 g_ready;

enum ClassIndex : u8 {
#define MAICORD_JAVA_INDEX(member, name) kClass_##member,
    MAICORD_JAVA_CLASSES(MAICORD_JAVA_INDEX)
#undef MAICORD_JAVA_INDEX
    kClassCount
};

#define MAICORD_JAVA_NAME(member, name) name,
constexpr const char* const kClassNames[] = {MAICORD_JAVA_CLASSES(MAICORD_JAVA_NAME)};
#undef MAICORD_JAVA_NAME

struct Method {
    u8 type;
    bool is_static;
    const char* name;
    const char* signature;
};
#define MAICORD_JAVA_METHOD(member, type, name, signature, is_static)                                      \
    Method{kClass_##type, is_static, name, signature},
constexpr Method kMethods[] = {MAICORD_JAVA_METHODS(MAICORD_JAVA_METHOD)};
#undef MAICORD_JAVA_METHOD
constexpr u32 kMethodCount = sizeof(kMethods) / sizeof(kMethods[0]);
static_assert(kClassCount * sizeof(jclass) + kMethodCount * sizeof(jmethodID) + 2 * sizeof(jobject) ==
                  sizeof(Java),
              "one entry per member of Java, classes first, then methods, then the two constants");

jclass* classes_of(Java* java) noexcept { return reinterpret_cast<jclass*>(java); }

jobject constant(JNIEnv* env, jclass type, const char* name, const char* signature) noexcept {
    const jfieldID field = env->GetStaticFieldID(type, name, signature);
    jobject value = field ? env->GetStaticObjectField(type, field) : nullptr;
    if (jni_exception_clear(env) || !value) return nullptr;
    jobject global = env->NewGlobalRef(value);
    env->DeleteLocalRef(value);
    return global;
}

bool load(JNIEnv* env, Java* java) noexcept {
    jclass* classes = classes_of(java);
    for (u32 index = 0; index != kClassCount; ++index) {
        classes[index] = jni_class(env, kClassNames[index]);
        if (!classes[index]) return false;
    }
    auto* methods = reinterpret_cast<jmethodID*>(classes + kClassCount);
    for (u32 index = 0; index != kMethodCount; ++index) {
        const Method& method = kMethods[index];
        const JniMethod wanted{method.name, method.signature, method.is_static};
        if (!jni_methods(env, classes[method.type], &wanted, 1, methods + index)) return false;
    }
    java->mgf1_sha256 = constant(env, java->mgf1, "SHA256", "Ljava/security/spec/MGF1ParameterSpec;");
    java->psource_default =
        constant(env, java->psource, "DEFAULT", "Ljavax/crypto/spec/PSource$PSpecified;");
    return java->mgf1_sha256 && java->psource_default;
}

// Frees what a failed load made.
void unload(JNIEnv* env, Java* java) noexcept {
    jclass* classes = classes_of(java);
    for (u32 index = 0; index != kClassCount; ++index) {
        if (classes[index]) env->DeleteGlobalRef(classes[index]);
    }
    jni_drop(env, &java->mgf1_sha256);
    jni_drop(env, &java->psource_default);
    reset_value(java);
}

} // namespace

const Java* table(JNIEnv** env) noexcept {
    JNIEnv* current = jni_env();
    *env = current;
    if (!current) return nullptr;
    if (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE)) return &g_java;
    AcquireSRWLockExclusive(&g_lock);
    if (!g_ready) {
        if (load(current, &g_java)) __atomic_store_n(&g_ready, 1u, __ATOMIC_RELEASE);
        else unload(current, &g_java);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return g_ready ? &g_java : nullptr;
}

bool thrown_logged(JNIEnv* env, const Java& java, const char* component) noexcept {
    jthrowable error = env->ExceptionOccurred();
    if (!error) return false;
    env->ExceptionClear();
    auto* text = static_cast<jstring>(env->CallObjectMethod(error, java.to_string));
    const char* characters = jni_exception_clear(env) || !text ? nullptr : env->GetStringUTFChars(text, nullptr);
    log_write(LogLevel::warning, component, characters ? characters : "a Java exception without a text");
    if (characters) env->ReleaseStringUTFChars(text, characters);
    return true;
}

jobject instance(JNIEnv* env, jclass type, jmethodID get, const char* algorithm) noexcept {
    jstring name = env->NewStringUTF(algorithm);
    jobject made = name ? env->CallStaticObjectMethod(type, get, name) : nullptr;
    return jni_exception_clear(env) ? nullptr : made;
}

jbyteArray new_bytes(JNIEnv* env, ConstSlice<u8> bytes) noexcept {
    jbyteArray array = env->NewByteArray(static_cast<jsize>(bytes.count));
    if (jni_exception_clear(env) || !array) return nullptr;
    env->SetByteArrayRegion(array, 0, static_cast<jsize>(bytes.count),
                            reinterpret_cast<const jbyte*>(bytes.data));
    return array;
}

jobjectArray new_strings(JNIEnv* env, const Java& java, const char* const* strings, u32 count) noexcept {
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(count), java.string, nullptr);
    for (u32 index = 0; array && index != count; ++index) {
        jstring text = env->NewStringUTF(strings[index]);
        if (!text) array = nullptr;
        else env->SetObjectArrayElement(array, static_cast<jsize>(index), text);
    }
    return jni_exception_clear(env) ? nullptr : array;
}

u32 length(JNIEnv* env, jbyteArray array) noexcept {
    return array ? static_cast<u32>(env->GetArrayLength(array)) : 0;
}

void wipe(JNIEnv* env, jbyteArray array, u32 bytes) noexcept {
    if (!array || !bytes) return;
    // ART hands out the array itself here (it pins it), so no copy of the secret is left behind.
    void* data = env->GetPrimitiveArrayCritical(array, nullptr);
    if (data) {
        secure_clear_bytes(data, bytes);
        env->ReleasePrimitiveArrayCritical(array, data, 0);
    }
}

} // namespace java
} // namespace maicord
