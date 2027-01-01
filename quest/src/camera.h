#pragma once
// One of the headset's two colour cameras. Frames stay in memory: nothing here writes or sends them.
#include <atomic>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraManager.h>
#include <cstdint>
#include <media/NdkImageReader.h>
#include <vector>

enum class Side { Left = 0, Right = 1 };

// Where the lens sits and how it projects, for the full-size image.
struct CameraLens {
    float focal = 0, centerX = 0, centerY = 0; // pixels
    float position[3] = {};                    // in head space, metres
    float rotation[4] = {};                    // x y z w, from head axes to camera axes (x right, y down, z ahead)
};

struct CameraFrame {
    int width = 0, height = 0;
    int64_t timestamp = 0;   // nanoseconds, the camera's own clock
    std::vector<uint8_t> y;  // brightness, width * height, top row first
    std::vector<uint8_t> uv; // colour, half size each way, U and V alternating
};

class Camera {
  public:
    ~Camera() { close(); }

    bool open(Side side); // needs the HEADSET_CAMERA permission
    void close();
    const CameraLens &lens() const { return lens_; }
    bool isOpen() const { return device_ != nullptr; }
    // True once Android took the camera away or reported an error; close it and open it again.
    bool lost() const { return lost_; }
    // Copies the newest frame into `out`; false when there is no new one.
    bool latest(CameraFrame &out);

  private:
    bool start(const char *id);
    bool find(Side side, char (&id)[16]);

    CameraLens lens_;

    ACameraManager *manager_ = nullptr;
    ACameraDevice *device_ = nullptr;
    ACameraCaptureSession *session_ = nullptr;
    ACaptureSessionOutputContainer *outputs_ = nullptr;
    ACaptureSessionOutput *output_ = nullptr;
    ACaptureRequest *request_ = nullptr;
    ACameraOutputTarget *target_ = nullptr;
    AImageReader *reader_ = nullptr;
    // The camera calls back with these until it is closed, so they live as long as this object.
    ACameraDevice_StateCallbacks deviceCallbacks_{};
    ACameraCaptureSession_stateCallbacks sessionCallbacks_{};
    std::atomic<bool> lost_ = false;
};
