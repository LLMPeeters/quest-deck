#pragma once
// A flat picture floating in view: an OpenXR swapchain that is drawn into or filled with pixels.
#include "xr.h"

#include <cstdint>
#include <vector>

class Panel {
  public:
    bool create(XrInstance instance, XrSession session, int width, int height);
    int width() const { return width_; }
    int height() const { return height_; }

    bool upload(const std::vector<uint8_t> &rgba); // premultiplied, bottom row first
    // Draw between begin() and end(); begin() binds a framebuffer of the panel's size.
    bool begin();
    bool end();
    bool hasContent() const { return filled_; }

    XrCompositionLayerQuad layer(XrSpace space, XrVector3f position, float widthMetres) const;

  private:
    bool acquire(GLuint &texture);
    bool release();

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSwapchain swapchain_ = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageOpenGLESKHR> images_;
    GLuint framebuffer_ = 0;
    int width_ = 0, height_ = 0;
    bool filled_ = false;
};
