#include "camera.h"

#include "log.h"

#include <cstring>

namespace {

// The sensor's own size, so the lens calibration applies to the pixels without scaling.
constexpr int kSize = 1728;
constexpr int32_t kFps = 30;

// Meta's extra camera properties.
constexpr uint32_t kSourceTag = 0x80004d00;   // 0: passthrough colour camera
constexpr uint32_t kPositionTag = 0x80004d01; // 0: left, 1: right

bool ok(camera_status_t status, const char *what) {
    if (status == ACAMERA_OK) return true;
    LOGE("camera: %s failed (%d)", what, status);
    return false;
}

} // namespace

bool Camera::find(Side side, char (&id)[16]) {
    ACameraIdList *ids = nullptr;
    if (!ok(ACameraManager_getCameraIdList(manager_, &ids), "getCameraIdList")) return false;
    bool found = false;
    for (int i = 0; i < ids->numCameras && !found; i++) {
        ACameraMetadata *info = nullptr;
        if (ACameraManager_getCameraCharacteristics(manager_, ids->cameraIds[i], &info) != ACAMERA_OK) continue;
        ACameraMetadata_const_entry source{}, position{}, k{}, t{}, r{};
        auto get = [&](uint32_t tag, ACameraMetadata_const_entry &entry, uint32_t count) {
            return ACameraMetadata_getConstEntry(info, tag, &entry) == ACAMERA_OK && entry.count >= count;
        };
        if (get(kSourceTag, source, 1) && source.data.u8[0] == 0 && get(kPositionTag, position, 1) &&
            position.data.u8[0] == static_cast<uint8_t>(side) && get(ACAMERA_LENS_INTRINSIC_CALIBRATION, k, 4) &&
            get(ACAMERA_LENS_POSE_TRANSLATION, t, 3) && get(ACAMERA_LENS_POSE_ROTATION, r, 4)) {
            found = true;
            strlcpy(id, ids->cameraIds[i], sizeof id);
            lens_.focal = k.data.f[0];
            lens_.centerX = k.data.f[2];
            lens_.centerY = k.data.f[3];
            memcpy(lens_.position, t.data.f, sizeof lens_.position);
            memcpy(lens_.rotation, r.data.f, sizeof lens_.rotation);
        }
        ACameraMetadata_free(info);
    }
    ACameraManager_deleteCameraIdList(ids);
    if (!found) LOGE("camera: no passthrough camera on side %d", static_cast<int>(side));
    return found;
}

bool Camera::open(Side side) {
    lost_ = false;
    manager_ = ACameraManager_create();
    char id[16] = "";
    if (find(side, id) && start(id)) {
        LOGI("camera %s open, %dx%d at %d fps, focal %.1f", id, kSize, kSize, kFps, lens_.focal);
        return true;
    }
    close();
    return false;
}

