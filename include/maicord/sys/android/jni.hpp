#pragma once

// <jni.h>, declared as the NDK declares it for C++: the primitive and reference types, the function table
// of a JNIEnv (JNINativeInterface) and of a JavaVM (JNIInvokeInterface) entry by entry, and _JNIEnv's and
// _JavaVM's member functions, which call through the table (env->FindClass(name) is
// env->functions->FindClass(env, name)); a variadic call goes through its V entry. JNI_OnLoad is the image's own
// entry for System.loadLibrary; the VM creation functions are not declared: the app process has its VM already
// (maicord/core/android/jni.hpp caches it). The JNI_* macros are constants in namespace maicord.
// tools/check_android_abi.py compares both tables, the structures and JNI_OnLoad with the NDK's.

// The NDK's uint8_t, int8_t, uint16_t, int16_t, int32_t and int64_t on AArch64 (int64_t is long there).
typedef unsigned char jboolean;
typedef signed char jbyte;
typedef unsigned short jchar;
typedef short jshort;
typedef int jint;
typedef long jlong;
typedef float jfloat;
typedef double jdouble;
typedef jint jsize;

class _jobject {};
class _jclass : public _jobject {};
class _jstring : public _jobject {};
class _jarray : public _jobject {};
class _jobjectArray : public _jarray {};
class _jbooleanArray : public _jarray {};
class _jbyteArray : public _jarray {};
class _jcharArray : public _jarray {};
class _jshortArray : public _jarray {};
class _jintArray : public _jarray {};
class _jlongArray : public _jarray {};
class _jfloatArray : public _jarray {};
class _jdoubleArray : public _jarray {};
class _jthrowable : public _jobject {};

typedef _jobject* jobject;
typedef _jclass* jclass;
typedef _jstring* jstring;
typedef _jarray* jarray;
typedef _jobjectArray* jobjectArray;
typedef _jbooleanArray* jbooleanArray;
typedef _jbyteArray* jbyteArray;
typedef _jcharArray* jcharArray;
typedef _jshortArray* jshortArray;
typedef _jintArray* jintArray;
typedef _jlongArray* jlongArray;
typedef _jfloatArray* jfloatArray;
typedef _jdoubleArray* jdoubleArray;
typedef _jthrowable* jthrowable;
typedef _jobject* jweak;

struct _jfieldID;
typedef struct _jfieldID* jfieldID;
struct _jmethodID;
typedef struct _jmethodID* jmethodID;

typedef union jvalue {
    jboolean z;
    jbyte b;
    jchar c;
    jshort s;
    jint i;
    jlong j;
    jfloat f;
    jdouble d;
    jobject l;
} jvalue;

typedef enum jobjectRefType {
    JNIInvalidRefType = 0,
    JNILocalRefType = 1,
    JNIGlobalRefType = 2,
    JNIWeakGlobalRefType = 3
} jobjectRefType;

typedef struct {
    const char* name;
    const char* signature;
    void* fnPtr;
} JNINativeMethod;

struct _JNIEnv;
struct _JavaVM;
typedef _JNIEnv JNIEnv;
typedef _JavaVM JavaVM;

