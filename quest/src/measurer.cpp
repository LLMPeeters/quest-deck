#include "measurer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

void Measurer::start() {
    if (thread_.joinable()) return;
    quit_ = busy_ = done_ = false;
    thread_ = std::thread([this] { run(); });
}

void Measurer::stop() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

bool Measurer::idle() {
    std::lock_guard lock(mutex_);
    return thread_.joinable() && !busy_ && !done_;
}

void Measurer::submit(MeasureJob &job) {
    {
        std::lock_guard lock(mutex_);
        std::swap(job_, job);
        busy_ = true;
    }
    wake_.notify_one();
}

bool Measurer::poll(MeasureResult &out) {
    std::lock_guard lock(mutex_);
    if (!done_) return false;
    out = result_;
    done_ = false;
    return true;
}

void Measurer::record(const std::string &path) {
    std::lock_guard lock(mutex_);
    if (recordPath_.empty()) recordPath_ = path;
}

void Measurer::write(const MeasureResult &result) {
    if (recorded_ >= kMostRecorded || job_.time - recordedAt_ < 0.25) return;
    RecordHead head;
    head.points = static_cast<uint32_t>(job_.points.size());
    for (int i = 0; i < 2; i++) {
        const CameraView &v = job_.views[i];
        head.views[i] = {v.width, v.height, v.focal, v.centerX, v.centerY, v.pose};
    }
    head.at = job_.at, head.eye = job_.eye;
    head.kind = job_.choice.kind, head.round = job_.choice.round, head.gap = job_.choice.gap, head.pick = job_.pick;
    head.length = job_.choice.length, head.width = job_.choice.width, head.height = job_.choice.height;
    head.time = job_.time;
    head.shift = result.shift, head.calibrated = result.calibrated;
    if (result.measurement.problem) std::strncpy(head.problem, result.measurement.problem, sizeof head.problem - 1);
    else head.metres = result.measurement.metres;
    std::FILE *file = std::fopen(recordPath_.c_str(), recorded_ ? "ab" : "wb");
    if (!file) return;
    bool good = std::fwrite(&head, sizeof head, 1, file) == 1;
    good &= std::fwrite(job_.points.data(), sizeof(XrVector3f), job_.points.size(), file) == job_.points.size();
    for (const auto &pixels : job_.pixels) good &= std::fwrite(pixels.data(), 1, pixels.size(), file) == pixels.size();
    good &= std::fclose(file) == 0;
    recordedAt_ = job_.time;
    recorded_ = good ? recorded_ + 1 : kMostRecorded; // a full disk ends it
}

static constexpr const char *kUnsure = "Stand under it, or measure a wide gap first";

// The height of the ceiling near `y`, when enough measurements agree on it; otherwise 0.
float Measurer::knownHeight(float y, size_t *count) const {
    std::vector<float> near;
    for (const Height &h : heights_)
        if (std::abs(h.y - y) < 0.16f) near.push_back(h.y);
    if (count) *count = near.size();
    if (near.size() < kHeightsNeeded) return 0;
    std::sort(near.begin(), near.end());
    const float middle = near[near.size() / 2];
    const auto agree = std::count_if(near.begin(), near.end(), [&](float h) { return std::abs(h - middle) < 0.02f; });
    return agree * 10 >= static_cast<long>(near.size()) * 6 ? middle : 0;
}

float Measurer::knownThickness() const {
    if (thicknesses_.size() < 3) return 0;
    std::vector<float> sorted = thicknesses_;
    std::sort(sorted.begin(), sorted.end());
    const float middle = sorted[sorted.size() / 2];
    const auto agree = std::count_if(sorted.begin(), sorted.end(), [&](float t) { return std::abs(t / middle - 1) < 0.25f; });
    return agree * 10 >= static_cast<long>(sorted.size()) * 6 ? middle : 0;
}