bool Camera::start(const char *id) {
    deviceCallbacks_.context = this;
    deviceCallbacks_.onDisconnected = [](void *self, ACameraDevice *) {
        LOGE("camera: disconnected");
        static_cast<Camera *>(self)->lost_ = true;
    };
    deviceCallbacks_.onError = [](void *self, ACameraDevice *, int error) {
        LOGE("camera: device error %d", error);
        static_cast<Camera *>(self)->lost_ = true;
    };
    sessionCallbacks_.context = this;
    sessionCallbacks_.onActive = [](void *, ACameraCaptureSession *) {};
    sessionCallbacks_.onReady = [](void *, ACameraCaptureSession *) {};
    sessionCallbacks_.onClosed = [](void *, ACameraCaptureSession *) {};

    if (media_status_t status = AImageReader_new(kSize, kSize, AIMAGE_FORMAT_YUV_420_888, 3, &reader_);
        status != AMEDIA_OK) {
        LOGE("camera: AImageReader_new failed (%d)", status);
        return false;
    }
    ANativeWindow *window = nullptr; // owned by the reader
    if (AImageReader_getWindow(reader_, &window) != AMEDIA_OK) return false;

    const int32_t fps[] = {kFps, kFps};
    return ok(ACameraManager_openCamera(manager_, id, &deviceCallbacks_, &device_), "openCamera") &&
           ok(ACaptureSessionOutputContainer_create(&outputs_), "output container") &&
           ok(ACaptureSessionOutput_create(window, &output_), "session output") &&
           ok(ACaptureSessionOutputContainer_add(outputs_, output_), "add output") &&
           ok(ACameraDevice_createCaptureSession(device_, outputs_, &sessionCallbacks_, &session_),
              "createCaptureSession") &&
           ok(ACameraDevice_createCaptureRequest(device_, TEMPLATE_PREVIEW, &request_), "createCaptureRequest") &&
           ok(ACameraOutputTarget_create(window, &target_), "output target") &&
           ok(ACaptureRequest_addTarget(request_, target_), "addTarget") &&
           ok(ACaptureRequest_setEntry_i32(request_, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, fps), "fps range") &&
           ok(ACameraCaptureSession_setRepeatingRequest(session_, nullptr, 1, &request_, nullptr),
              "setRepeatingRequest");
}

void Camera::close() {
    if (session_) ACameraCaptureSession_close(session_);
    if (device_) ACameraDevice_close(device_);
    if (target_) ACameraOutputTarget_free(target_);
    if (request_) ACaptureRequest_free(request_);
    if (output_) ACaptureSessionOutput_free(output_);
    if (outputs_) ACaptureSessionOutputContainer_free(outputs_);
    if (reader_) AImageReader_delete(reader_);
    if (manager_) ACameraManager_delete(manager_);
    session_ = nullptr;
    device_ = nullptr;
    target_ = nullptr;
    request_ = nullptr;
    output_ = nullptr;
    outputs_ = nullptr;
    reader_ = nullptr;
    manager_ = nullptr;
}

bool Camera::latest(CameraFrame &out) {
    if (!reader_) return false;
    AImage *image = nullptr;
    if (AImageReader_acquireLatestImage(reader_, &image) != AMEDIA_OK || !image) return false;

    uint8_t *plane = nullptr, *colour[2] = {};
    int length = 0, colourLength[2] = {};
    int32_t stride = 0, colourStride[2] = {}, colourStep[2] = {};
    bool good = AImage_getWidth(image, &out.width) == AMEDIA_OK &&
                      AImage_getHeight(image, &out.height) == AMEDIA_OK &&
                      AImage_getTimestamp(image, &out.timestamp) == AMEDIA_OK &&
                      AImage_getPlaneRowStride(image, 0, &stride) == AMEDIA_OK &&
                      AImage_getPlaneData(image, 0, &plane, &length) == AMEDIA_OK;
    for (int i = 0; i < 2; i++)
        good = good && AImage_getPlaneRowStride(image, i + 1, &colourStride[i]) == AMEDIA_OK &&
               AImage_getPlanePixelStride(image, i + 1, &colourStep[i]) == AMEDIA_OK &&
               AImage_getPlaneData(image, i + 1, &colour[i], &colourLength[i]) == AMEDIA_OK;
    if (good) {
        const size_t width = out.width, height = out.height;
        out.y.resize(width * height);
        for (size_t row = 0; row < height; row++) memcpy(&out.y[row * width], plane + row * stride, width);
        out.uv.resize(width / 2 * (height / 2) * 2);
        for (int i = 0; i < 2; i++)
            for (size_t row = 0; row < height / 2; row++) {
                const uint8_t *from = colour[i] + row * colourStride[i];
                uint8_t *to = &out.uv[row * (width / 2) * 2 + i];
                for (size_t x = 0; x < width / 2; x++) to[2 * x] = from[x * colourStep[i]];
            }
    }
    AImage_delete(image);
    return good;
}
