#include "calibrate.h"

#include <algorithm>
#include <cmath>

namespace {

struct Pixel {
    float x = 0, y = 0;
};

bool project(const CameraView &view, XrVector3f p, Pixel &out) {
    const XrVector3f q = toLocal(view.pose, p);
    if (q.z < 0.1f) return false;
    out = {view.focal * q.x / q.z + view.centerX, view.focal * q.y / q.z + view.centerY};
    return true;
}

// Negative outside the image.
float brightness(const CameraView &view, Pixel p) {
    if (!(p.x >= 0 && p.y >= 0 && p.x < view.width - 1 && p.y < view.height - 1)) return -1;
    const int x = static_cast<int>(p.x), y = static_cast<int>(p.y);
    const float fx = p.x - x, fy = p.y - y;
    const uint8_t *a = view.pixels + static_cast<size_t>(y) * view.width + x, *b = a + view.width;
    return (a[0] * (1 - fx) + a[1] * fx) * (1 - fy) + (b[0] * (1 - fx) + b[1] * fx) * fy;
}

constexpr int kHalf = 9, kSide = 2 * kHalf + 1; // samples of a patch

// A small flat piece of the surface around one spot, as the left camera sees it.
struct Patch {
    const CameraView &left;
    XrVector3f ray, normal, u, v; // the ray through the spot; axes in the surface, one sample long
    XrVector3f point;             // on the rough surface
    float seen[kSide][kSide];

