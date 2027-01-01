#pragma once
// Measures the rectangular or round object at the centre of view from one pair of camera images.
//
// The headset's depth map only says roughly where the surface is: it is centimetres off. The object's outline
// is found in the left image, and its distance comes from matching it in the right image.
#include "geometry.h"

#include <cstdint>
#include <vector>

struct CameraView {
    const uint8_t *pixels = nullptr; // brightness, top row first
    int width = 0, height = 0;
    float focal = 0, centerX = 0, centerY = 0; // pixels
    XrPosef pose{};                            // camera axes (x right, y down, z ahead) to the room
};

struct Surface {
    XrVector3f point{}, normal{}; // in the room; the normal points to the viewer
    int near = 0, flat = 0;       // depth points looked at, and how many of them lie on the surface
};

// Fits a flat surface to depth points around `at`. Nearly level or upright ones are made exactly so, because
// the depth map tilts them by a few degrees. Null when it worked, otherwise what went wrong, for the wearer.
const char *fitSurface(const std::vector<XrVector3f> &points, XrVector3f at, XrVector3f eye, Surface &out);

struct Measurement {
    // Null when measured; otherwise what went wrong, in words for the wearer.
    const char *problem = nullptr;
    XrVector3f a{}, b{};  // a point on the edge of each end, in the room
    XrVector3f alongA{}, alongB{}; // which way those edges run, length 1
    float metres = 0;     // the longest side, or the diameter
    float width = 0;      // the other side; less exact on thick objects, whose front face can count along
    bool round = false;
    float sigma = 0;      // expected error of this one measurement from image noise, metres
    float match = 0;      // how well both images agree, 1 is perfect
    // The shape it is looking at, also when that could not be measured. Only roughly placed.
    static constexpr int kOutline = 12;
    bool gap = false;     // the space between two things; metres is its width, `width` stays 0
    float roughLength = 0, roughWidth = 0; // its size on the rough surface, to find it again
    XrVector3f centre{};                   // only when measured
    float height = 0; // of the level surface a gap is in, when this image pair could tell; to remember for Choice
    float thick = 0; // of the battens beside a gap, metres; 0 when not seen
    // The side of a batten may have been taken for its front, which makes the gap too small. A known thickness tells.
    bool unsure = false;
    const char *how = "face";              // what gave the distance: its face, its ends or its long sides
    float fixed = 0;                       // error that averaging does not take away, as a part of the length
    int outlineCount = 0; // 0 when there is none
    XrVector3f outline[kOutline]{};
};

// Which of the shapes around the point to measure: a tile, or the row of tiles it is in.
struct Choice {
    enum Kind { Best, Smallest, Larger, Smaller, Near } kind = Best;
    // What the last three compare with: roughLength, roughWidth and round of an earlier measurement.
    float length = 0, width = 0;
    bool round = false;
    bool gap = false; // asked for a gap, or what was measured before was one
    // Height in the room of the level surface the gap is in, from earlier measurements of it; 0 when not known.
    // Steadier than what one image pair gives, and the only way when the sides run along the line between the cameras.
    float height = 0;
    float thick = 0; // of the battens beside a gap, metres; 0 when not known
};

Measurement measureObject(const CameraView &left, const CameraView &right, const Surface &surface,
                          const Choice &choice = {});

// Combines measurements of successive images into one value.
class Track {
  public:
    // `time` in seconds, only ever increasing.
    // `held`: a picked object, which is not given up for another one so soon.
    void add(const Measurement &m, double time, bool held = false);
    void clear() { samples_.clear(), odd_ = 0; }

    bool hasValue(double time, bool held = false) const; // enough recent agreeing measurements to show a number
    bool stable() const;              // the number has stopped changing
    float metres() const { return metres_; }
    float width() const { return width_; }
    bool round() const { return round_; }
    bool gap() const { return gap_; }
    float uncertainty() const { return uncertainty_; } // metres, about 95 %
    XrVector3f a() const { return a_; }
    XrVector3f b() const { return b_; }
    XrVector3f alongA() const { return alongA_; }
    XrVector3f alongB() const { return alongB_; }
    size_t count() const { return samples_.size(); }

  private:
    struct Sample {
        XrVector3f a, b;
        float metres, width;
        double time;
    };
    std::vector<Sample> samples_;
    XrVector3f a_{}, b_{}, alongA_{}, alongB_{};
    int odd_ = 0; // measurements in a row that do not fit the others
    float metres_ = 0, width_ = 0, uncertainty_ = 0;
    bool round_ = false, gap_ = false;
    bool settled_ = false;
};
