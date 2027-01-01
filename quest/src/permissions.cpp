#include "permissions.h"

#include "log.h"

static void clearException(JNIEnv *env, const char *what) {
    if (!env->ExceptionCheck()) return;
    LOGE("permissions: Java exception in %s", what);
    env->ExceptionDescribe();
    env->ExceptionClear();
}

bool hasPermission(JNIEnv *env, jobject activity, const char *name) {
    if (env->PushLocalFrame(8) != 0) {
        clearException(env, "PushLocalFrame");
        return false;
    }
    jmethodID method =
        env->GetMethodID(env->GetObjectClass(activity), "checkSelfPermission", "(Ljava/lang/String;)I");
    jint result = env->CallIntMethod(activity, method, env->NewStringUTF(name));
    clearException(env, "checkSelfPermission");
    env->PopLocalFrame(nullptr);
    return result == 0; // PackageManager.PERMISSION_GRANTED
}

void requestPermissions(JNIEnv *env, jobject activity, std::initializer_list<const char *> names) {
    if (env->PushLocalFrame(16) != 0) {
        clearException(env, "PushLocalFrame");
        return;
    }
    jobjectArray array =
        env->NewObjectArray(static_cast<jsize>(names.size()), env->FindClass("java/lang/String"), nullptr);
    jsize i = 0;
    for (const char *name : names) env->SetObjectArrayElement(array, i++, env->NewStringUTF(name));
    jmethodID method =
        env->GetMethodID(env->GetObjectClass(activity), "requestPermissions", "([Ljava/lang/String;I)V");
    env->CallVoidMethod(activity, method, array, 1);
    clearException(env, "requestPermissions");
    env->PopLocalFrame(nullptr);
}