    XrVector3f centre(float deeper) const { // `deeper`: along the ray, as a part of the distance
        return left.pose.position + ray * (1 + deeper);
    }
    // What the left camera sees of it; false when that is too plain.
    bool look(float deeper) {
        double n = 0, sum = 0, squares = 0;
        for (int i = -kHalf; i <= kHalf; i++)
            for (int j = -kHalf; j <= kHalf; j++) {
                Pixel p;
                if (!project(left, centre(deeper) + u * static_cast<float>(i) + v * static_cast<float>(j), p)) return false;
                const float b = brightness(left, p);
                if (b < 0) return false;
                seen[i + kHalf][j + kHalf] = b;
                n++, sum += b, squares += b * b;
            }
        return squares / n - sum * sum / n / n > 40;
    }
    // How well another camera sees the same, -1..1, when everything there lies `off` from where it should.
    float match(const CameraView &other, float deeper, Pixel off, int step) const {
        double n = 0, sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        for (int i = -kHalf; i <= kHalf; i += step)
            for (int j = -kHalf; j <= kHalf; j += step) {
                Pixel p;
                if (!project(other, centre(deeper) + u * static_cast<float>(i) + v * static_cast<float>(j), p)) return -1;
                const float a = seen[i + kHalf][j + kHalf], b = brightness(other, {p.x + off.x, p.y + off.y});
                if (b < 0) return -1;
                n++, sa += a, sb += b, saa += a * a, sbb += b * b, sab += a * b;
            }
        const double va = saa / n - sa * sa / n / n, vb = sbb / n - sb * sb / n / n;
        if (va < 20 || vb < 20) return -1;
        return static_cast<float>((sab / n - sa * sb / n / n) / std::sqrt(va * vb));
    }
};

float middle(std::vector<float> v) {
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

} // namespace

bool compareViews(const CameraView &left, const CameraView &right, const CameraView &earlier, const Surface &surface,
                  Shift &out) {
    const float distance = length(surface.point - left.pose.position);
    const XrVector3f aside = rotate(left.pose.orientation, {1, 0, 0});
    const XrVector3f x = unit(aside - surface.normal * dot(aside, surface.normal)), y = cross(x, surface.normal);
    // What one spot says: the shift it sees, and how surely in each direction (xx, xy, yy). A straight edge only tells
    // the shift across it.
    struct Spot {
        Pixel shift;
        float xx, xy, yy;
    };
    std::vector<Spot> spots;
    constexpr int kSpots = 6; // to either side
    for (int i = -kSpots; i <= kSpots; i++)
        for (int j = -kSpots; j <= kSpots; j++) {
            const XrVector3f at = surface.point + x * (i * 0.07f * distance) + y * (j * 0.07f * distance);
            const float cell = 0.0036f * distance;
            Patch patch{left, at - left.pose.position, surface.normal, x * cell, y * cell, at, {}};
            if (!patch.look(0)) continue;

            // Its distance, from the earlier image. The headset's idea of how the head turned in between is not exact,
            // so the match may also lie a little beside the line on which the spot can be.
            Pixel p, q;
            if (!project(earlier, patch.centre(0), p) || !project(earlier, patch.centre(0.05f), q)) continue;
            const float moved = std::hypot(q.x - p.x, q.y - p.y); // pixels for 5 %
            if (moved < 5) continue;
            const Pixel beside{-(q.y - p.y) / moved, (q.x - p.x) / moved};
            float deeper = 0, off = 0, best = -1;
            auto search = [&](float range, float step, float offRange, float offStep, int coarse) {
                const float d0 = deeper, o0 = off;
                best = -1;
                for (float d = d0 - range; d <= d0 + range * 1.001f; d += step)
                    for (float o = o0 - offRange; o <= o0 + offRange * 1.001f; o += offStep)
                        if (const float m = patch.match(earlier, d, {beside.x * o, beside.y * o}, coarse); m > best)
                            best = m, deeper = d, off = o;
            };
            const float pixel = 0.05f / moved; // `deeper` for one pixel
            search(0.09f, 1.6f * pixel, 4.5f, 1.5f, 3);
            if (best < 0.75f || std::abs(deeper) > 0.085f) continue;
            if (!patch.look(deeper)) continue;
            search(1.2f * pixel, 0.6f * pixel, 1, 0.5f, 2);
            search(0.4f * pixel, 0.2f * pixel, 0.3f, 0.3f, 1);
            if (best < 0.92f) continue;
            const Pixel aside2{beside.x * off, beside.y * off};
            // Little for an edge along the way it moves, where any distance fits.
            const float sure = best - std::max(patch.match(earlier, deeper + 3 * pixel, aside2, 1),
                                               patch.match(earlier, deeper - 3 * pixel, aside2, 1));
            if (sure < 0.02f) continue;

            // Where the right camera sees it, against where it should.
            Pixel found;
            best = -1;
            for (float step : {1.5f, 0.5f, 0.1f}) {
                const Pixel from = found;
                const int count = step > 1 ? 4 : step > 0.3f ? 3 : 4, coarse = step > 1 ? 3 : step > 0.3f ? 2 : 1;
                best = -1;
                for (int a = -count; a <= count; a++)
                    for (int b = -count; b <= count; b++) {
                        const Pixel to{from.x + a * step, from.y + b * step};
                        if (const float m = patch.match(right, deeper, to, coarse); m > best) best = m, found = to;
                    }
            }
            if (best < 0.94f || std::hypot(found.x, found.y) > 9) continue;
            constexpr float d = 1.5f;
            auto near = [&](float a, float b) { return patch.match(right, deeper, {found.x + a * d, found.y + b * d}, 1); };
            const float worth = std::min(sure / 0.08f, 1.0f) / (1.02f - best) / (d * d);
            Spot spot{found, (best - (near(1, 0) + near(-1, 0)) / 2) * worth,
                      (near(1, -1) + near(-1, 1) - near(1, 1) - near(-1, -1)) / 8 * worth,
                      (best - (near(0, 1) + near(0, -1)) / 2) * worth};
            if (spot.xx * spot.yy - spot.xy * spot.xy < 0) spot.xy *= 0.98f * std::sqrt(std::max(spot.xx * spot.yy, 0.0f)) / std::abs(spot.xy);
            if (spot.xx >= 0 && spot.yy >= 0) spots.push_back(spot);
        }
    if (spots.size() < 12) return false;

    // The shift that fits them best; those that are far off count for less each round.
    auto off = [&](const Spot &s) { // pixels, in the direction the spot can tell
        const float a = s.shift.x - out.x, b = s.shift.y - out.y;
        return std::sqrt(std::max(0.0f, s.xx * a * a + 2 * s.xy * a * b + s.yy * b * b) / std::max(1e-6f, s.xx + s.yy));
    };
    std::vector<float> xs, ys;
    for (const Spot &s : spots) xs.push_back(s.shift.x), ys.push_back(s.shift.y);
    out = {middle(xs), middle(ys)};
    for (int round = 0; round < 15; round++) {
        double xx = 0, xy = 0, yy = 0, x1 = 0, y1 = 0;
        for (const Spot &s : spots) {
            const float o = off(s) / 0.6f;
            const double w = 1 / (1 + o * o);
            xx += w * s.xx, xy += w * s.xy, yy += w * s.yy;
            x1 += w * (s.xx * s.shift.x + s.xy * s.shift.y), y1 += w * (s.xy * s.shift.x + s.yy * s.shift.y);
        }
        const double det = xx * yy - xy * xy;
        if (det < 0.02 * (xx + yy) * (xx + yy)) return false; // only edges that run one way
        out = {static_cast<float>((yy * x1 - xy * y1) / det), static_cast<float>((xx * y1 - xy * x1) / det)};
    }
    // A few wrong matches are normal; when many disagree the head moved too fast.
    const auto fits = std::count_if(spots.begin(), spots.end(), [&](const Spot &s) { return off(s) < 1; });
    return fits * 10 >= static_cast<long>(spots.size()) * 6 && std::hypot(out.x, out.y) < 8;
}

bool Calibration::update(const CameraView &left, const CameraView &right, const Surface &surface, double time) {
    std::erase_if(views_, [&](const View &v) { return time - v.time > 20 || time < v.time; });
    const float distance = length(surface.point - left.pose.position);
    const XrVector3f ahead = rotate(left.pose.orientation, {0, 0, 1});
    const View *best = nullptr;
    float bestWorth = 0;
    bool isNew = true;
    for (const View &v : views_) {
        const float moved = length(v.view.pose.position - left.pose.position);
        const float turned = dot(ahead, rotate(v.view.pose.orientation, {0, 0, 1}));
        if (moved < 0.04f && turned > 0.98f) isNew = false;
        if (moved < 0.08f * distance || moved > 0.35f * distance || turned < 0.85f) continue;
        if (const float worth = std::min(moved / distance, 0.2f); worth > bestWorth) bestWorth = worth, best = &v;
    }
    bool changed = false;
    Shift shift;
    // Now and then once it is known, to follow it.
    if (best && time - compared_ > (known_ ? 1.5 : 0.3) && surface.flat > 0) {
        compared_ = time;
        if (compareViews(left, right, best->view, surface, shift)) {
            found_.push_back(shift);
            if (found_.size() > 25) found_.erase(found_.begin());
            if (found_.size() >= 4) {
                std::vector<float> xs, ys, away;
                for (Shift s : found_) xs.push_back(s.x), ys.push_back(s.y);
                value_ = {middle(xs), middle(ys)};
                for (Shift s : found_) away.push_back(std::hypot(s.x - value_.x, s.y - value_.y));
                error_ = 0.25f + 3 * middle(away) / std::sqrt(static_cast<float>(found_.size()));
                known_ = true;
            }
            changed = true;
        }
    }
    if (isNew) {
        if (views_.size() >= 6) views_.erase(views_.begin());
        views_.push_back({{left.pixels, left.pixels + static_cast<size_t>(left.width) * left.height}, left, time});
    }
    for (View &v : views_) v.view.pixels = v.pixels.data();
    return changed;
}