struct JNINativeInterface {
    void* reserved0;
    void* reserved1;
    void* reserved2;
    void* reserved3;
    jint (*GetVersion)(JNIEnv*);
    jclass (*DefineClass)(JNIEnv*, const char*, jobject, const jbyte*, jsize);
    jclass (*FindClass)(JNIEnv*, const char*);
    jmethodID (*FromReflectedMethod)(JNIEnv*, jobject);
    jfieldID (*FromReflectedField)(JNIEnv*, jobject);
    jobject (*ToReflectedMethod)(JNIEnv*, jclass, jmethodID, jboolean);
    jclass (*GetSuperclass)(JNIEnv*, jclass);
    jboolean (*IsAssignableFrom)(JNIEnv*, jclass, jclass);
    jobject (*ToReflectedField)(JNIEnv*, jclass, jfieldID, jboolean);
    jint (*Throw)(JNIEnv*, jthrowable);
    jint (*ThrowNew)(JNIEnv*, jclass, const char*);
    jthrowable (*ExceptionOccurred)(JNIEnv*);
    void (*ExceptionDescribe)(JNIEnv*);
    void (*ExceptionClear)(JNIEnv*);
    void (*FatalError)(JNIEnv*, const char*);
    jint (*PushLocalFrame)(JNIEnv*, jint);
    jobject (*PopLocalFrame)(JNIEnv*, jobject);
    jobject (*NewGlobalRef)(JNIEnv*, jobject);
    void (*DeleteGlobalRef)(JNIEnv*, jobject);
    void (*DeleteLocalRef)(JNIEnv*, jobject);
    jboolean (*IsSameObject)(JNIEnv*, jobject, jobject);
    jobject (*NewLocalRef)(JNIEnv*, jobject);
    jint (*EnsureLocalCapacity)(JNIEnv*, jint);
    jobject (*AllocObject)(JNIEnv*, jclass);
    jobject (*NewObject)(JNIEnv*, jclass, jmethodID, ...);
    jobject (*NewObjectV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jobject (*NewObjectA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jclass (*GetObjectClass)(JNIEnv*, jobject);
    jboolean (*IsInstanceOf)(JNIEnv*, jobject, jclass);
    jmethodID (*GetMethodID)(JNIEnv*, jclass, const char*, const char*);
    jobject (*CallObjectMethod)(JNIEnv*, jobject, jmethodID, ...);
    jobject (*CallObjectMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jobject (*CallObjectMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jboolean (*CallBooleanMethod)(JNIEnv*, jobject, jmethodID, ...);
    jboolean (*CallBooleanMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jboolean (*CallBooleanMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jbyte (*CallByteMethod)(JNIEnv*, jobject, jmethodID, ...);
    jbyte (*CallByteMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jbyte (*CallByteMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jchar (*CallCharMethod)(JNIEnv*, jobject, jmethodID, ...);
    jchar (*CallCharMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jchar (*CallCharMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jshort (*CallShortMethod)(JNIEnv*, jobject, jmethodID, ...);
    jshort (*CallShortMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jshort (*CallShortMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jint (*CallIntMethod)(JNIEnv*, jobject, jmethodID, ...);
    jint (*CallIntMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jint (*CallIntMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jlong (*CallLongMethod)(JNIEnv*, jobject, jmethodID, ...);
    jlong (*CallLongMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jlong (*CallLongMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jfloat (*CallFloatMethod)(JNIEnv*, jobject, jmethodID, ...);
    jfloat (*CallFloatMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jfloat (*CallFloatMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jdouble (*CallDoubleMethod)(JNIEnv*, jobject, jmethodID, ...);
    jdouble (*CallDoubleMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    jdouble (*CallDoubleMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    void (*CallVoidMethod)(JNIEnv*, jobject, jmethodID, ...);
    void (*CallVoidMethodV)(JNIEnv*, jobject, jmethodID, __builtin_va_list);
    void (*CallVoidMethodA)(JNIEnv*, jobject, jmethodID, const jvalue*);
    jobject (*CallNonvirtualObjectMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jobject (*CallNonvirtualObjectMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jobject (*CallNonvirtualObjectMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jboolean (*CallNonvirtualBooleanMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jboolean (*CallNonvirtualBooleanMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jboolean (*CallNonvirtualBooleanMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jbyte (*CallNonvirtualByteMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jbyte (*CallNonvirtualByteMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jbyte (*CallNonvirtualByteMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jchar (*CallNonvirtualCharMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jchar (*CallNonvirtualCharMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jchar (*CallNonvirtualCharMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jshort (*CallNonvirtualShortMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jshort (*CallNonvirtualShortMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jshort (*CallNonvirtualShortMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jint (*CallNonvirtualIntMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jint (*CallNonvirtualIntMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jint (*CallNonvirtualIntMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jlong (*CallNonvirtualLongMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jlong (*CallNonvirtualLongMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jlong (*CallNonvirtualLongMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jfloat (*CallNonvirtualFloatMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jfloat (*CallNonvirtualFloatMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jfloat (*CallNonvirtualFloatMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jdouble (*CallNonvirtualDoubleMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    jdouble (*CallNonvirtualDoubleMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    jdouble (*CallNonvirtualDoubleMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    void (*CallNonvirtualVoidMethod)(JNIEnv*, jobject, jclass, jmethodID, ...);
    void (*CallNonvirtualVoidMethodV)(JNIEnv*, jobject, jclass, jmethodID, __builtin_va_list);
    void (*CallNonvirtualVoidMethodA)(JNIEnv*, jobject, jclass, jmethodID, const jvalue*);
    jfieldID (*GetFieldID)(JNIEnv*, jclass, const char*, const char*);
    jobject (*GetObjectField)(JNIEnv*, jobject, jfieldID);
    jboolean (*GetBooleanField)(JNIEnv*, jobject, jfieldID);
    jbyte (*GetByteField)(JNIEnv*, jobject, jfieldID);
    jchar (*GetCharField)(JNIEnv*, jobject, jfieldID);
    jshort (*GetShortField)(JNIEnv*, jobject, jfieldID);
    jint (*GetIntField)(JNIEnv*, jobject, jfieldID);
    jlong (*GetLongField)(JNIEnv*, jobject, jfieldID);
    jfloat (*GetFloatField)(JNIEnv*, jobject, jfieldID);
    jdouble (*GetDoubleField)(JNIEnv*, jobject, jfieldID);
    void (*SetObjectField)(JNIEnv*, jobject, jfieldID, jobject);
    void (*SetBooleanField)(JNIEnv*, jobject, jfieldID, jboolean);
    void (*SetByteField)(JNIEnv*, jobject, jfieldID, jbyte);
    void (*SetCharField)(JNIEnv*, jobject, jfieldID, jchar);
    void (*SetShortField)(JNIEnv*, jobject, jfieldID, jshort);
    void (*SetIntField)(JNIEnv*, jobject, jfieldID, jint);
    void (*SetLongField)(JNIEnv*, jobject, jfieldID, jlong);
    void (*SetFloatField)(JNIEnv*, jobject, jfieldID, jfloat);
    void (*SetDoubleField)(JNIEnv*, jobject, jfieldID, jdouble);
    jmethodID (*GetStaticMethodID)(JNIEnv*, jclass, const char*, const char*);
    jobject (*CallStaticObjectMethod)(JNIEnv*, jclass, jmethodID, ...);
    jobject (*CallStaticObjectMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jobject (*CallStaticObjectMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jboolean (*CallStaticBooleanMethod)(JNIEnv*, jclass, jmethodID, ...);
    jboolean (*CallStaticBooleanMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jboolean (*CallStaticBooleanMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jbyte (*CallStaticByteMethod)(JNIEnv*, jclass, jmethodID, ...);
    jbyte (*CallStaticByteMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jbyte (*CallStaticByteMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jchar (*CallStaticCharMethod)(JNIEnv*, jclass, jmethodID, ...);
    jchar (*CallStaticCharMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jchar (*CallStaticCharMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jshort (*CallStaticShortMethod)(JNIEnv*, jclass, jmethodID, ...);
    jshort (*CallStaticShortMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jshort (*CallStaticShortMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jint (*CallStaticIntMethod)(JNIEnv*, jclass, jmethodID, ...);
    jint (*CallStaticIntMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jint (*CallStaticIntMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jlong (*CallStaticLongMethod)(JNIEnv*, jclass, jmethodID, ...);
    jlong (*CallStaticLongMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jlong (*CallStaticLongMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jfloat (*CallStaticFloatMethod)(JNIEnv*, jclass, jmethodID, ...);
    jfloat (*CallStaticFloatMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jfloat (*CallStaticFloatMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jdouble (*CallStaticDoubleMethod)(JNIEnv*, jclass, jmethodID, ...);
    jdouble (*CallStaticDoubleMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    jdouble (*CallStaticDoubleMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    void (*CallStaticVoidMethod)(JNIEnv*, jclass, jmethodID, ...);
    void (*CallStaticVoidMethodV)(JNIEnv*, jclass, jmethodID, __builtin_va_list);
    void (*CallStaticVoidMethodA)(JNIEnv*, jclass, jmethodID, const jvalue*);
    jfieldID (*GetStaticFieldID)(JNIEnv*, jclass, const char*, const char*);
    jobject (*GetStaticObjectField)(JNIEnv*, jclass, jfieldID);
    jboolean (*GetStaticBooleanField)(JNIEnv*, jclass, jfieldID);
    jbyte (*GetStaticByteField)(JNIEnv*, jclass, jfieldID);
    jchar (*GetStaticCharField)(JNIEnv*, jclass, jfieldID);
    jshort (*GetStaticShortField)(JNIEnv*, jclass, jfieldID);
    jint (*GetStaticIntField)(JNIEnv*, jclass, jfieldID);
    jlong (*GetStaticLongField)(JNIEnv*, jclass, jfieldID);
    jfloat (*GetStaticFloatField)(JNIEnv*, jclass, jfieldID);
    jdouble (*GetStaticDoubleField)(JNIEnv*, jclass, jfieldID);
    void (*SetStaticObjectField)(JNIEnv*, jclass, jfieldID, jobject);
    void (*SetStaticBooleanField)(JNIEnv*, jclass, jfieldID, jboolean);
    void (*SetStaticByteField)(JNIEnv*, jclass, jfieldID, jbyte);
    void (*SetStaticCharField)(JNIEnv*, jclass, jfieldID, jchar);
    void (*SetStaticShortField)(JNIEnv*, jclass, jfieldID, jshort);
    void (*SetStaticIntField)(JNIEnv*, jclass, jfieldID, jint);
    void (*SetStaticLongField)(JNIEnv*, jclass, jfieldID, jlong);
    void (*SetStaticFloatField)(JNIEnv*, jclass, jfieldID, jfloat);
    void (*SetStaticDoubleField)(JNIEnv*, jclass, jfieldID, jdouble);
    jstring (*NewString)(JNIEnv*, const jchar*, jsize);
    jsize (*GetStringLength)(JNIEnv*, jstring);
    const jchar* (*GetStringChars)(JNIEnv*, jstring, jboolean*);
    void (*ReleaseStringChars)(JNIEnv*, jstring, const jchar*);
    jstring (*NewStringUTF)(JNIEnv*, const char*);
    jsize (*GetStringUTFLength)(JNIEnv*, jstring);
    const char* (*GetStringUTFChars)(JNIEnv*, jstring, jboolean*);
    void (*ReleaseStringUTFChars)(JNIEnv*, jstring, const char*);
    jsize (*GetArrayLength)(JNIEnv*, jarray);
    jobjectArray (*NewObjectArray)(JNIEnv*, jsize, jclass, jobject);
    jobject (*GetObjectArrayElement)(JNIEnv*, jobjectArray, jsize);
    void (*SetObjectArrayElement)(JNIEnv*, jobjectArray, jsize, jobject);
    jbooleanArray (*NewBooleanArray)(JNIEnv*, jsize);
    jbyteArray (*NewByteArray)(JNIEnv*, jsize);
    jcharArray (*NewCharArray)(JNIEnv*, jsize);
    jshortArray (*NewShortArray)(JNIEnv*, jsize);
    jintArray (*NewIntArray)(JNIEnv*, jsize);
    jlongArray (*NewLongArray)(JNIEnv*, jsize);
    jfloatArray (*NewFloatArray)(JNIEnv*, jsize);
    jdoubleArray (*NewDoubleArray)(JNIEnv*, jsize);
    jboolean* (*GetBooleanArrayElements)(JNIEnv*, jbooleanArray, jboolean*);
    jbyte* (*GetByteArrayElements)(JNIEnv*, jbyteArray, jboolean*);
    jchar* (*GetCharArrayElements)(JNIEnv*, jcharArray, jboolean*);
    jshort* (*GetShortArrayElements)(JNIEnv*, jshortArray, jboolean*);
    jint* (*GetIntArrayElements)(JNIEnv*, jintArray, jboolean*);
    jlong* (*GetLongArrayElements)(JNIEnv*, jlongArray, jboolean*);
    jfloat* (*GetFloatArrayElements)(JNIEnv*, jfloatArray, jboolean*);
    jdouble* (*GetDoubleArrayElements)(JNIEnv*, jdoubleArray, jboolean*);
    void (*ReleaseBooleanArrayElements)(JNIEnv*, jbooleanArray, jboolean*, jint);
    void (*ReleaseByteArrayElements)(JNIEnv*, jbyteArray, jbyte*, jint);
    void (*ReleaseCharArrayElements)(JNIEnv*, jcharArray, jchar*, jint);
    void (*ReleaseShortArrayElements)(JNIEnv*, jshortArray, jshort*, jint);
    void (*ReleaseIntArrayElements)(JNIEnv*, jintArray, jint*, jint);
    void (*ReleaseLongArrayElements)(JNIEnv*, jlongArray, jlong*, jint);
    void (*ReleaseFloatArrayElements)(JNIEnv*, jfloatArray, jfloat*, jint);
    void (*ReleaseDoubleArrayElements)(JNIEnv*, jdoubleArray, jdouble*, jint);
    void (*GetBooleanArrayRegion)(JNIEnv*, jbooleanArray, jsize, jsize, jboolean*);
    void (*GetByteArrayRegion)(JNIEnv*, jbyteArray, jsize, jsize, jbyte*);
    void (*GetCharArrayRegion)(JNIEnv*, jcharArray, jsize, jsize, jchar*);
    void (*GetShortArrayRegion)(JNIEnv*, jshortArray, jsize, jsize, jshort*);
    void (*GetIntArrayRegion)(JNIEnv*, jintArray, jsize, jsize, jint*);
    void (*GetLongArrayRegion)(JNIEnv*, jlongArray, jsize, jsize, jlong*);
    void (*GetFloatArrayRegion)(JNIEnv*, jfloatArray, jsize, jsize, jfloat*);
    void (*GetDoubleArrayRegion)(JNIEnv*, jdoubleArray, jsize, jsize, jdouble*);
    void (*SetBooleanArrayRegion)(JNIEnv*, jbooleanArray, jsize, jsize, const jboolean*);
    void (*SetByteArrayRegion)(JNIEnv*, jbyteArray, jsize, jsize, const jbyte*);
    void (*SetCharArrayRegion)(JNIEnv*, jcharArray, jsize, jsize, const jchar*);
    void (*SetShortArrayRegion)(JNIEnv*, jshortArray, jsize, jsize, const jshort*);
    void (*SetIntArrayRegion)(JNIEnv*, jintArray, jsize, jsize, const jint*);
    void (*SetLongArrayRegion)(JNIEnv*, jlongArray, jsize, jsize, const jlong*);
    void (*SetFloatArrayRegion)(JNIEnv*, jfloatArray, jsize, jsize, const jfloat*);
    void (*SetDoubleArrayRegion)(JNIEnv*, jdoubleArray, jsize, jsize, const jdouble*);
    jint (*RegisterNatives)(JNIEnv*, jclass, const JNINativeMethod*, jint);
    jint (*UnregisterNatives)(JNIEnv*, jclass);
    jint (*MonitorEnter)(JNIEnv*, jobject);
    jint (*MonitorExit)(JNIEnv*, jobject);
    jint (*GetJavaVM)(JNIEnv*, JavaVM**);
    void (*GetStringRegion)(JNIEnv*, jstring, jsize, jsize, jchar*);
    void (*GetStringUTFRegion)(JNIEnv*, jstring, jsize, jsize, char*);
    void* (*GetPrimitiveArrayCritical)(JNIEnv*, jarray, jboolean*);
    void (*ReleasePrimitiveArrayCritical)(JNIEnv*, jarray, void*, jint);
    const jchar* (*GetStringCritical)(JNIEnv*, jstring, jboolean*);
    void (*ReleaseStringCritical)(JNIEnv*, jstring, const jchar*);
    jweak (*NewWeakGlobalRef)(JNIEnv*, jobject);
    void (*DeleteWeakGlobalRef)(JNIEnv*, jweak);
    jboolean (*ExceptionCheck)(JNIEnv*);
    jobject (*NewDirectByteBuffer)(JNIEnv*, void*, jlong);
    void* (*GetDirectBufferAddress)(JNIEnv*, jobject);
    jlong (*GetDirectBufferCapacity)(JNIEnv*, jobject);
    jobjectRefType (*GetObjectRefType)(JNIEnv*, jobject);
};

struct _JNIEnv {
    const JNINativeInterface* functions;

    jint GetVersion() { return functions->GetVersion(this); }
    jclass DefineClass(const char* a, jobject b, const jbyte* c, jsize d) {
        return functions->DefineClass(this, a, b, c, d);
    }
    jclass FindClass(const char* a) { return functions->FindClass(this, a); }
    jmethodID FromReflectedMethod(jobject a) { return functions->FromReflectedMethod(this, a); }
    jfieldID FromReflectedField(jobject a) { return functions->FromReflectedField(this, a); }
    jobject ToReflectedMethod(jclass a, jmethodID b, jboolean c) {
        return functions->ToReflectedMethod(this, a, b, c);
    }
    jclass GetSuperclass(jclass a) { return functions->GetSuperclass(this, a); }
    jboolean IsAssignableFrom(jclass a, jclass b) { return functions->IsAssignableFrom(this, a, b); }
    jobject ToReflectedField(jclass a, jfieldID b, jboolean c) {
        return functions->ToReflectedField(this, a, b, c);
    }
    jint Throw(jthrowable a) { return functions->Throw(this, a); }
    jint ThrowNew(jclass a, const char* b) { return functions->ThrowNew(this, a, b); }
    jthrowable ExceptionOccurred() { return functions->ExceptionOccurred(this); }
    void ExceptionDescribe() { functions->ExceptionDescribe(this); }
    void ExceptionClear() { functions->ExceptionClear(this); }
    void FatalError(const char* a) { functions->FatalError(this, a); }
    jint PushLocalFrame(jint a) { return functions->PushLocalFrame(this, a); }
    jobject PopLocalFrame(jobject a) { return functions->PopLocalFrame(this, a); }
    jobject NewGlobalRef(jobject a) { return functions->NewGlobalRef(this, a); }
    void DeleteGlobalRef(jobject a) { functions->DeleteGlobalRef(this, a); }
    void DeleteLocalRef(jobject a) { functions->DeleteLocalRef(this, a); }
    jboolean IsSameObject(jobject a, jobject b) { return functions->IsSameObject(this, a, b); }
    jobject NewLocalRef(jobject a) { return functions->NewLocalRef(this, a); }
    jint EnsureLocalCapacity(jint a) { return functions->EnsureLocalCapacity(this, a); }
    jobject AllocObject(jclass a) { return functions->AllocObject(this, a); }
    template <class... A> jobject NewObject(jclass a, jmethodID b, A... arguments) {
        return functions->NewObject(this, a, b, arguments...);
    }
    jobject NewObjectV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->NewObjectV(this, a, b, c);
    }
    jobject NewObjectA(jclass a, jmethodID b, const jvalue* c) {
        return functions->NewObjectA(this, a, b, c);
    }
    jclass GetObjectClass(jobject a) { return functions->GetObjectClass(this, a); }
    jboolean IsInstanceOf(jobject a, jclass b) { return functions->IsInstanceOf(this, a, b); }
    jmethodID GetMethodID(jclass a, const char* b, const char* c) {
        return functions->GetMethodID(this, a, b, c);
    }
    template <class... A> jobject CallObjectMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallObjectMethod(this, a, b, arguments...);
    }
    jobject CallObjectMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallObjectMethodV(this, a, b, c);
    }
    jobject CallObjectMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallObjectMethodA(this, a, b, c);
    }
    template <class... A> jboolean CallBooleanMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallBooleanMethod(this, a, b, arguments...);
    }
    jboolean CallBooleanMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallBooleanMethodV(this, a, b, c);
    }
    jboolean CallBooleanMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallBooleanMethodA(this, a, b, c);
    }
    template <class... A> jbyte CallByteMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallByteMethod(this, a, b, arguments...);
    }
    jbyte CallByteMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallByteMethodV(this, a, b, c);
    }
    jbyte CallByteMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallByteMethodA(this, a, b, c);
    }
    template <class... A> jchar CallCharMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallCharMethod(this, a, b, arguments...);
    }
    jchar CallCharMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallCharMethodV(this, a, b, c);
    }
    jchar CallCharMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallCharMethodA(this, a, b, c);
    }
    template <class... A> jshort CallShortMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallShortMethod(this, a, b, arguments...);
    }
    jshort CallShortMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallShortMethodV(this, a, b, c);
    }
    jshort CallShortMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallShortMethodA(this, a, b, c);
    }
    template <class... A> jint CallIntMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallIntMethod(this, a, b, arguments...);
    }
    jint CallIntMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallIntMethodV(this, a, b, c);
    }
    jint CallIntMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallIntMethodA(this, a, b, c);
    }
    template <class... A> jlong CallLongMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallLongMethod(this, a, b, arguments...);
    }
    jlong CallLongMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallLongMethodV(this, a, b, c);
    }
    jlong CallLongMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallLongMethodA(this, a, b, c);
    }
    template <class... A> jfloat CallFloatMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallFloatMethod(this, a, b, arguments...);
    }
    jfloat CallFloatMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallFloatMethodV(this, a, b, c);
    }
    jfloat CallFloatMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallFloatMethodA(this, a, b, c);
    }
    template <class... A> jdouble CallDoubleMethod(jobject a, jmethodID b, A... arguments) {
        return functions->CallDoubleMethod(this, a, b, arguments...);
    }
    jdouble CallDoubleMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        return functions->CallDoubleMethodV(this, a, b, c);
    }
    jdouble CallDoubleMethodA(jobject a, jmethodID b, const jvalue* c) {
        return functions->CallDoubleMethodA(this, a, b, c);
    }
    template <class... A> void CallVoidMethod(jobject a, jmethodID b, A... arguments) {
        functions->CallVoidMethod(this, a, b, arguments...);
    }
    void CallVoidMethodV(jobject a, jmethodID b, __builtin_va_list c) {
        functions->CallVoidMethodV(this, a, b, c);
    }
    void CallVoidMethodA(jobject a, jmethodID b, const jvalue* c) {
        functions->CallVoidMethodA(this, a, b, c);
    }
    template <class... A>
    jobject CallNonvirtualObjectMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualObjectMethod(this, a, b, c, arguments...);
    }
    jobject CallNonvirtualObjectMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualObjectMethodV(this, a, b, c, d);
    }
    jobject CallNonvirtualObjectMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualObjectMethodA(this, a, b, c, d);
    }
    template <class... A>
    jboolean CallNonvirtualBooleanMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualBooleanMethod(this, a, b, c, arguments...);
    }
    jboolean CallNonvirtualBooleanMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualBooleanMethodV(this, a, b, c, d);
    }
    jboolean CallNonvirtualBooleanMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualBooleanMethodA(this, a, b, c, d);
    }
    template <class... A> jbyte CallNonvirtualByteMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualByteMethod(this, a, b, c, arguments...);
    }
    jbyte CallNonvirtualByteMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualByteMethodV(this, a, b, c, d);
    }
    jbyte CallNonvirtualByteMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualByteMethodA(this, a, b, c, d);
    }
    template <class... A> jchar CallNonvirtualCharMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualCharMethod(this, a, b, c, arguments...);
    }
    jchar CallNonvirtualCharMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualCharMethodV(this, a, b, c, d);
    }
    jchar CallNonvirtualCharMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualCharMethodA(this, a, b, c, d);
    }
    template <class... A>
    jshort CallNonvirtualShortMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualShortMethod(this, a, b, c, arguments...);
    }
    jshort CallNonvirtualShortMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualShortMethodV(this, a, b, c, d);
    }
    jshort CallNonvirtualShortMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualShortMethodA(this, a, b, c, d);
    }
    template <class... A> jint CallNonvirtualIntMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualIntMethod(this, a, b, c, arguments...);
    }
    jint CallNonvirtualIntMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualIntMethodV(this, a, b, c, d);
    }
    jint CallNonvirtualIntMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualIntMethodA(this, a, b, c, d);
    }
    template <class... A> jlong CallNonvirtualLongMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualLongMethod(this, a, b, c, arguments...);
    }
    jlong CallNonvirtualLongMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualLongMethodV(this, a, b, c, d);
    }
    jlong CallNonvirtualLongMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualLongMethodA(this, a, b, c, d);
    }
    template <class... A>
    jfloat CallNonvirtualFloatMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualFloatMethod(this, a, b, c, arguments...);
    }
    jfloat CallNonvirtualFloatMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualFloatMethodV(this, a, b, c, d);
    }
    jfloat CallNonvirtualFloatMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualFloatMethodA(this, a, b, c, d);
    }
    template <class... A>
    jdouble CallNonvirtualDoubleMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        return functions->CallNonvirtualDoubleMethod(this, a, b, c, arguments...);
    }
    jdouble CallNonvirtualDoubleMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        return functions->CallNonvirtualDoubleMethodV(this, a, b, c, d);
    }
    jdouble CallNonvirtualDoubleMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        return functions->CallNonvirtualDoubleMethodA(this, a, b, c, d);
    }
    template <class... A> void CallNonvirtualVoidMethod(jobject a, jclass b, jmethodID c, A... arguments) {
        functions->CallNonvirtualVoidMethod(this, a, b, c, arguments...);
    }
    void CallNonvirtualVoidMethodV(jobject a, jclass b, jmethodID c, __builtin_va_list d) {
        functions->CallNonvirtualVoidMethodV(this, a, b, c, d);
    }
    void CallNonvirtualVoidMethodA(jobject a, jclass b, jmethodID c, const jvalue* d) {
        functions->CallNonvirtualVoidMethodA(this, a, b, c, d);
    }
    jfieldID GetFieldID(jclass a, const char* b, const char* c) {
        return functions->GetFieldID(this, a, b, c);
    }
    jobject GetObjectField(jobject a, jfieldID b) { return functions->GetObjectField(this, a, b); }
    jboolean GetBooleanField(jobject a, jfieldID b) { return functions->GetBooleanField(this, a, b); }
    jbyte GetByteField(jobject a, jfieldID b) { return functions->GetByteField(this, a, b); }
    jchar GetCharField(jobject a, jfieldID b) { return functions->GetCharField(this, a, b); }
    jshort GetShortField(jobject a, jfieldID b) { return functions->GetShortField(this, a, b); }
    jint GetIntField(jobject a, jfieldID b) { return functions->GetIntField(this, a, b); }
    jlong GetLongField(jobject a, jfieldID b) { return functions->GetLongField(this, a, b); }
    jfloat GetFloatField(jobject a, jfieldID b) { return functions->GetFloatField(this, a, b); }
    jdouble GetDoubleField(jobject a, jfieldID b) { return functions->GetDoubleField(this, a, b); }
    void SetObjectField(jobject a, jfieldID b, jobject c) { functions->SetObjectField(this, a, b, c); }
    void SetBooleanField(jobject a, jfieldID b, jboolean c) { functions->SetBooleanField(this, a, b, c); }
    void SetByteField(jobject a, jfieldID b, jbyte c) { functions->SetByteField(this, a, b, c); }
    void SetCharField(jobject a, jfieldID b, jchar c) { functions->SetCharField(this, a, b, c); }
    void SetShortField(jobject a, jfieldID b, jshort c) { functions->SetShortField(this, a, b, c); }
    void SetIntField(jobject a, jfieldID b, jint c) { functions->SetIntField(this, a, b, c); }
    void SetLongField(jobject a, jfieldID b, jlong c) { functions->SetLongField(this, a, b, c); }
    void SetFloatField(jobject a, jfieldID b, jfloat c) { functions->SetFloatField(this, a, b, c); }
    void SetDoubleField(jobject a, jfieldID b, jdouble c) { functions->SetDoubleField(this, a, b, c); }
    jmethodID GetStaticMethodID(jclass a, const char* b, const char* c) {
        return functions->GetStaticMethodID(this, a, b, c);
    }
    template <class... A> jobject CallStaticObjectMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticObjectMethod(this, a, b, arguments...);
    }
    jobject CallStaticObjectMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticObjectMethodV(this, a, b, c);
    }
    jobject CallStaticObjectMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticObjectMethodA(this, a, b, c);
    }
    template <class... A> jboolean CallStaticBooleanMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticBooleanMethod(this, a, b, arguments...);
    }
    jboolean CallStaticBooleanMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticBooleanMethodV(this, a, b, c);
    }
    jboolean CallStaticBooleanMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticBooleanMethodA(this, a, b, c);
    }
    template <class... A> jbyte CallStaticByteMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticByteMethod(this, a, b, arguments...);
    }
    jbyte CallStaticByteMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticByteMethodV(this, a, b, c);
    }
    jbyte CallStaticByteMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticByteMethodA(this, a, b, c);
    }
    template <class... A> jchar CallStaticCharMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticCharMethod(this, a, b, arguments...);
    }
    jchar CallStaticCharMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticCharMethodV(this, a, b, c);
    }
    jchar CallStaticCharMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticCharMethodA(this, a, b, c);
    }
    template <class... A> jshort CallStaticShortMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticShortMethod(this, a, b, arguments...);
    }
    jshort CallStaticShortMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticShortMethodV(this, a, b, c);
    }
    jshort CallStaticShortMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticShortMethodA(this, a, b, c);
    }
    template <class... A> jint CallStaticIntMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticIntMethod(this, a, b, arguments...);
    }
    jint CallStaticIntMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticIntMethodV(this, a, b, c);
    }
    jint CallStaticIntMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticIntMethodA(this, a, b, c);
    }
    template <class... A> jlong CallStaticLongMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticLongMethod(this, a, b, arguments...);
    }
    jlong CallStaticLongMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticLongMethodV(this, a, b, c);
    }
    jlong CallStaticLongMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticLongMethodA(this, a, b, c);
    }
    template <class... A> jfloat CallStaticFloatMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticFloatMethod(this, a, b, arguments...);
    }
    jfloat CallStaticFloatMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticFloatMethodV(this, a, b, c);
    }
    jfloat CallStaticFloatMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticFloatMethodA(this, a, b, c);
    }
    template <class... A> jdouble CallStaticDoubleMethod(jclass a, jmethodID b, A... arguments) {
        return functions->CallStaticDoubleMethod(this, a, b, arguments...);
    }
    jdouble CallStaticDoubleMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        return functions->CallStaticDoubleMethodV(this, a, b, c);
    }
    jdouble CallStaticDoubleMethodA(jclass a, jmethodID b, const jvalue* c) {
        return functions->CallStaticDoubleMethodA(this, a, b, c);
    }
    template <class... A> void CallStaticVoidMethod(jclass a, jmethodID b, A... arguments) {
        functions->CallStaticVoidMethod(this, a, b, arguments...);
    }
    void CallStaticVoidMethodV(jclass a, jmethodID b, __builtin_va_list c) {
        functions->CallStaticVoidMethodV(this, a, b, c);
    }
    void CallStaticVoidMethodA(jclass a, jmethodID b, const jvalue* c) {
        functions->CallStaticVoidMethodA(this, a, b, c);
    }
    jfieldID GetStaticFieldID(jclass a, const char* b, const char* c) {
        return functions->GetStaticFieldID(this, a, b, c);
    }
    jobject GetStaticObjectField(jclass a, jfieldID b) {
        return functions->GetStaticObjectField(this, a, b);
    }
    jboolean GetStaticBooleanField(jclass a, jfieldID b) {
        return functions->GetStaticBooleanField(this, a, b);
    }
    jbyte GetStaticByteField(jclass a, jfieldID b) { return functions->GetStaticByteField(this, a, b); }
    jchar GetStaticCharField(jclass a, jfieldID b) { return functions->GetStaticCharField(this, a, b); }
    jshort GetStaticShortField(jclass a, jfieldID b) { return functions->GetStaticShortField(this, a, b); }
    jint GetStaticIntField(jclass a, jfieldID b) { return functions->GetStaticIntField(this, a, b); }
    jlong GetStaticLongField(jclass a, jfieldID b) { return functions->GetStaticLongField(this, a, b); }
    jfloat GetStaticFloatField(jclass a, jfieldID b) { return functions->GetStaticFloatField(this, a, b); }
    jdouble GetStaticDoubleField(jclass a, jfieldID b) {
        return functions->GetStaticDoubleField(this, a, b);
    }
    void SetStaticObjectField(jclass a, jfieldID b, jobject c) {
        functions->SetStaticObjectField(this, a, b, c);
    }
    void SetStaticBooleanField(jclass a, jfieldID b, jboolean c) {
        functions->SetStaticBooleanField(this, a, b, c);
    }
    void SetStaticByteField(jclass a, jfieldID b, jbyte c) { functions->SetStaticByteField(this, a, b, c); }
    void SetStaticCharField(jclass a, jfieldID b, jchar c) { functions->SetStaticCharField(this, a, b, c); }
    void SetStaticShortField(jclass a, jfieldID b, jshort c) {
        functions->SetStaticShortField(this, a, b, c);
    }
    void SetStaticIntField(jclass a, jfieldID b, jint c) { functions->SetStaticIntField(this, a, b, c); }
    void SetStaticLongField(jclass a, jfieldID b, jlong c) { functions->SetStaticLongField(this, a, b, c); }
    void SetStaticFloatField(jclass a, jfieldID b, jfloat c) {
        functions->SetStaticFloatField(this, a, b, c);
    }
    void SetStaticDoubleField(jclass a, jfieldID b, jdouble c) {
        functions->SetStaticDoubleField(this, a, b, c);
    }
    jstring NewString(const jchar* a, jsize b) { return functions->NewString(this, a, b); }
    jsize GetStringLength(jstring a) { return functions->GetStringLength(this, a); }
    const jchar* GetStringChars(jstring a, jboolean* b) { return functions->GetStringChars(this, a, b); }
    void ReleaseStringChars(jstring a, const jchar* b) { functions->ReleaseStringChars(this, a, b); }
    jstring NewStringUTF(const char* a) { return functions->NewStringUTF(this, a); }
    jsize GetStringUTFLength(jstring a) { return functions->GetStringUTFLength(this, a); }
    const char* GetStringUTFChars(jstring a, jboolean* b) {
        return functions->GetStringUTFChars(this, a, b);
    }
    void ReleaseStringUTFChars(jstring a, const char* b) { functions->ReleaseStringUTFChars(this, a, b); }
    jsize GetArrayLength(jarray a) { return functions->GetArrayLength(this, a); }
    jobjectArray NewObjectArray(jsize a, jclass b, jobject c) {
        return functions->NewObjectArray(this, a, b, c);
    }
    jobject GetObjectArrayElement(jobjectArray a, jsize b) {
        return functions->GetObjectArrayElement(this, a, b);
    }
    void SetObjectArrayElement(jobjectArray a, jsize b, jobject c) {
        functions->SetObjectArrayElement(this, a, b, c);
    }
    jbooleanArray NewBooleanArray(jsize a) { return functions->NewBooleanArray(this, a); }
    jbyteArray NewByteArray(jsize a) { return functions->NewByteArray(this, a); }
    jcharArray NewCharArray(jsize a) { return functions->NewCharArray(this, a); }
    jshortArray NewShortArray(jsize a) { return functions->NewShortArray(this, a); }
    jintArray NewIntArray(jsize a) { return functions->NewIntArray(this, a); }
    jlongArray NewLongArray(jsize a) { return functions->NewLongArray(this, a); }
    jfloatArray NewFloatArray(jsize a) { return functions->NewFloatArray(this, a); }
    jdoubleArray NewDoubleArray(jsize a) { return functions->NewDoubleArray(this, a); }
    jboolean* GetBooleanArrayElements(jbooleanArray a, jboolean* b) {
        return functions->GetBooleanArrayElements(this, a, b);
    }
    jbyte* GetByteArrayElements(jbyteArray a, jboolean* b) {
        return functions->GetByteArrayElements(this, a, b);
    }
    jchar* GetCharArrayElements(jcharArray a, jboolean* b) {
        return functions->GetCharArrayElements(this, a, b);
    }
    jshort* GetShortArrayElements(jshortArray a, jboolean* b) {
        return functions->GetShortArrayElements(this, a, b);
    }
    jint* GetIntArrayElements(jintArray a, jboolean* b) {
        return functions->GetIntArrayElements(this, a, b);
    }
    jlong* GetLongArrayElements(jlongArray a, jboolean* b) {
        return functions->GetLongArrayElements(this, a, b);
    }
    jfloat* GetFloatArrayElements(jfloatArray a, jboolean* b) {
        return functions->GetFloatArrayElements(this, a, b);
    }
    jdouble* GetDoubleArrayElements(jdoubleArray a, jboolean* b) {
        return functions->GetDoubleArrayElements(this, a, b);
    }
    void ReleaseBooleanArrayElements(jbooleanArray a, jboolean* b, jint c) {
        functions->ReleaseBooleanArrayElements(this, a, b, c);
    }
    void ReleaseByteArrayElements(jbyteArray a, jbyte* b, jint c) {
        functions->ReleaseByteArrayElements(this, a, b, c);
    }
    void ReleaseCharArrayElements(jcharArray a, jchar* b, jint c) {
        functions->ReleaseCharArrayElements(this, a, b, c);
    }
    void ReleaseShortArrayElements(jshortArray a, jshort* b, jint c) {
        functions->ReleaseShortArrayElements(this, a, b, c);
    }
    void ReleaseIntArrayElements(jintArray a, jint* b, jint c) {
        functions->ReleaseIntArrayElements(this, a, b, c);
    }
    void ReleaseLongArrayElements(jlongArray a, jlong* b, jint c) {
        functions->ReleaseLongArrayElements(this, a, b, c);
    }
    void ReleaseFloatArrayElements(jfloatArray a, jfloat* b, jint c) {
        functions->ReleaseFloatArrayElements(this, a, b, c);
    }
    void ReleaseDoubleArrayElements(jdoubleArray a, jdouble* b, jint c) {
        functions->ReleaseDoubleArrayElements(this, a, b, c);
    }
    void GetBooleanArrayRegion(jbooleanArray a, jsize b, jsize c, jboolean* d) {
        functions->GetBooleanArrayRegion(this, a, b, c, d);
    }
    void GetByteArrayRegion(jbyteArray a, jsize b, jsize c, jbyte* d) {
        functions->GetByteArrayRegion(this, a, b, c, d);
    }
    void GetCharArrayRegion(jcharArray a, jsize b, jsize c, jchar* d) {
        functions->GetCharArrayRegion(this, a, b, c, d);
    }
    void GetShortArrayRegion(jshortArray a, jsize b, jsize c, jshort* d) {
        functions->GetShortArrayRegion(this, a, b, c, d);
    }
    void GetIntArrayRegion(jintArray a, jsize b, jsize c, jint* d) {
        functions->GetIntArrayRegion(this, a, b, c, d);
    }
    void GetLongArrayRegion(jlongArray a, jsize b, jsize c, jlong* d) {
        functions->GetLongArrayRegion(this, a, b, c, d);
    }
    void GetFloatArrayRegion(jfloatArray a, jsize b, jsize c, jfloat* d) {
        functions->GetFloatArrayRegion(this, a, b, c, d);
    }
    void GetDoubleArrayRegion(jdoubleArray a, jsize b, jsize c, jdouble* d) {
        functions->GetDoubleArrayRegion(this, a, b, c, d);
    }
    void SetBooleanArrayRegion(jbooleanArray a, jsize b, jsize c, const jboolean* d) {
        functions->SetBooleanArrayRegion(this, a, b, c, d);
    }
    void SetByteArrayRegion(jbyteArray a, jsize b, jsize c, const jbyte* d) {
        functions->SetByteArrayRegion(this, a, b, c, d);
    }
    void SetCharArrayRegion(jcharArray a, jsize b, jsize c, const jchar* d) {
        functions->SetCharArrayRegion(this, a, b, c, d);
    }
    void SetShortArrayRegion(jshortArray a, jsize b, jsize c, const jshort* d) {
        functions->SetShortArrayRegion(this, a, b, c, d);
    }
    void SetIntArrayRegion(jintArray a, jsize b, jsize c, const jint* d) {
        functions->SetIntArrayRegion(this, a, b, c, d);
    }
    void SetLongArrayRegion(jlongArray a, jsize b, jsize c, const jlong* d) {
        functions->SetLongArrayRegion(this, a, b, c, d);
    }
    void SetFloatArrayRegion(jfloatArray a, jsize b, jsize c, const jfloat* d) {
        functions->SetFloatArrayRegion(this, a, b, c, d);
    }
    void SetDoubleArrayRegion(jdoubleArray a, jsize b, jsize c, const jdouble* d) {
        functions->SetDoubleArrayRegion(this, a, b, c, d);
    }
    jint RegisterNatives(jclass a, const JNINativeMethod* b, jint c) {
        return functions->RegisterNatives(this, a, b, c);
    }
    jint UnregisterNatives(jclass a) { return functions->UnregisterNatives(this, a); }
    jint MonitorEnter(jobject a) { return functions->MonitorEnter(this, a); }
    jint MonitorExit(jobject a) { return functions->MonitorExit(this, a); }
    jint GetJavaVM(JavaVM** a) { return functions->GetJavaVM(this, a); }
    void GetStringRegion(jstring a, jsize b, jsize c, jchar* d) {
        functions->GetStringRegion(this, a, b, c, d);
    }
    void GetStringUTFRegion(jstring a, jsize b, jsize c, char* d) {
        functions->GetStringUTFRegion(this, a, b, c, d);
    }
    void* GetPrimitiveArrayCritical(jarray a, jboolean* b) {
        return functions->GetPrimitiveArrayCritical(this, a, b);
    }
    void ReleasePrimitiveArrayCritical(jarray a, void* b, jint c) {
        functions->ReleasePrimitiveArrayCritical(this, a, b, c);
    }
    const jchar* GetStringCritical(jstring a, jboolean* b) {
        return functions->GetStringCritical(this, a, b);
    }
    void ReleaseStringCritical(jstring a, const jchar* b) { functions->ReleaseStringCritical(this, a, b); }
    jweak NewWeakGlobalRef(jobject a) { return functions->NewWeakGlobalRef(this, a); }
    void DeleteWeakGlobalRef(jweak a) { functions->DeleteWeakGlobalRef(this, a); }
    jboolean ExceptionCheck() { return functions->ExceptionCheck(this); }
    jobject NewDirectByteBuffer(void* a, jlong b) { return functions->NewDirectByteBuffer(this, a, b); }
    void* GetDirectBufferAddress(jobject a) { return functions->GetDirectBufferAddress(this, a); }
    jlong GetDirectBufferCapacity(jobject a) { return functions->GetDirectBufferCapacity(this, a); }
    jobjectRefType GetObjectRefType(jobject a) { return functions->GetObjectRefType(this, a); }
};

