#pragma once
// Finds how far the right camera's calibration is off, while the wearer moves around.
//
// The headset's own calibration of its two cameras is off by a few pixels, and not by the same amount every day. At
// 1.3 m one pixel makes everything 1.7 % too large or small. The left camera seen from two places of the head gives
// distances that do not depend on the right camera; what the right image then shows elsewhere than expected is the
// error.
#include "measure.h"

struct Shift { // to add to where the right camera should see something, pixels
    float x = 0, y = 0;
};

// The error from one pair of images and an `earlier` image of the left camera, taken 10 to 40 cm away. False when
// there is too little to see. `right` is as the headset reports it, without a correction.
bool compareViews(const CameraView &left, const CameraView &right, const CameraView &earlier, const Surface &surface,
                  Shift &out);

class Calibration {
  public:
    // Keeps left images from some places of the head, and compares the new images with the best of them.
    // True when that gave a new value.
    bool update(const CameraView &left, const CameraView &right, const Surface &surface, double time);
    void start(Shift remembered) { value_ = remembered; }

    Shift value() const { return value_; }
    float error() const { return error_; } // of value(), about 95 %, pixels
    bool known() const { return known_; }  // from this session, not remembered
    size_t count() const { return found_.size(); }

    struct View {
        std::vector<uint8_t> pixels;
        CameraView view;
        double time;
    };
    const std::vector<View> &views() const { return views_; } // left images from other places, oldest first

  private:
    std::vector<View> views_;
    std::vector<Shift> found_;
    Shift value_{};
    float error_ = 3;
    bool known_ = false;
    double compared_ = -1;
};
