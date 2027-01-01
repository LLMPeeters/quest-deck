#pragma once
// OpenXR with the platform parts this app uses, and the error check shared by every file.
#include "geometry.h"
#include "log.h"

#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <ctime>
#include <jni.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_TIMESPEC
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

inline bool check(XrInstance instance, XrResult result, const char *what) {
    if (XR_SUCCEEDED(result)) return true;
    char name[XR_MAX_RESULT_STRING_SIZE] = "?";
    if (instance) xrResultToString(instance, result, name);
    LOGE("%s failed: %s (%d)", what, name, result);
    return false;
}

template <typename Fn>
bool load(XrInstance instance, const char *name, Fn &fn) {
    return check(instance, xrGetInstanceProcAddr(instance, name, reinterpret_cast<PFN_xrVoidFunction *>(&fn)),
                 name);
}
