#pragma once
// Runs measureObject() on its own thread, one image pair at a time, so drawing never waits for it.
#include "calibrate.h"
#include "measure.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

struct MeasureJob {
    std::vector<uint8_t> pixels[2]; // left, right
    CameraView views[2];            // their `pixels` pointers are filled in by the thread
    std::vector<XrVector3f> points; // depth points in the room
    XrVector3f at{}, eye{};         // the viewed point and the viewer
    Choice choice;
    int pick = 0; // handed back with the result, to tell an answer to an earlier choice
    double time = 0;
};

struct MeasureResult {
    Choice choice;
    int pick = 0;
    Measurement measurement;
    double time = 0;
    float milliseconds = 0;
    float distance = 0; // to the viewed point
    Surface surface;
    Shift shift;             // the correction of the right camera that was used
    float shiftError = 0;    // pixels
    size_t heights = 0;      // how often the height of this ceiling was measured
    bool heightKnown = false;
    bool thickKnown = false; // of the battens: gaps measured before that can be too small
    bool calibrated = false; // false: not known yet, the wearer must move a little
};

// One measurement as written to a recording, followed by the depth points and both images. To replay it on the PC.
struct RecordHead {
    uint32_t magic = 0x31524451; // "QDR1"
    uint32_t points = 0;
    struct {
        int32_t width, height;
        float focal, centerX, centerY;
        XrPosef pose;
    } views[2]{}; // as the headset reports them, without the correction
    XrVector3f at{}, eye{};
    int32_t kind = 0, round = 0, gap = 0, pick = 0;
    float length = 0, width = 0, height = 0; // of the choice
    double time = 0;
    Shift shift; // what the headset used
    int32_t calibrated = 0;
    float metres = 0; // what it measured; 0 for none
    char problem[64]{};
};

class Measurer {
  public:
    static constexpr size_t kHeightsNeeded = 3;
    ~Measurer() { stop(); }
    void start();
    void stop();
    bool idle();
    // Takes the job's buffers and gives back used ones. Only when idle.
    void submit(MeasureJob &job);
    bool poll(MeasureResult &out); // true once per finished job
    // Writes what it measures to this file, camera images included, at most kMostRecorded times. Only when the wearer
    // asked for a recording.
    void record(const std::string &path);
    static constexpr int kMostRecorded = 150; // 6 MB each
    int recorded() const { return recorded_; }

  private:
    void run();
    Measurement measure(const CameraView &right, const Surface &surface);
    float knownHeight(float y, size_t *count = nullptr) const;
    float knownThickness() const;
    void write(const MeasureResult &result);

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    MeasureJob job_;
    MeasureResult result_;
    Calibration calibration_; // only for the thread
    // Of ceilings, from the gaps measured in them. It gives the distance when nothing else does.
    struct Height {
        float y;
        bool byRight; // with the right camera, so only as good as its correction then
    };
    std::vector<Height> heights_;
    std::vector<float> thicknesses_; // of battens, where the front could be told from the side
    std::string recordPath_;
    std::atomic<int> recorded_ = 0;
    double recordedAt_ = 0;
    bool busy_ = false, done_ = false, quit_ = false;
};
