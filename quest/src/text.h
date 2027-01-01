#pragma once
#include <cstdint>
#include <jni.h>
#include <vector>

// Draws one centred line of white text on a dark rounded panel with Android's own Canvas, so the app
// needs no font library. Returns premultiplied RGBA, bottom row first (OpenGL's order); empty on failure.
std::vector<uint8_t> renderText(JNIEnv *env, const char *text, int width, int height, float textSize);
