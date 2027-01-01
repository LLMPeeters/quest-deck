#pragma once
#include <initializer_list>
#include <jni.h>

bool hasPermission(JNIEnv *env, jobject activity, const char *name);

// Shows Android's pop-up for these permissions. The answer is not reported back: poll hasPermission().
void requestPermissions(JNIEnv *env, jobject activity, std::initializer_list<const char *> names);
