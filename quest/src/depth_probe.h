#pragma once
// Reads distances from the depth map back from the GPU.
#include "depth.h"

#include <vector>

class DepthProbe {
  public:
    bool create();
    // Depth at `at` (0..1 from the bottom left) along the depth camera's axis, in metres: the middle value of a
    // small patch, 0 when there is none.
    float read(const DepthFrame &frame, XrVector2f at);
    // The whole depth map, bottom row first.
    std::vector<float> readAll(const DepthFrame &frame);

  private:
    void draw(const DepthFrame &frame, XrVector2f at, int width, int height);

    GLuint program_ = 0, sampler_ = 0, vertexArray_ = 0;
    GLuint patch_ = 0, patchFramebuffer_ = 0;
    GLuint whole_ = 0, wholeFramebuffer_ = 0;
};
