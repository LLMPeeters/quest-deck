#include "depth.h"

bool Depth::start(XrInstance instance, XrSession session) {
    instance_ = instance;
    if (create(session)) return true;
    stop();
    return false;
}

bool Depth::create(XrSession session) {
    PFN_xrCreateEnvironmentDepthProviderMETA createProvider = nullptr;
    PFN_xrCreateEnvironmentDepthSwapchainMETA createSwapchain = nullptr;
    PFN_xrGetEnvironmentDepthSwapchainStateMETA getState = nullptr;
    PFN_xrEnumerateEnvironmentDepthSwapchainImagesMETA enumerate = nullptr;
    PFN_xrStartEnvironmentDepthProviderMETA startProvider = nullptr;
    if (!load(instance_, "xrDestroyEnvironmentDepthProviderMETA", destroyProvider_) ||
        !load(instance_, "xrDestroyEnvironmentDepthSwapchainMETA", destroySwapchain_) ||
        !load(instance_, "xrStopEnvironmentDepthProviderMETA", stop_) ||
        !load(instance_, "xrAcquireEnvironmentDepthImageMETA", acquire_) ||
        !load(instance_, "xrCreateEnvironmentDepthProviderMETA", createProvider) ||
        !load(instance_, "xrCreateEnvironmentDepthSwapchainMETA", createSwapchain) ||
        !load(instance_, "xrGetEnvironmentDepthSwapchainStateMETA", getState) ||
        !load(instance_, "xrEnumerateEnvironmentDepthSwapchainImagesMETA", enumerate) ||
        !load(instance_, "xrStartEnvironmentDepthProviderMETA", startProvider))
        return false;

    XrEnvironmentDepthProviderCreateInfoMETA providerInfo{XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META};
    if (!check(instance_, createProvider(session, &providerInfo, &provider_), "create depth provider"))
        return false;
    XrEnvironmentDepthSwapchainCreateInfoMETA swapchainInfo{XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META};
    if (!check(instance_, createSwapchain(provider_, &swapchainInfo, &swapchain_), "create depth swapchain"))
        return false;

    XrEnvironmentDepthSwapchainStateMETA state{XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_STATE_META};
    if (!check(instance_, getState(swapchain_, &state), "depth swapchain state")) return false;

    width_ = static_cast<int>(state.width);
    height_ = static_cast<int>(state.height);

    uint32_t count = 0;
    if (!check(instance_, enumerate(swapchain_, 0, &count, nullptr), "depth images")) return false;
    images_.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    if (!check(instance_,
               enumerate(swapchain_, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader *>(images_.data())),
               "depth images"))
        return false;

    if (!check(instance_, startProvider(provider_), "start depth")) return false;
    LOGI("depth started, %ux%u", state.width, state.height);
    return true;
}

void Depth::stop() {
    if (provider_ && stop_) stop_(provider_);
    if (swapchain_ && destroySwapchain_) destroySwapchain_(swapchain_);
    if (provider_ && destroyProvider_) destroyProvider_(provider_);
    swapchain_ = XR_NULL_HANDLE;
    provider_ = XR_NULL_HANDLE;
    images_.clear();
}

bool Depth::acquire(XrSpace space, XrTime displayTime, DepthFrame &out) {
    if (!isRunning()) return false;
    XrEnvironmentDepthImageAcquireInfoMETA info{XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_ACQUIRE_INFO_META};
    info.space = space;
    info.displayTime = displayTime;
    XrEnvironmentDepthImageTimestampMETA timestamp{XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_TIMESTAMP_META};
    XrEnvironmentDepthImageMETA image{XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META, &timestamp};
    image.views[0].type = image.views[1].type = XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META;
    XrResult result = acquire_(provider_, &info, &image);
    // "Not available" is a success code: the sensor has just started or the view is blocked.
    if (!check(instance_, result, "acquire depth") || result != XR_SUCCESS) return false;
    if (image.swapchainIndex >= images_.size()) return false;
    out.texture = images_[image.swapchainIndex].image;
    out.width = width_;
    out.height = height_;
    out.nearZ = image.nearZ;
    out.farZ = image.farZ;
    out.fov = image.views[0].fov;
    out.pose = image.views[0].pose;
    out.captureTime = timestamp.captureTime;
    return true;
}