struct JNIInvokeInterface {
    void* reserved0;
    void* reserved1;
    void* reserved2;
    jint (*DestroyJavaVM)(JavaVM*);
    jint (*AttachCurrentThread)(JavaVM*, JNIEnv**, void*);
    jint (*DetachCurrentThread)(JavaVM*);
    jint (*GetEnv)(JavaVM*, void**, jint);
    jint (*AttachCurrentThreadAsDaemon)(JavaVM*, JNIEnv**, void*);
};

struct _JavaVM {
    const JNIInvokeInterface* functions;

    jint DestroyJavaVM() { return functions->DestroyJavaVM(this); }
    jint AttachCurrentThread(JNIEnv** a, void* b) { return functions->AttachCurrentThread(this, a, b); }
    jint DetachCurrentThread() { return functions->DetachCurrentThread(this); }
    jint GetEnv(void** a, jint b) { return functions->GetEnv(this, a, b); }
    jint AttachCurrentThreadAsDaemon(JNIEnv** a, void* b) {
        return functions->AttachCurrentThreadAsDaemon(this, a, b);
    }
};

// The third argument of AttachCurrentThread: the version, the thread's name in the VM (null: a generated
// one) and its thread group (null: main).
struct JavaVMAttachArgs {
    jint version;
    const char* name;
    jobject group;
};
typedef struct JavaVMAttachArgs JavaVMAttachArgs;

// What System.loadLibrary calls in the image (src/app/android/entry.cpp): the version of JNI it needs, or JNI_ERR.
extern "C" jint JNI_OnLoad(JavaVM* vm, void* reserved);

namespace maicord {

// JNI_FALSE, JNI_TRUE, JNI_VERSION_1_6, JNI_OK, JNI_ERR, JNI_EDETACHED, JNI_COMMIT and JNI_ABORT.
inline constexpr jboolean kJniFalse = 0;
inline constexpr jboolean kJniTrue = 1;
inline constexpr jint kJniVersion16 = 0x00010006;
inline constexpr jint kJniOk = 0;
inline constexpr jint kJniError = -1;
inline constexpr jint kJniAbort = 2;

} // namespace maicord
