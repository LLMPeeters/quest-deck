#include "text.h"

#include "log.h"

#include <android/bitmap.h>
#include <cstring>

static bool failed(JNIEnv *env, const char *what) {
    if (!env->ExceptionCheck()) return false;
    LOGE("text: Java exception in %s", what);
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}

static std::vector<uint8_t> draw(JNIEnv *env, const char *text, int width, int height, float textSize) {
    jclass configClass = env->FindClass("android/graphics/Bitmap$Config");
    jclass bitmapClass = env->FindClass("android/graphics/Bitmap");
    jclass canvasClass = env->FindClass("android/graphics/Canvas");
    jclass paintClass = env->FindClass("android/graphics/Paint");
    jclass alignClass = env->FindClass("android/graphics/Paint$Align");
    if (failed(env, "FindClass")) return {};

    jobject argb = env->GetStaticObjectField(
        configClass, env->GetStaticFieldID(configClass, "ARGB_8888", "Landroid/graphics/Bitmap$Config;"));
    jobject bitmap = env->CallStaticObjectMethod(
        bitmapClass,
        env->GetStaticMethodID(bitmapClass, "createBitmap",
                               "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;"),
        width, height, argb);
    if (failed(env, "createBitmap")) return {};

    jobject canvas = env->NewObject(
        canvasClass, env->GetMethodID(canvasClass, "<init>", "(Landroid/graphics/Bitmap;)V"), bitmap);
    const jint antiAlias = 1;
    jobject paint = env->NewObject(paintClass, env->GetMethodID(paintClass, "<init>", "(I)V"), antiAlias);
    if (failed(env, "Canvas")) return {};

    jmethodID setColor = env->GetMethodID(paintClass, "setColor", "(I)V");
    env->CallVoidMethod(paint, setColor, static_cast<jint>(0xD0101418));
    env->CallVoidMethod(
        canvas, env->GetMethodID(canvasClass, "drawRoundRect", "(FFFFFFLandroid/graphics/Paint;)V"), 0.0,
        0.0, static_cast<double>(width), static_cast<double>(height), height * 0.2, height * 0.2, paint);

    env->CallVoidMethod(paint, setColor, static_cast<jint>(0xFFFFFFFF));
    env->CallVoidMethod(paint, env->GetMethodID(paintClass, "setTextSize", "(F)V"),
                        static_cast<double>(textSize));
    jobject center = env->GetStaticObjectField(
        alignClass, env->GetStaticFieldID(alignClass, "CENTER", "Landroid/graphics/Paint$Align;"));
    env->CallVoidMethod(
        paint, env->GetMethodID(paintClass, "setTextAlign", "(Landroid/graphics/Paint$Align;)V"), center);
    // Baseline that puts the glyphs in the vertical middle: ascent is negative, descent positive.
    float ascent = env->CallFloatMethod(paint, env->GetMethodID(paintClass, "ascent", "()F"));
    float descent = env->CallFloatMethod(paint, env->GetMethodID(paintClass, "descent", "()F"));
    env->CallVoidMethod(
        canvas,
        env->GetMethodID(canvasClass, "drawText", "(Ljava/lang/String;FFLandroid/graphics/Paint;)V"),
        env->NewStringUTF(text), width / 2.0, (height - ascent - descent) / 2.0, paint);
    if (failed(env, "drawText")) return {};

    AndroidBitmapInfo info{};
    void *pixels = nullptr;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS) {
        LOGE("text: cannot read the bitmap");
        return {};
    }
    const size_t row = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> out(row * height);
    for (int y = 0; y < height; y++)
        memcpy(&out[row * (height - 1 - y)], static_cast<uint8_t *>(pixels) + size_t{info.stride} * y, row);
    AndroidBitmap_unlockPixels(env, bitmap);
    return out;
}

std::vector<uint8_t> renderText(JNIEnv *env, const char *text, int width, int height, float textSize) {
    // The native thread never returns to Java, so local references are only freed by popping a frame.
    if (env->PushLocalFrame(32) != 0) {
        failed(env, "PushLocalFrame");
        return {};
    }
    std::vector<uint8_t> out = draw(env, text, width, height, textSize);
    env->PopLocalFrame(nullptr);
    return out;
}
