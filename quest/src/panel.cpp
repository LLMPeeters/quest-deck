#include "panel.h"

bool Panel::create(XrInstance instance, XrSession session, int width, int height) {
    instance_ = instance;
    width_ = width;
    height_ = height;
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                      XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    info.format = GL_SRGB8_ALPHA8;
    info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
    info.width = width;
    info.height = height;
    if (!check(instance_, xrCreateSwapchain(session, &info, &swapchain_), "xrCreateSwapchain")) return false;

    uint32_t count = 0;
    if (!check(instance_, xrEnumerateSwapchainImages(swapchain_, 0, &count, nullptr), "swapchain images"))
        return false;
    images_.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    glGenFramebuffers(1, &framebuffer_);
    return check(instance_,
                 xrEnumerateSwapchainImages(swapchain_, count, &count,
                                            reinterpret_cast<XrSwapchainImageBaseHeader *>(images_.data())),
                 "swapchain images");
}

bool Panel::acquire(GLuint &texture) {
    uint32_t index = 0;
    if (!check(instance_, xrAcquireSwapchainImage(swapchain_, nullptr, &index), "xrAcquireSwapchainImage"))
        return false;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    if (!check(instance_, xrWaitSwapchainImage(swapchain_, &wait), "xrWaitSwapchainImage")) return false;
    texture = images_[index].image;
    return true;
}

bool Panel::release() {
    if (GLenum error = glGetError()) LOGE("panel: GL error 0x%x", error);
    if (!check(instance_, xrReleaseSwapchainImage(swapchain_, nullptr), "xrReleaseSwapchainImage")) return false;
    filled_ = true;
    return true;
}

bool Panel::upload(const std::vector<uint8_t> &rgba) {
    GLuint texture = 0;
    if (rgba.size() != static_cast<size_t>(width_) * height_ * 4 || !acquire(texture)) return false;
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return release();
}

bool Panel::begin() {
    GLuint texture = 0;
    if (!acquire(texture)) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glViewport(0, 0, width_, height_);
    return true;
}

bool Panel::end() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return release();
}

XrCompositionLayerQuad Panel::layer(XrSpace space, XrVector3f position, float widthMetres) const {
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    quad.space = space;
    quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain = swapchain_;
    quad.subImage.imageRect.extent = {width_, height_};
    quad.pose.orientation.w = 1.0f;
    quad.pose.position = position;
    quad.size = {widthMetres, widthMetres * height_ / width_};
    return quad;
}