// Both cameras sit side by side, so a gap that runs from left to right looks the same to both. The left camera a
// moment ago, from where the head was then, does see it differently.
Measurement Measurer::measure(const CameraView &right, const Surface &surface) {
    const CameraView &left = job_.views[0];
    Choice choice = job_.choice;
    if (choice.gap) choice.height = knownHeight(surface.point.y);
    if (choice.gap) choice.thick = knownThickness();
    auto remember = [&](const Measurement &m, bool byRight) {
        if (m.thick != 0) {
            thicknesses_.push_back(m.thick);
            if (thicknesses_.size() > 40) thicknesses_.erase(thicknesses_.begin());
        }
        if (m.problem || m.height == 0 || (byRight && !calibration_.known())) return;
        heights_.push_back({m.height, byRight});
        if (heights_.size() > 60) heights_.erase(heights_.begin());
    };
    Measurement result;
    if (!choice.gap || calibration_.known() || choice.height != 0) {
        result = measureObject(left, right, surface, choice);
        result.fixed *= calibration_.error() / 0.5f; // measureObject reckons with half a pixel
        remember(result, true);
        if (result.unsure && !result.problem) result.problem = kUnsure;
        if (!choice.gap || !result.problem) return result;
        if (std::strncmp(result.problem, "A gap", 5) != 0) return result;
    }
    // Moves along the line between the cameras add nothing to what those see.
    const XrVector3f sideways = rotate(left.pose.orientation, {1, 0, 0}), ahead = rotate(left.pose.orientation, {0, 0, 1});
    const float distance = length(surface.point - left.pose.position);
    std::vector<std::pair<float, const CameraView *>> places;
    for (const auto &v : calibration_.views()) {
        const XrVector3f moved = v.view.pose.position - left.pose.position;
        const XrVector3f seen = toLocal(v.view.pose, surface.point);
        if (seen.z < 0.2f || std::hypot(seen.x, seen.y) > 0.65f * seen.z || length(moved) > 0.3f * distance) continue;
        const XrVector3f across = moved - ahead * dot(moved, ahead) - sideways * dot(moved, sideways);
        if (length(across) > 0.03f * distance) places.push_back({length(across), &v.view});
    }
    std::sort(places.begin(), places.end(), [](auto &a, auto &b) { return a.first > b.first; });
    choice.height = 0; // the distance itself is what we are after
    for (size_t i = 0; i < places.size() && i < 2; i++) {
        Measurement m = measureObject(left, *places[i].second, surface, choice);
        if (m.problem) {
            if (!result.problem) result = m;
            continue;
        }
        m.fixed = 0.003f / places[i].first; // the headset knows its own moves to about 3 mm
        m.how = "moving";
        remember(m, false);
        if (m.unsure) m.problem = kUnsure;
        return m;
    }
    if (!result.problem) result.problem = "A gap: move your head a little";
    return result;
}

void Measurer::run() {
    std::unique_lock lock(mutex_);
    while (true) {
        wake_.wait(lock, [this] { return busy_ || quit_; });
        if (quit_) return;
        const bool recording = !recordPath_.empty();
        lock.unlock(); // job_ belongs to this thread while busy_ is set

        const auto begin = std::chrono::steady_clock::now();
        for (int i = 0; i < 2; i++) job_.views[i].pixels = job_.pixels[i].data();
        MeasureResult result;
        result.time = job_.time;
        result.choice = job_.choice;
        result.pick = job_.pick;
        result.distance = length(job_.at - job_.eye);
        result.measurement.problem = fitSurface(job_.points, job_.at, job_.eye, result.surface);
        if (!result.measurement.problem) {
            const float up = job_.at.y - job_.eye.y;
            if (job_.choice.gap && result.surface.normal.y > -0.97f && up > 0.15f) {
                // Beside a wall the fit can be the wall, or lie askew over both: a ceiling, if enough of it is at this
                // height.
                int level = 0, beside = 0;
                for (XrVector3f p : job_.points)
                    if (length(p - job_.at) < 0.3f * result.distance) beside++, level += std::abs(p.y - job_.at.y) < 0.03f;
                if (level * 4 > beside && level > 50) result.surface.normal = {0, -1, 0}, result.surface.point = job_.at;
            }
            const Shift before = calibration_.value();
            calibration_.update(job_.views[0], job_.views[1], result.surface, job_.time);
            // What was measured with the old correction does not fit the new.
            if (std::hypot(calibration_.value().x - before.x, calibration_.value().y - before.y) > 0.4f)
                std::erase_if(heights_, [](const Height &h) { return h.byRight; });
            CameraView right = job_.views[1];
            right.centerX += calibration_.value().x, right.centerY += calibration_.value().y;
            result.measurement = measure(right, result.surface);
            result.thickKnown = knownThickness() != 0;
            result.heightKnown = knownHeight(result.surface.point.y, &result.heights) != 0;
        }
        result.shift = calibration_.value();
        result.shiftError = calibration_.error();
        result.calibrated = calibration_.known();
        result.milliseconds =
            std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begin).count();
        if (recording) write(result);

        lock.lock();
        result_ = result;
        busy_ = false;
        done_ = true;
    }
}
