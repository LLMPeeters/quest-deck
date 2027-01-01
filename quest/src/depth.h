#pragma once
// The headset's live depth map (XR_META_environment_depth).
#include "xr.h"

#include <vector>

struct DepthFrame {
    GLuint texture = 0; // GL_TEXTURE_2D_ARRAY, layer 0 is the left eye
    float nearZ = 0, farZ = 0;
    XrFovf fov{};    // left view
    XrPosef pose{};  // left view, in the space given to acquire()
    int width = 0, height = 0;
    XrTime captureTime = 0; // 0 when the runtime does not report it
};

class Depth {
  public:
    // Needs the USE_SCENE permission.
    bool start(XrInstance instance, XrSession session);
    void stop();
    bool isRunning() const { return provider_ != XR_NULL_HANDLE; }
    // Call at most once per frame, between xrBeginFrame and xrEndFrame. False when there is no depth yet.
    bool acquire(XrSpace space, XrTime displayTime, DepthFrame &out);

  private:
    bool create(XrSession session);

    XrInstance instance_ = XR_NULL_HANDLE;
    XrEnvironmentDepthProviderMETA provider_ = XR_NULL_HANDLE;
    XrEnvironmentDepthSwapchainMETA swapchain_ = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageOpenGLESKHR> images_;
    int width_ = 0, height_ = 0;
    PFN_xrDestroyEnvironmentDepthProviderMETA destroyProvider_ = nullptr;
    PFN_xrDestroyEnvironmentDepthSwapchainMETA destroySwapchain_ = nullptr;
    PFN_xrStopEnvironmentDepthProviderMETA stop_ = nullptr;
    PFN_xrAcquireEnvironmentDepthImageMETA acquire_ = nullptr;
};
