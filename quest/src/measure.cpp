#include "measure.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <random>
#include <thread>

namespace {

struct Vec2 {
    float x = 0, y = 0;
};
// The brightness step that counts as a full edge where things are this bright: in a dim room steps are smaller.
float fullStep(float brightness) { return std::clamp(0.06f * brightness, 3.0f, 10.0f); }
Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
float length(Vec2 a) { return std::sqrt(dot(a, a)); }

// An image and its halved copies. Coordinates are always those of the full image, pixel centres at whole numbers.
struct Pyramid {
    struct Level {
        const uint8_t *pixels;
        int width, height;
    };
    std::vector<uint8_t> half, quarter;
    std::array<Level, 3> levels;

    explicit Pyramid(const CameraView &view) {
        levels[0] = {view.pixels, view.width, view.height};
        shrink(levels[0], half, levels[1]);
        shrink(levels[1], quarter, levels[2]);
    }
    static void shrink(const Level &from, std::vector<uint8_t> &store, Level &to) {
        const int w = from.width / 2, h = from.height / 2;
        store.resize(static_cast<size_t>(w) * h);
        for (int y = 0; y < h; y++) {
            const uint8_t *a = from.pixels + static_cast<size_t>(2 * y) * from.width, *b = a + from.width;
            uint8_t *out = &store[static_cast<size_t>(y) * w];
            for (int x = 0; x < w; x++)
                out[x] = static_cast<uint8_t>((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) / 4);
        }
        to = {store.data(), w, h};
    }
    // Negative outside the image.
    float at(Vec2 p, int level) const {
        const Level &l = levels[level];
        const float scale = 1.0f / static_cast<float>(1 << level);
        const float x = (p.x + 0.5f) * scale - 0.5f, y = (p.y + 0.5f) * scale - 0.5f;
        if (!(x >= 0 && y >= 0 && x < l.width - 1 && y < l.height - 1)) return -1;
        const int ix = static_cast<int>(x), iy = static_cast<int>(y);
        const float fx = x - ix, fy = y - iy;
        const uint8_t *p0 = l.pixels + static_cast<size_t>(iy) * l.width + ix, *p1 = p0 + l.width;
        return (p0[0] * (1 - fx) + p0[1] * fx) * (1 - fy) + (p1[0] * (1 - fx) + p1[1] * fx) * fy;
    }
};

Vec2 project(const CameraView &view, XrVector3f p) {
    const XrVector3f q = toLocal(view.pose, p);
    if (q.z < 0.05f) return {-1e6f, -1e6f};
    return {view.focal * q.x / q.z + view.centerX, view.focal * q.y / q.z + view.centerY};
}
// Camera axes, z = 1.
XrVector3f slope(const CameraView &view, Vec2 p) {
    return {(p.x - view.centerX) / view.focal, (p.y - view.centerY) / view.focal, 1};
}

// Solves a x = b for a symmetric positive 3x3 matrix; false when it is singular.
using Mat3 = std::array<std::array<double, 3>, 3>;
bool invert(const Mat3 &a, Mat3 &out) {
    const double c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1], c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2],
                 c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    const double det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (!(std::abs(det) > 1e-30)) return false;
    out = {{{c00 / det, (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det, (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det},
            {c01 / det, (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det, (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det},
            {c02 / det, (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det, (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det}}};
    return true;
}
XrVector3f multiply(const Mat3 &m, const std::array<double, 3> &v) {
    auto row = [&](int i) { return static_cast<float>(m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2]); };
    return {row(0), row(1), row(2)};
}

// ---- Finding the outline ----------------------------------------------------------------------------------

constexpr int kGrid = 640;             // the surface seen from straight above, this many cells square
constexpr float kCellPerMetre = 0.0024f; // cell size as a part of the viewing distance
constexpr float kClear = 0.45f;        // part of a side that must be edge before the side counts
constexpr float kClearGap = 0.75f;      // the same for a thin dark line
constexpr float kClearMixed = 0.7f;    // the same when not all sides step the same way
constexpr int kStrip = 12;              // widest dark strip along a side, cells (3 % of the viewing distance)
constexpr float kMinAspect = 1.0f;

// The surface around the viewed point as a flat grid: x and y axes in the surface, cell size in metres.
struct Grid {
    XrVector3f origin, x, y;
    float cell;
    XrVector3f at(Vec2 p) const { return origin + x * (p.x * cell) + y * (p.y * cell); }
};

struct Rect { // in cells around the grid's centre, on axes turned by `angle`
    float angle = 0;
    float x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    // For the sides at y0, y1, x0 and x1: +1 when the object is darker than what lies next to it, else -1.
    std::array<float, 4> polarity{};
    float score = 0, clear = 0; // clear: the least clear side, 0..1
    float contrast = 0;       // of the faintest side, in brightness
    bool gap[4] = {};         // the side is a thin dark line
    bool widthUnsure = false; // the front face of the object may be part of it
    Vec2 toGrid(Vec2 p) const {
        const float c = std::cos(angle), s = std::sin(angle);
        return {c * p.x - s * p.y, s * p.x + c * p.y};
    }
};

using Field = std::vector<float>;

Field sampleGrid(const CameraView &view, const Pyramid &image, const Grid &grid, float angle) {
    Rect turn;
    turn.angle = angle;
    Field out(static_cast<size_t>(kGrid) * kGrid);
    // About as fine as the grid, so small texture does not turn into noise.
    const float pixelsPerCell = grid.cell / length(grid.origin - view.pose.position) * view.focal;
    const int level = pixelsPerCell > 3 ? 2 : pixelsPerCell > 1.5f ? 1 : 0;
    // A flat surface maps to the image by a homography: linear in x, y before the division.
    auto local = [&](Vec2 p) { return toLocal(view.pose, grid.at(turn.toGrid(p))); };
    const float h = kGrid / 2.0f;
    const XrVector3f o = local({-h, -h}), dx = local({-h + 1, -h}) - o, dy = local({-h, -h + 1}) - o;
    for (int y = 0; y < kGrid; y++)
        for (int x = 0; x < kGrid; x++) {
            const XrVector3f q = o + dx * static_cast<float>(x) + dy * static_cast<float>(y);
            out[static_cast<size_t>(y) * kGrid + x] =
                q.z < 0.05f ? -1
                            : image.at({view.focal * q.x / q.z + view.centerX, view.focal * q.y / q.z + view.centerY},
                                       level);
        }
    return out;
}

// Directions, in degrees, in which two long opposite edges run on either side of the centre; best first.
std::vector<float> mainAngles(const Field &f) {
    struct Edge {
        float x, y, gx, gy;
    };
    std::vector<Edge> points;
    for (int y = 1; y < kGrid - 1; y++)
        for (int x = 1; x < kGrid - 1; x++) {
            const float *p = &f[static_cast<size_t>(y) * kGrid + x];
            if (p[-1] < 0 || p[1] < 0 || p[-kGrid] < 0 || p[kGrid] < 0) continue;
            const float gx = p[1] - p[-1], gy = p[kGrid] - p[-kGrid];
            const float full = fullStep(*p);
            if (gx * gx + gy * gy > 0.6f * full * full) points.push_back({x - kGrid / 2.0f, y - kGrid / 2.0f, gx, gy});
        }
    if (points.size() > 40000) {
        std::minstd_rand random(1);
        std::shuffle(points.begin(), points.end(), random);
        points.resize(40000);
    }

    constexpr int kSteps = 360, kReach = 170; // half degrees; cells to either side
    std::vector<float> scores(kSteps);
    for (int i = 0; i < kSteps; i++) {
        const float a = i * 0.5f / 57.29578f, c = std::cos(a), s = std::sin(a);
        std::array<float, 2 * kReach + 3> line{};
        for (const Edge &e : points) {
            const float off = e.y * c - e.x * s;
            if (std::abs(off) >= kReach) continue;
            const float across = e.gy * c - e.gx * s, along = e.gx * c + e.gy * s;
            if (std::abs(across) < 2 * std::abs(along)) continue;
            line[static_cast<int>(std::floor(off)) + kReach + 1] += std::clamp(across / 12, -1.0f, 1.0f);
        }
        float down[2] = {}, up[2] = {}; // above and below the centre
        for (int k = 1; k <= 2 * kReach + 1; k++) {
            const float v = line[k - 1] + line[k] + line[k + 1];
            const int side = k > kReach ? 1 : 0;
            up[side] = std::max(up[side], v);
            down[side] = std::max(down[side], -v);
        }
        // Steps the same way on both sides count for less: the object lies against something else.
        scores[i] = std::max({std::min(down[0], up[1]), std::min(up[0], down[1]), 0.7f * std::min(down[0], down[1]),
                              0.7f * std::min(up[0], up[1])});
    }
    std::vector<float> out;
    while (out.size() < 5) {
        const int best = static_cast<int>(std::max_element(scores.begin(), scores.end()) - scores.begin());
        if (scores[best] < 10) break;
        out.push_back(best * 0.5f);
        for (int k = -5; k <= 5; k++) scores[(best + k + kSteps) % kSteps] = 0;
    }
    return out;
}

// Signed edge strength across one axis, -1..1, forgiving two cells of misplacement. Texture, which steps both
// ways, cancels out over a longer stretch. `step` is the distance between neighbours across the edge.
Field edges(const Field &f, int step) {
    Field raw(f.size(), 0.0f), out(f.size(), 0.0f);
    const int n = static_cast<int>(f.size());
    for (int i = 2 * step; i < n - 2 * step; i++) {
        const float a = f[i - 2 * step], b = f[i - step], c = f[i + step], d = f[i + 2 * step];
        if (a < 0 || b < 0 || c < 0 || d < 0) continue;
        raw[i] = std::clamp((c + d - a - b) / (2 * fullStep((a + b + c + d) / 4)), -1.0f, 1.0f);
    }
    for (int i = 2 * step; i < n - 2 * step; i++) {
        float up = 0, down = 0;
        for (int k = -2; k <= 2; k++) {
            up = std::max(up, raw[i + k * step]);
            down = std::max(down, -raw[i + k * step]);
        }
        out[i] = up - down;
    }
    return out;
}

// Strength of thin dark lines, 0..1, such as the gap around a hatch. They step down and up again, which edges()
// takes for texture.
Field grooves(const Field &f, int step) {
    Field raw(f.size(), 0.0f), out(f.size(), 0.0f);
    const int n = static_cast<int>(f.size());
    for (int i = 3 * step; i < n - 3 * step; i++) {
        const float a = f[i - 3 * step], b = f[i], c = f[i + 3 * step];
        if (a < 0 || b < 0 || c < 0) continue;
        const float dark = std::min({f[i - step], b, f[i + step]});
        raw[i] = std::clamp((std::min(a, c) - dark) / (1.5f * fullStep((a + c) / 2)), 0.0f, 1.0f);
    }
    for (int i = step; i < n - step; i++) out[i] = std::max({raw[i - step], raw[i], raw[i + step]});
    return out;
}

// Running sums along rows (or, with the axes swapped, columns): the mean of any stretch in one step.
struct Sums {
    std::vector<double> sums;
    int stride;
    Sums(const Field &f, bool rows) : sums(static_cast<size_t>(kGrid + 1) * kGrid, 0.0), stride(kGrid + 1) {
        for (int line = 0; line < kGrid; line++)
            for (int i = 0; i < kGrid; i++)
                sums[static_cast<size_t>(line) * stride + i + 1] =
                    sums[static_cast<size_t>(line) * stride + i] +
                    (rows ? f[static_cast<size_t>(line) * kGrid + i] : f[static_cast<size_t>(i) * kGrid + line]);
    }
    float mean(int line, int from, int to) const { // to is not included
        const double *s = &sums[static_cast<size_t>(line) * stride];
        return static_cast<float>((s[to] - s[from]) / std::max(1, to - from));
    }
};

std::vector<int> peaks(const std::vector<float> &values, int from, int to, size_t most) {
    std::vector<int> out;
    for (int i = std::max(from, 1); i < std::min(to, static_cast<int>(values.size()) - 1); i++)
        if (values[i] > 0.12f && values[i] >= values[i - 1] && values[i] > values[i + 1]) out.push_back(i);
    std::sort(out.begin(), out.end(), [&](int a, int b) { return values[a] > values[b]; });
    if (out.size() > most) out.resize(most);
    return out;
}

// The clearest rectangles and the smallest, without those that nearly repeat a clearer one.
std::vector<Rect> distinct(std::vector<Rect> rects, size_t most) {
    std::sort(rects.begin(), rects.end(), [](const Rect &a, const Rect &b) { return a.score > b.score; });
    std::vector<Rect> out;
    for (const Rect &rect : rects) {
        const Vec2 middle = rect.toGrid({(rect.x0 + rect.x1) / 2, (rect.y0 + rect.y1) / 2});
        const float w = rect.x1 - rect.x0, h = rect.y1 - rect.y0;
        bool known = false;
        for (const Rect &other : out) {
            const Vec2 off = other.toGrid({(other.x0 + other.x1) / 2, (other.y0 + other.y1) / 2}) - middle;
            known |= std::abs(other.x1 - other.x0 - w) < std::max(5.0f, 0.07f * w) &&
                     std::abs(other.y1 - other.y0 - h) < std::max(5.0f, 0.07f * h) &&
                     length(off) < std::max(5.0f, 0.07f * (w + h) / 2);
        }
        if (known) continue;
        out.push_back(rect);
        if (out.size() == 200) break;
    }
    if (out.size() <= most) return out;
    // On a tiled wall the clearest are all large; half the room is for the smallest.
    const auto kept = out.begin() + most / 2;
    std::sort(kept, out.end(), [](const Rect &a, const Rect &b) {
        return (a.x1 - a.x0) * (a.y1 - a.y0) < (b.x1 - b.x0) * (b.y1 - b.y0);
    });
    out.resize(most);
    return out;
}

// Rectangles with a clear step in brightness on all four sides. Best are those that are darker, or lighter, than
// their surroundings all round: lines inside an object, such as the gaps between keys, are not. Different steps
// are allowed, for an object that lies against something else, when every side is very clear. `all` gets every clear
// rectangle that differs from the others, such as a tile, a row of tiles and the wall panel; `nearest` gets the
// best rectangle that is not clear enough, `sides` how clear the best pair of long sides is on its own.
void searchAngle(const Field &f, float angle, std::vector<Rect> &all, Rect &nearest, float &sides) {
    std::vector<Rect> clear;
    const Sums rows(edges(f, kGrid), true), columns(edges(f, 1), false);
    const Sums rowGaps(grooves(f, kGrid), true), columnGaps(grooves(f, 1), false);
    // A line that is dark nearly everywhere counts as an edge; wood grain and tiles do not reach that.
    auto gap = [](const Sums &sums, int line, int from, int to) {
        const float m = sums.mean(line, from, to);
        return m > kClearGap ? m : 0.0f;
    };
    constexpr int mid = kGrid / 2;
    std::vector<float> lines(kGrid);
    for (int y = 0; y < kGrid; y++)
        for (int half : {25, 60, 120}) lines[y] = std::max({lines[y], std::abs(rows.mean(y, mid - half, mid + half)),
                                                       gap(rowGaps, y, mid - half, mid + half)});
    for (int y0 : peaks(lines, 4, mid - 2, 14))
        for (int y1 : peaks(lines, mid + 2, kGrid - 4, 14)) {
            const int height = y1 - y0;
            if (height < 8) continue;
            sides = std::max(sides, std::min(std::abs(rows.mean(y0, mid - 120, mid + 120)),
                                             std::abs(rows.mean(y1, mid - 120, mid + 120))));
            const int trim = std::max(2, height / 10);
            std::vector<float> steps(kGrid), sizes(kGrid);
            for (int x = 0; x < kGrid; x++) {
                steps[x] = columns.mean(x, y0 + trim, y1 - trim);
                sizes[x] = std::max(std::abs(steps[x]), gap(columnGaps, x, y0 + trim, y1 - trim));
            }
            const int reach = static_cast<int>(height / 12);
            const std::vector<int> starts = peaks(sizes, 4, mid - reach, 10), ends = peaks(sizes, mid + reach, kGrid - 4, 10);
            for (int x0 : starts)
                for (int x1 : ends) {
                    const int width = x1 - x0;
                    if (width < kMinAspect * height) continue;
                    // Going down or right, a darker object starts with a step down and ends with a step up.
                    std::array<float, 4> side{-rows.mean(y0, x0 + 2, x1 - 2), rows.mean(y1, x0 + 2, x1 - 2),
                                                    -steps[x0], steps[x1]};
                    const auto uneven = [&] {
                        const auto dark = std::count_if(side.begin(), side.end(), [](float v) { return v > 0; });
                        return dark != 0 && dark != 4;
                    };
                    // Seen at a slant, what lies along one long side also shows past part of the ends, and cancels
                    // their steps there. The clearer 60 % of an end then decides.
                    if (uneven()) {
                        const int part = (y1 - y0) * 4 / 10;
                        for (int i = 2; i < 4; i++) {
                            const int x = i == 2 ? x0 : x1;
                            const float sign = i == 2 ? -1.0f : 1.0f;
                            const float upper = sign * columns.mean(x, y0 + trim, y1 - part),
                                        lower = sign * columns.mean(x, y0 + part, y1 - trim);
                            const float clearer = std::abs(upper) > std::abs(lower) ? upper : lower;
                            if (clearer * side[i] > 0 && std::abs(side[i]) > 0.3f) side[i] = clearer;
                        }
                    }
                    float worst = 1, sum = 0;
                    int darker = 0;
                    Rect rect;
                    // A gap has no lighter side: it takes the way the clear sides go.
                    const std::array<float, 4> gaps{gap(rowGaps, y0, x0 + 2, x1 - 2), gap(rowGaps, y1, x0 + 2, x1 - 2),
                                                    gap(columnGaps, x0, y0 + trim, y1 - trim),
                                                    gap(columnGaps, x1, y0 + trim, y1 - trim)};
                    float total = 0;
                    bool isGap[4] = {};
                    for (int i = 0; i < 4; i++)
                        if (gaps[i] <= std::abs(side[i])) total += side[i];
                    for (int i = 0; i < 4; i++)
                        // Lighter than its own gap, when nothing else tells.
                        if (gaps[i] > std::abs(side[i])) side[i] = total > 0 ? gaps[i] : -gaps[i];
                    for (int i = 0; i < 4; i++) isGap[i] = gaps[i] > 0;
                    for (int i = 0; i < 4; i++) {
                        rect.polarity[i] = side[i] > 0 ? 1.0f : -1.0f;
                        darker += side[i] > 0;
                        worst = std::min(worst, std::abs(side[i]));
                        sum += std::abs(side[i]);
                    }
                    const bool even = darker == 0 || darker == 4;
                    // A bigger outline is worth more: a stripe or a key inside the object also has edges.
                    rect.score = (sum / 4 + worst) * std::pow(static_cast<float>(width + height), 0.3f) *
                                 (even ? 1.0f : 0.6f);
                    rect.angle = angle;
                    rect.clear = worst;
                    rect.x0 = static_cast<float>(x0 - mid), rect.x1 = static_cast<float>(x1 - mid);
                    rect.y0 = static_cast<float>(y0 - mid), rect.y1 = static_cast<float>(y1 - mid);
                    // Whatever lies further out, a gap is darker than the object: the inner edge of it counts.
                    for (int i = 0; i < 4; i++)
                        if (isGap[i]) rect.polarity[i] = -1, rect.gap[i] = true;
                    // It may also lie inside the object, such as between two rows of keys.
                    if (isGap[0] || isGap[1] || isGap[2] || isGap[3]) rect.score *= 0.87f;
                    if (worst >= (even ? kClear : kClearMixed)) {
                        clear.push_back(rect);
                    } else if (even && worst > kClear / 2 && rect.score > nearest.score) {
                        nearest = rect;
                    }
                }
        }
    clear = distinct(std::move(clear), 24);
    // A dark strip along a side, such as the gap under a door, belongs to the surroundings: go to its inner edge.
    // `most` gets how clear that edge is.
    auto inward = [&](const Sums &sums, float at, float from, float to, float outside, float &most) {
        const int line = static_cast<int>(at) + mid, a = static_cast<int>(from) + mid + 3, b = static_cast<int>(to) + mid - 3;
        int found = 0;
        for (int d = 1; d <= kStrip; d++) {
            const int l = line - static_cast<int>(outside) * d;
            if (l < 0 || l >= kGrid) break;
            const float step = -outside * sums.mean(l, a, b); // positive when it gets darker going outward
            if (step > most) most = step, found = d;
        }
        return found;
    };
    // Mean brightness of a line of the grid, to tell a dark strip outside the object from the object's own dark rim.
    auto brightness = [&](bool row, float at, float from, float to) {
        const int line = std::clamp(static_cast<int>(at) + mid, 0, kGrid - 1);
        float sum = 0;
        int count = 0;
        for (int i = std::max(0, static_cast<int>(from) + mid + 3); i < std::min(kGrid, static_cast<int>(to) + mid - 3); i++) {
            const float v = row ? f[static_cast<size_t>(line) * kGrid + i] : f[static_cast<size_t>(i) * kGrid + line];
            if (v >= 0) sum += v, count++;
        }
        return count ? sum / count : 0.0f;
    };
    for (Rect &rect : clear) {
        float *lines4[4] = {&rect.y0, &rect.y1, &rect.x0, &rect.x1};
        bool darkObject = false;
        for (float p : rect.polarity) darkObject |= p > 0;
        for (int i = 0; i < 4; i++) {
            const bool row = i < 2;
            const float outside = i % 2 ? 1.0f : -1.0f;
            const float from = row ? rect.x0 : rect.y0, to = row ? rect.x1 : rect.y1;
            if (rect.polarity[i] < 0) {
                // The other way round: of a dark object, the line can be its own rim. Then its outer edge counts.
                if (!rect.gap[i] || !darkObject) continue;
                const Sums &sums = row ? rows : columns;
                const int line = static_cast<int>(*lines4[i]) + mid, a = static_cast<int>(from) + mid + 3,
                          b = static_cast<int>(to) + mid - 3;
                float most = 0.7f;
                int out = 0;
                for (int d = 1; d <= kStrip; d++) {
                    const int l = line + static_cast<int>(outside) * d;
                    if (l < 0 || l >= kGrid) break;
                    if (const float step = outside * sums.mean(l, a, b); step > most) most = step, out = d;
                }
                const float inner = brightness(row, *lines4[i] - outside * 6, from, to),
                            outer = brightness(row, *lines4[i] + outside * (out + 5), from, to);
                if (out && inner < 0.8f * outer) {
                    *lines4[i] += outside * out, rect.polarity[i] = 1;
                    rect.widthUnsure |= row;
                }
                continue;
            }
            float clearness = 0.4f;
            const int d = inward(row ? rows : columns, *lines4[i], from, to, outside, clearness);
            if (d == 0) continue;
            if (std::abs(*lines4[1 - i % 2 + i / 2 * 2] - *lines4[i]) < 3 * d) {
                rect.widthUnsure |= row;
                continue;
            }
            const float inside = brightness(row, *lines4[i] - outside * (d + 6), from, to),
                        beyond = brightness(row, *lines4[i] + outside * 5, from, to);
            if (inside > 0.8f * beyond && clearness > 0.7f) *lines4[i] -= outside * d, rect.polarity[i] = -1;
            // Faint next to the outline itself, it is only a pattern, such as stripes behind glass.
            else if (brightness(row, *lines4[i] - outside * (d + 4), from, to) -
                         brightness(row, *lines4[i] - outside * d * 0.5f, from, to) >
                     0.14f * (beyond - inside))
                rect.widthUnsure |= row; // the object's front face, or a dark rim on top: cannot tell
        }
        rect.contrast = 255;
        for (int i = 0; i < 4; i++) {
            const bool row = i < 2;
            const float at = *lines4[i], from = row ? rect.x0 : rect.y0, to = row ? rect.x1 : rect.y1;
            const float a = brightness(row, at - 4, from, to), b = brightness(row, at + 4, from, to);
            const float dark = std::min({brightness(row, at - 1, from, to), brightness(row, at, from, to),
                                         brightness(row, at + 1, from, to)});
            rect.contrast = std::min(rect.contrast, std::max(std::abs(a - b), std::min(a, b) - dark));
        }
        all.push_back(rect);
    }
}

struct Round { // in cells around the grid's centre
    Vec2 centre;
    float radius = 0, polarity = 0, clear = 0; // polarity as in Rect; clear: part of the rim that is edge
};

// The clearest circle around the grid's centre.
Round searchRound(const Field &f) {
    constexpr int kCoarse = 4, kSide = kGrid / kCoarse, kLeast = 24, kMost = 280;
    constexpr float mid = kGrid / 2.0f;
    // Every edge votes for the centres it could belong to, on its brighter and on its darker side.
    std::vector<uint16_t> votes[2];
    for (auto &v : votes) v.assign(static_cast<size_t>(kSide) * kSide, 0);
    for (int y = 2; y < kGrid - 2; y += 2)
        for (int x = 2; x < kGrid - 2; x += 2) {
            const float *p = &f[static_cast<size_t>(y) * kGrid + x];
            if (p[-2] < 0 || p[2] < 0 || p[-2 * kGrid] < 0 || p[2 * kGrid] < 0) continue;
            const float gx = p[2] - p[-2], gy = p[2 * kGrid] - p[-2 * kGrid], size = std::hypot(gx, gy);
            if (size < fullStep(*p)) continue;
            const uint16_t weight = static_cast<uint16_t>(std::min(size / fullStep(*p), 4.0f));
            for (int side = 0; side < 2; side++) {
                const float dx = (side ? -gx : gx) / size, dy = (side ? -gy : gy) / size;
                for (int r = kLeast; r < kMost; r += kCoarse) {
                    const float cx = x + dx * r, cy = y + dy * r;
                    if (cx < 0 || cy < 0 || cx >= kGrid || cy >= kGrid) break;
                    if (std::hypot(cx - mid, cy - mid) > 0.8f * r) continue;
                    votes[side][static_cast<size_t>(cy / kCoarse) * kSide + static_cast<size_t>(cx / kCoarse)] += weight;
                }
            }
        }
    constexpr int kAngles = 72;
    std::array<Vec2, kAngles> directions;
    for (int i = 0; i < kAngles; i++)
        directions[i] = {std::cos(i * 6.2831853f / kAngles), std::sin(i * 6.2831853f / kAngles)};
    // Part of the rim that steps the right way within a cell or two.
    auto clear = [&](Vec2 c, float r, float polarity) {
        float sum = 0;
        for (Vec2 d : directions) {
            float best = 0;
            for (float k : {-1.0f, 0.0f, 1.0f}) {
                const Vec2 a = c + d * (r + k - 1.5f), b = c + d * (r + k + 1.5f);
                if (a.x < 0 || a.y < 0 || b.x < 0 || b.y < 0 || a.x >= kGrid || a.y >= kGrid || b.x >= kGrid ||
                    b.y >= kGrid)
                    continue;
                const float in = f[static_cast<size_t>(a.y) * kGrid + static_cast<size_t>(a.x)],
                            out = f[static_cast<size_t>(b.y) * kGrid + static_cast<size_t>(b.x)];
                if (in < 0 || out < 0) continue;
                best = std::max(best, polarity * (out - in) / fullStep((in + out) / 2));
            }
            sum += std::min(best, 1.0f);
        }
        return sum / kAngles;
    };
    Round best;
    for (int side = 0; side < 2; side++) {
        const float polarity = side ? 1.0f : -1.0f; // brighter inside, then darker inside
        for (int tries = 0; tries < 8; tries++) {
            const size_t at = std::max_element(votes[side].begin(), votes[side].end()) - votes[side].begin();
            if (votes[side][at] < 20) break;
            const int vx = static_cast<int>(at % kSide), vy = static_cast<int>(at / kSide);
            for (int y = std::max(0, vy - 2); y <= std::min(kSide - 1, vy + 2); y++)
                for (int x = std::max(0, vx - 2); x <= std::min(kSide - 1, vx + 2); x++)
                    votes[side][static_cast<size_t>(y) * kSide + x] = 0;
            Vec2 c{(vx + 0.5f) * kCoarse, (vy + 0.5f) * kCoarse};
            float radius = 0, value = 0;
            for (float r = kLeast; r < kMost; r += 1.5f) {
                const float v = clear(c, r, polarity) * (1 + r / kMost * 0.2f);
                if (v > value) value = v, radius = r;
            }
            value = clear(c, radius, polarity);
            for (float step : {3.0f, 1.0f})
                for (int round = 0; round < 8; round++) {
                    Vec2 to = c;
                    float r = radius;
                    for (Vec2 d : {Vec2{step, 0}, Vec2{-step, 0}, Vec2{0, step}, Vec2{0, -step}, Vec2{0, 0}})
                        for (float dr : {-step, 0.0f, step})
                            if (const float v = clear(c + d, radius + dr, polarity); v > value)
                                value = v, to = c + d, r = radius + dr;
                    if (to.x == c.x && to.y == c.y && r == radius) break;
                    c = to, radius = r;
                }
            if (value > best.clear) best = {{c.x - mid, c.y - mid}, radius, polarity, value};
        }
    }
    return best;
}

// ---- Placing the outline exactly --------------------------------------------------------------------------

struct Line {
    Vec2 point, direction;
};

bool intersect(const Line &a, const Line &b, Vec2 &out) {
    const float det = a.direction.x * b.direction.y - a.direction.y * b.direction.x;
    if (std::abs(det) < 0.2f) return false;
    const Vec2 d = b.point - a.point;
    out = a.point + a.direction * ((d.x * b.direction.y - d.y * b.direction.x) / det);
    return true;
}

// Finds the edge near the segment from `from` to `to` to a fraction of a pixel. `inside` points into the object.
// Of all brightness steps along the way it takes the straight line that most of them agree on, so texture, a
// shadow or something lying across the edge does not lead it astray.
// `level` 2 works four times coarser, to look over a wider band.
bool refineLine(const Pyramid &image, Vec2 from, Vec2 to, Vec2 inside, float polarity, float reach, Line &out,
                float &rms, int level = 0) {
    const float unitSize = static_cast<float>(1 << level);
    const float size = length(to - from);
    if (size < 8) return false;
    const Vec2 along = (to - from) * (1 / size);
    Vec2 across{-along.y, along.x};
    if (dot(across, inside - (from + to) * 0.5f) < 0) across = across * -1.0f;
    const int count = std::clamp(static_cast<int>(size / 4), 12, 120);
    const int n = static_cast<int>(reach * 2 / unitSize) + 1; // half-pixel steps
    struct Step {
        float along, across, weight; // pixels
    };
    std::vector<Step> found;
    std::vector<float> profile(2 * n + 1), step(2 * n + 1);
    for (int i = 0; i < count; i++) {
        const float t = size * (i + 0.5f) / count;
        const Vec2 base = from + along * t;
        bool whole = true;
        for (int k = -n; k <= n; k++) {
            const float v = image.at(base + across * (k * 0.5f * unitSize), level);
            whole &= v >= 0;
            profile[k + n] = v;
        }
        if (!whole) continue;
        std::fill(step.begin(), step.end(), 0.0f);
        for (int k = 4; k <= 2 * n - 4; k++) {
            float inner = 0, outer = 0;
            for (int j = 1; j <= 4; j++) {
                inner += profile[k + j];
                outer += profile[k - j];
            }
            step[k] = (outer - inner) / 4 * polarity;
        }
        for (int k = 5; k <= 2 * n - 5; k++) {
            const float l = step[k - 1], c = step[k], r = step[k + 1], bend = l - 2 * c + r;
            if (c < 0.6f * fullStep(profile[k]) || c < l || c <= r) continue;
            const float shift = bend < -1e-3f ? std::clamp(0.5f * (l - r) / bend, -1.0f, 1.0f) : 0;
            found.push_back({t, (k - n + shift) * 0.5f * unitSize, 0.4f + 0.6f * std::min(c / 40, 1.0f)});
        }
    }
    if (static_cast<int>(found.size()) < std::max(8, count / 3)) return false;

    std::minstd_rand random(1);
    float best = 0, bestOffset = 0, bestTilt = 0;
    for (int round = 0; round < 250; round++) {
        const Step &a = found[random() % found.size()], &b = found[random() % found.size()];
        if (std::abs(a.along - b.along) < size / 4) continue;
        const float tilt = (b.across - a.across) / (b.along - a.along), offset = a.across - tilt * a.along;
        float agree = 0;
        for (const Step &s : found)
            if (std::abs(s.across - offset - tilt * s.along) < unitSize) agree += s.weight;
        if (agree > best) best = agree, bestOffset = offset, bestTilt = tilt;
    }
    std::vector<Vec2> kept;
    for (const Step &s : found)
        if (std::abs(s.across - bestOffset - bestTilt * s.along) < unitSize)
            kept.push_back(from + along * s.along + across * s.across);
    if (static_cast<int>(kept.size()) < std::max(8, count / 3)) return false;
    Vec2 mean;
    for (Vec2 p : kept) mean = mean + p;
    mean = mean * (1.0f / kept.size());
    double xx = 0, xy = 0, yy = 0;
    for (Vec2 p : kept) {
        const Vec2 d = p - mean;
        xx += d.x * d.x;
        xy += d.x * d.y;
        yy += d.y * d.y;
    }
    const float angle = static_cast<float>(0.5 * std::atan2(2 * xy, xx - yy));
    out = {mean, {std::cos(angle), std::sin(angle)}};
    double sum = 0;
    for (Vec2 p : kept) {
        const float off = dot(p - mean, {-out.direction.y, out.direction.x});
        sum += off * off;
    }
    rms = static_cast<float>(std::sqrt(sum / kept.size()));
    return true;
}

// ---- Distance from the two images -------------------------------------------------------------------------

// The object's upper face as a plane: 1 / z = m . (x, y, 1) in the left camera. Matching the face in the right
// image gives m.
struct Stereo {
    const CameraView &left, &right;
    const Pyramid &leftImage, &rightImage;
    std::vector<Vec2> points; // on the face, in the left image
    XrQuaternionf turn;       // left camera axes to right camera axes
    XrVector3f shift;
    double tilt = 0.035; // how far the face may lean from the rough surface, radians

    Stereo(const CameraView &l, const CameraView &r, const Pyramid &li, const Pyramid &ri)
        : left(l), right(r), leftImage(li), rightImage(ri), turn(inverse(r.pose.orientation) * l.pose.orientation),
          shift(toLocal(r.pose, l.pose.position)) {}

    bool toRight(XrVector3f m, Vec2 p, Vec2 &out, XrVector3f *slopeOut = nullptr, XrVector3f *rayOut = nullptr) const {
        const XrVector3f s = slope(left, p);
        const XrVector3f q = rotate(turn, s) + shift * dot(m, s);
        if (q.z < 0.1f) return false;
        out = {right.focal * q.x / q.z + right.centerX, right.focal * q.y / q.z + right.centerY};
        if (slopeOut) *slopeOut = s;
        if (rayOut) *rayOut = q;
        return true;
    }

    // Agreement of the two images, -1..1, whatever their brightness and contrast.
    float match(XrVector3f m, int level) const {
        double n = 0, sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        for (Vec2 p : points) {
            Vec2 q;
            if (!toRight(m, p, q)) continue;
            const float a = leftImage.at(p, level), b = rightImage.at(q, level);
            if (a < 0 || b < 0) continue;
            n++, sa += a, sb += b, saa += a * a, sbb += b * b, sab += a * b;
        }
        if (n < points.size() * 0.6) return -1;
        const double va = saa / n - sa * sa / n / n, vb = sbb / n - sb * sb / n / n;
        if (va < 1 || vb < 1) return -1;
        return static_cast<float>((sab / n - sa * sb / n / n) / std::sqrt(va * vb));
    }

    // The plane of the face from both images, starting from the rough surface.
    bool placeFace(const Surface &surface, Vec2 middlePixel, XrVector3f &m, Mat3 &covariance, float &agree) {
        // fitSurface found it exactly level or upright: more certain than the depth map's own slope.
        const float up = std::abs(surface.normal.y);
        tilt = up == 1 || up == 0 ? 0.012 : 0.035;
        const XrVector3f normal = rotate(inverse(left.pose.orientation), surface.normal),
                         inCamera = toLocal(left.pose, surface.point);
        const XrVector3f rough = normal * (1 / dot(normal, inCamera)), middle = slope(left, middlePixel);
        // The depth map can be well off, mostly too far, so try a wide range of distances first.
        float bestScale = 1, bestMatch = -1;
        for (float scale = 0.85f; scale < 1.4f; scale += 0.004f) {
            const float found = match(rough * scale, 2);
            if (found > bestMatch) bestMatch = found, bestScale = scale;
        }
        if (bestMatch < 0.4f) return false;
        m = rough * bestScale;
        for (int level : {2, 1, 0})
            if (!refine(m, middle, rough, level, covariance)) return false;
        agree = match(m, 0);
        return agree >= 0.6f;
    }

    // Moves m to where the images differ least. `prior` keeps a tilt the images say nothing about close to the
    // surface's own. `covariance` gets the expected error of m.
    bool refine(XrVector3f &m, XrVector3f centre, XrVector3f prior, int level, Mat3 &covariance) const {
        const XrVector3f priorTilt = prior * (1 / dot(prior, centre));
        for (int round = 0; round < 12; round++) {
            struct Term {
                float a, b;
                std::array<double, 3> d;
            };
            std::vector<Term> terms;
            terms.reserve(points.size());
            double sa = 0, sb = 0, saa = 0, sbb = 0;
            const float h = static_cast<float>(1 << level) * 0.5f;
            for (Vec2 p : points) {
                Vec2 q;
                XrVector3f s, ray;
                if (!toRight(m, p, q, &s, &ray)) continue;
                const float a = leftImage.at(p, level), b = rightImage.at(q, level);
                const float xl = rightImage.at({q.x - h, q.y}, level), xr = rightImage.at({q.x + h, q.y}, level),
                            yl = rightImage.at({q.x, q.y - h}, level), yr = rightImage.at({q.x, q.y + h}, level);
                if (a < 0 || b < 0 || xl < 0 || xr < 0 || yl < 0 || yr < 0) continue;
                const float gx = (xr - xl) / (2 * h), gy = (yr - yl) / (2 * h);
                // How the pixel in the right image moves with 1 / z, then with m.
                const float ux = right.focal * (shift.x - ray.x / ray.z * shift.z) / ray.z,
                            uy = right.focal * (shift.y - ray.y / ray.z * shift.z) / ray.z;
                const double g = gx * ux + gy * uy;
                terms.push_back({a, b, {g * s.x, g * s.y, g * s.z}});
                sa += a, sb += b, saa += a * a, sbb += b * b;
            }
            const double n = static_cast<double>(terms.size());
            if (n < points.size() * 0.6 || n < 50) return false;
            const double ma = sa / n, mb = sb / n, da = std::sqrt(std::max(saa / n - ma * ma, 1e-6)),
                         db = std::sqrt(std::max(sbb / n - mb * mb, 1e-6));
            if (da < 1 || db < 1) return false;

            std::vector<double> sizes;
            for (const Term &t : terms) sizes.push_back(std::abs((t.b - mb) / db - (t.a - ma) / da));
            std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
            const double sigma = std::max(1.48 * sizes[sizes.size() / 2], 0.02);

            Mat3 jj{};
            std::array<double, 3> jr{};
            for (const Term &t : terms) {
                const double r = (t.b - mb) / db - (t.a - ma) / da;
                const double w = 1 / (sigma * sigma) * std::min(1.0, 1.5 * sigma / std::max(std::abs(r), 1e-9));
                for (int i = 0; i < 3; i++) {
                    jr[i] += w * t.d[i] / db * r;
                    for (int j = 0; j < 3; j++) jj[i][j] += w * t.d[i] * t.d[j] / (db * db);
                }
            }
            // Neighbouring samples share their errors, so they count for less than their number.
            constexpr double kShared = 0.25;
            for (int i = 0; i < 3; i++) {
                jr[i] *= kShared;
                for (int j = 0; j < 3; j++) jj[i][j] *= kShared;
            }
            const double mc = dot(m, centre);
            const std::array<double, 3> mv{m.x, m.y, m.z}, cv{centre.x, centre.y, centre.z},
                pv{priorTilt.x, priorTilt.y, priorTilt.z};
            for (int k = 0; k < 3; k++) {
                const double r = mv[k] / mc - pv[k];
                std::array<double, 3> d;
                for (int i = 0; i < 3; i++) d[i] = ((i == k ? 1.0 : 0.0) - mv[k] / mc * cv[i]) / mc;
                for (int i = 0; i < 3; i++) {
                    jr[i] += d[i] * r / (tilt * tilt);
                    for (int j = 0; j < 3; j++) jj[i][j] += d[i] * d[j] / (tilt * tilt);
                }
            }
            if (!invert(jj, covariance)) return false;
            const XrVector3f step = multiply(covariance, jr);
            m = m - step;
            if (!(dot(m, centre) > 0.05f)) return false;
            if (::length(step) < 1e-5f) break;
        }
        return true;
    }
};

// Where one end of the object is, from its edge in both images. The faces in between can lie higher or lower than
// the ends, as the keys of a keyboard do. `from` and `to` are the end's corners, `plane` the face's own estimate.
// `sigma` is the expected error of the distance. False when the edge runs along the line between the cameras or is
// not found again in the right image.
bool placeEnd(const Stereo &stereo, Vec2 from, Vec2 to, Vec2 centre, float polarity, XrVector3f plane,
              XrVector3f &out, float &sigma, float where = 0.4f) {
    const Vec2 at = from + (to - from) * where;
    Vec2 a, b, c, p, q;
    if (!stereo.toRight(plane, from, a) || !stereo.toRight(plane, to, b) || !stereo.toRight(plane, centre, c) ||
        !stereo.toRight(plane, at, p) || !stereo.toRight(plane * 1.02f, at, q))
        return false;
    Line found;
    float rms;
    if (!refineLine(stereo.rightImage, a + (b - a) * 0.12f, b - (b - a) * 0.12f, c, polarity, 14, found, rms))
        return false;
    // The same edge, not another one nearby: it has to run the same way, within ten degrees.
    const Vec2 expected = (b - a) * (1 / length(b - a));
    if (std::abs(dot(expected, found.direction)) < 0.985f) return false;
    const Vec2 epipolar = (q - p) * (1 / length(q - p)), normal{-found.direction.y, found.direction.x};
    const float crossing = dot(epipolar, normal);
    if (std::abs(crossing) < 0.5f) return false;
    // How far along the line the edge crosses, in steps of 2 % of 1 / z.
    const float moved = dot(found.point - p, normal) / crossing / length(q - p);
    if (std::abs(moved) > 5) return false;
    const XrVector3f s = slope(stereo.left, at);
    const float inverseZ = dot(plane, s) * (1 + 0.02f * moved);
    out = s * (1 / inverseZ);
    sigma = 0.4f / std::abs(crossing) / length(q - p) * 0.02f / inverseZ;
    return true;
}

// The face's plane from the object's two long sides, for an upright object such as a door: its ends run along the
// line between the cameras and its face is often plain, but its sides are clear in both images. `corners` as in
// measureRect. Starts from `m` and replaces it. `far` uses only the first side, for its distance.
bool placeSides(const Stereo &stereo, const Vec2 corners[4], const float polarity[2], bool far, XrVector3f &m,
                Mat3 &covariance) {
    const Vec2 middle = (corners[0] + corners[1] + corners[2] + corners[3]) * 0.25f;
    const XrVector3f centre = slope(stereo.left, middle), before = m;
    Mat3 jj{}, inverted;
    std::array<double, 3> jr{};
    double sum = 0;
    int count = 0;
    for (int side = 0; side < (far ? 1 : 2); side++)
        for (float where : {0.15f, 0.5f, 0.85f}) {
            const Vec2 from = corners[side], to = corners[side + 2];
            XrVector3f p;
            float sigma;
            if (!placeEnd(stereo, from, to, middle, polarity[side], before, p, sigma, where)) return false;
            const XrVector3f s = slope(stereo.left, from + (to - from) * where);
            const double w = p.z * p.z / sigma; // 1 / the error of 1 / z
            const std::array<double, 3> d{s.x, s.y, s.z};
            for (int i = 0; i < 3; i++) {
                jr[i] += w * w * d[i] / p.z;
                for (int j = 0; j < 3; j++) jj[i][j] += w * w * d[i] * d[j];
            }
            sum += dot(before, centre) / dot(before, s) / p.z;
            count++;
        }
    // The way it leans stays close to what is known where the sides do not tell.
    const double mc = sum / count, lean = far ? 0.002 : stereo.tilt;
    const XrVector3f prior = before * static_cast<float>(mc / dot(before, centre));
    const std::array<double, 3> pv{prior.x, prior.y, prior.z};
    for (int i = 0; i < 3; i++) {
        const double w = 1 / (lean * mc);
        jr[i] += w * w * pv[i];
        jj[i][i] += w * w;
    }
    if (!invert(jj, inverted)) return false;
    const XrVector3f solved = multiply(inverted, jr);
    if (!(dot(solved, centre) > 0.05f)) return false;
    m = solved, covariance = inverted;
    return true;
}

float median(std::vector<float> v) {
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

} // namespace

const char *fitSurface(const std::vector<XrVector3f> &points, XrVector3f at, XrVector3f eye, Surface &out) {
    constexpr const char *kNotFlat = "No flat surface there";
    const float distance = length(at - eye), reach = 0.3f * distance;
    // The depth map gets rougher with distance.
    const float rough = std::max(0.012f, 0.02f * distance);
    std::vector<XrVector3f> near;
    for (XrVector3f p : points)
        if (length(p - at) < reach) near.push_back(p);
    out.near = static_cast<int>(near.size());
    if (near.size() < 50) return kNotFlat;

    std::minstd_rand random(1);
    std::vector<XrVector3f> best;
    for (int round = 0; round < 80; round++) {
        const XrVector3f a = near[random() % near.size()], b = near[random() % near.size()],
                         c = near[random() % near.size()];
        const XrVector3f n = cross(b - a, c - a);
        if (length(n) < 1e-5f) continue;
        const XrVector3f normal = unit(n);
        std::vector<XrVector3f> close;
        for (XrVector3f p : near)
            if (std::abs(dot(p - a, normal)) < rough) close.push_back(p);
        if (close.size() > best.size()) best = close;
    }
    out.flat = static_cast<int>(best.size());
    if (best.size() < near.size() / 3) return kNotFlat;

    XrVector3f mean{};
    for (XrVector3f p : best) mean = mean + p;
    mean = mean * (1.0f / best.size());
    // The normal is the direction the points spread least in: power iteration on the inverse scatter matrix.
    Mat3 scatter{}, inverted;
    for (XrVector3f p : best) {
        const XrVector3f q = p - mean;
        const std::array<double, 3> d{q.x, q.y, q.z};
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) scatter[i][j] += d[i] * d[j] / best.size();
    }
    for (int i = 0; i < 3; i++) scatter[i][i] += 1e-9;
    if (!invert(scatter, inverted)) return kNotFlat;
    XrVector3f normal = unit(eye - mean);
    for (int i = 0; i < 20; i++) normal = unit(multiply(inverted, {normal.x, normal.y, normal.z}));

    if (std::abs(normal.y) > 0.97f) normal = {0, normal.y > 0 ? 1.0f : -1.0f, 0};
    else if (std::abs(normal.y) < 0.22f) normal = unit({normal.x, 0, normal.z});
    if (dot(normal, eye - mean) < 0) normal = normal * -1.0f;
    // Seen too flat, a surface tells too little about lengths on it.
    if (dot(normal, unit(eye - at)) < 0.2f) return "Look at it more from above";
    const XrVector3f ray = at - eye;
    out.point = eye + ray * (dot(mean - eye, normal) / dot(ray, normal));
    out.normal = normal;
    return nullptr;
}

namespace {

// The diameter of a flat round object. `found` is where the grid search saw it.
Measurement measureRound(const CameraView &left, const CameraView &right, const Pyramid &leftImage,
                         const Pyramid &rightImage, const Surface &surface, const Grid &grid, const Round &found) {
    Measurement result;
    result.round = true;
    auto pixel = [&](float r, float angle) {
        return project(left, grid.at(found.centre + Vec2{std::cos(angle), std::sin(angle)} * r));
    };
    result.outlineCount = Measurement::kOutline;
    for (int i = 0; i < Measurement::kOutline; i++) {
        const float a = i * 6.2831853f / Measurement::kOutline;
        result.outline[i] = grid.at(found.centre + Vec2{std::cos(a), std::sin(a)} * found.radius);
    }
    auto fail = [&](const char *why) {
        result.problem = why;
        return result;
    };

    // The rim to a fraction of a pixel, along spokes.
    constexpr int kSpokes = 120, kSteps = 32; // half pixels to either side
    std::vector<Vec2> rim;
    for (int i = 0; i < kSpokes; i++) {
        const float angle = i * 6.2831853f / kSpokes;
        const Vec2 at = pixel(found.radius, angle), outer = pixel(found.radius * 1.05f, angle);
        const Vec2 out = (outer - at) * (1 / std::max(length(outer - at), 1e-3f));
        std::array<float, 2 * kSteps + 1> v;
        bool whole = true;
        for (int k = -kSteps; k <= kSteps; k++) {
            v[k + kSteps] = leftImage.at(at + out * (k * 0.5f), 0);
            whole &= v[k + kSteps] >= 0;
        }
        if (!whole) continue;
        std::array<float, 2 * kSteps + 1> step{};
        int best = -1;
        for (int k = 4; k <= 2 * kSteps - 4; k++) {
            for (int j = 1; j <= 4; j++) step[k] += (v[k + j] - v[k - j]) / 4 * found.polarity;
            // Nearer the coarse circle is likelier.
            const float worth = std::min(step[k], 60.0f) - 0.4f * std::abs(k - kSteps);
            if (step[k] > 0.6f * fullStep(v[k]) &&
                (best < 0 || worth > std::min(step[best], 60.0f) - 0.4f * std::abs(best - kSteps)))
                best = k;
        }
        if (best < 5 || best > 2 * kSteps - 5) continue;
        const float l = step[best - 1], c = step[best], r = step[best + 1], bend = l - 2 * c + r;
        const float shift = bend < -1e-3f ? std::clamp(0.5f * (l - r) / bend, -1.0f, 1.0f) : 0;
        rim.push_back(at + out * ((best - kSteps + shift) * 0.5f));
    }
    if (rim.size() < kSpokes * 6 / 10) return fail("The round edge is not clear enough");

    Stereo stereo(left, right, leftImage, rightImage);
    for (float r = 0.05f; r < 0.95f; r += 0.045f)
        for (int i = 0; i < 80; i++) stereo.points.push_back(pixel(found.radius * r, i * 6.2831853f / 80));
    const Vec2 middle = pixel(0, 0);
    // The circle on a plane close to `m`. The face can be too plain or too striped to tell its distance well. The
    // rim's left and right parts are clear in both images, so they set the scale.
    struct Circle {
        XrVector3f m, centre, u, v;
        Vec2 c;
        float radius = 0, spread = 0, unsure = 0; // unsure: expected error of the scale, as a part of it
    };
    auto fit = [&](XrVector3f m, Circle &out) {
        std::vector<float> scales;
        for (Vec2 p : rim) {
            Vec2 q, further, inner;
            if (!stereo.toRight(m, p, q) || !stereo.toRight(m * 1.05f, p, further) ||
                !stereo.toRight(m, p + (middle - p) * 0.05f, inner))
                continue;
            const Vec2 along = further - q;
            const float per = length(along) / 0.05f; // pixels for all of 1 / z
            const Vec2 way = along * (1 / std::max(length(along), 1e-6f)), in = inner - q;
            const float facing = dot(way, in) / std::max(length(in), 1e-6f); // 1 or -1 where the rim stands across it
            if (std::abs(facing) < 0.75f) continue;
            std::array<float, 65> v, step{};
            bool whole = true;
            for (int k = 0; k < 65; k++) {
                v[k] = rightImage.at(q + way * ((k - 32) * 0.5f), 0);
                whole &= v[k] >= 0;
            }
            if (!whole) continue;
            int best = -1;
            for (int k = 4; k <= 60; k++) {
                for (int j = 1; j <= 4; j++) step[k] += (v[k - j] - v[k + j]) / 4 * found.polarity * (facing > 0 ? 1.0f : -1.0f);
                if (step[k] > 0.6f * fullStep(v[k]) && (best < 0 || step[k] > step[best])) best = k;
            }
            if (best < 5 || best > 59) continue;
            const float l = step[best - 1], c = step[best], r = step[best + 1], bend = l - 2 * c + r;
            const float shift = bend < -1e-3f ? std::clamp(0.5f * (l - r) / bend, -1.0f, 1.0f) : 0;
            scales.push_back(1 + (best - 32 + shift) * 0.5f / per);
        }
        if (scales.size() < 12) return false;
        const float scale = median(scales);
        std::vector<float> apart;
        for (float one : scales) apart.push_back(std::abs(one - scale));
        const float unsure = median(apart);
        if (unsure > 0.02f) return false;
        m = m * scale;

        // The rim on the face's plane, and the circle through it without the points that stand out.
        const XrVector3f normal = unit(m), centre = slope(left, middle) * (1 / dot(m, slope(left, middle)));
        const XrVector3f u = unit(cross(normal, {0, 1, 0})), v = cross(normal, u);
        std::vector<Vec2> points;
        for (Vec2 p : rim) {
            const XrVector3f s = slope(left, p), q = s * (1 / dot(m, s)) - centre;
            points.push_back({dot(q, u), dot(q, v)});
        }
        Vec2 c;
        float radius = 0, spread = 0;
        for (int round = 0; round < 5; round++) {
            Mat3 a{}, inverted;
            std::array<double, 3> b{};
            for (Vec2 p : points) {
                const std::array<double, 3> d{p.x, p.y, 1};
                const double w = p.x * p.x + p.y * p.y;
                for (int i = 0; i < 3; i++) {
                    b[i] += d[i] * w;
                    for (int j = 0; j < 3; j++) a[i][j] += d[i] * d[j];
                }
            }
            if (points.size() < kSpokes / 2 || !invert(a, inverted)) return false;
            const XrVector3f solved = multiply(inverted, b);
            c = {solved.x / 2, solved.y / 2};
            radius = std::sqrt(std::max(solved.z + c.x * c.x + c.y * c.y, 1e-9f));
            std::vector<float> off;
            for (Vec2 p : points) off.push_back(std::abs(length(p - c) - radius));
            std::nth_element(off.begin(), off.begin() + off.size() / 2, off.end());
            spread = off[off.size() / 2];
            const float limit = std::max(3 * spread, 0.0005f);
            std::erase_if(points, [&](Vec2 p) { return std::abs(length(p - c) - radius) > limit; });
        }
        out = {m, centre, u, v, c, radius, spread, std::max(unsure, 0.002f)};
        return true;
    };

    // The face matched in both images can come out tilted when it is plain; the rough surface is the other try.
    // On the right plane the rim is a circle.
    const XrVector3f normalHere = rotate(inverse(left.pose.orientation), surface.normal);
    const XrVector3f roughPlane = normalHere * (1 / dot(normalHere, toLocal(left.pose, surface.point)));
    XrVector3f matched;
    Mat3 covariance{};
    Circle best, other;
    bool known = stereo.placeFace(surface, middle, matched, covariance, result.match) && fit(matched, best);
    if (fit(roughPlane, other) && (!known || other.spread / other.radius < best.spread / best.radius))
        best = other, known = true;
    if (!known) return fail("The two cameras do not agree yet");
    result.match = stereo.match(best.m, 0);
    const auto &[m, centre, u, v, c, radius, spread, unsure] = best;
    if (spread > 0.01f * radius) return fail("Not round enough");
    result.metres = 2 * radius;
    if (!(result.metres > 0.02f && result.metres < 3)) return fail("The round edge is not clear enough");
    const XrVector3f at = centre + u * c.x + v * c.y;
    result.centre = transform(left.pose, at);
    result.a = transform(left.pose, at - u * radius);
    result.b = transform(left.pose, at + u * radius);
    result.alongA = result.alongB = rotate(left.pose.orientation, v);
    // An error in the distance goes straight into the diameter.
    result.sigma = result.metres * unsure;
    return result;
}

Measurement measureRect(const CameraView &left, const CameraView &right, const Pyramid &leftImage,
                        const Pyramid &rightImage, const Surface &surface, const Grid &grid, Rect rect) {
    Measurement result;
    auto fail = [&](const char *why) {
        result.problem = why;
        return result;
    };
    // The four sides in the image, each fitted to the pixels.
    auto pixel = [&](float x, float y) { return project(left, grid.at(rect.toGrid({x, y}))); };
    const Vec2 centre = pixel((rect.x0 + rect.x1) / 2, (rect.y0 + rect.y1) / 2);
    const float reach = std::clamp(4.0f * grid.cell / length(grid.origin - left.pose.position) * left.focal, 8.0f, 14.0f);
    const float w = rect.x1 - rect.x0, h = rect.y1 - rect.y0;
    Line top, bottom, start, end;
    float topRms, bottomRms, startRms, endRms;
    const float x0 = rect.x0 + w * 0.04f, x1 = rect.x1 - w * 0.04f, y0 = rect.y0 + h * 0.12f, y1 = rect.y1 - h * 0.12f;
    auto fitSide = [&](Vec2 from, Vec2 to, float &polarity, Line &line, float &rms) {
        const float given = polarity;
        // The side may step the other way right at the edge than in the coarser grid, at a gap or a shadow.
        // So look a little further for the expected edge before taking the other one, the far side of a gap.
        for (const auto &[p, far] : {Vec2{given, reach}, Vec2{given, 1.8f * reach}, Vec2{-given, reach}})
            if (refineLine(leftImage, from, to, centre, polarity = p, far, line, rms)) return true;
        // The rough surface can be tilted, which turns the outline: look over a wider band first.
        const float wide = std::clamp(0.05f * length(to - from), 24.0f, 56.0f);
        for (float p : {given, -given}) {
            Line coarse;
            if (!refineLine(leftImage, from, to, centre, polarity = p, wide, coarse, rms, 2)) continue;
            auto onto = [&](Vec2 q) { return coarse.point + coarse.direction * dot(q - coarse.point, coarse.direction); };
            if (refineLine(leftImage, onto(from), onto(to), centre, p, 6, line, rms)) return true;
        }
        return false;
    };
    if (!fitSide(pixel(x0, rect.y0), pixel(x1, rect.y0), rect.polarity[0], top, topRms) ||
        !fitSide(pixel(x0, rect.y1), pixel(x1, rect.y1), rect.polarity[1], bottom, bottomRms))
        return fail("The sides are not straight enough");
    if (!fitSide(pixel(rect.x0, y0), pixel(rect.x0, y1), rect.polarity[2], start, startRms) ||
        !fitSide(pixel(rect.x1, y0), pixel(rect.x1, y1), rect.polarity[3], end, endRms))
        return fail("No clear ends");
    Vec2 corners[4]; // start-top, start-bottom, end-top, end-bottom
    if (!intersect(start, top, corners[0]) || !intersect(start, bottom, corners[1]) ||
        !intersect(end, top, corners[2]) || !intersect(end, bottom, corners[3]))
        return fail("No clear ends");

    // The near side of a thick object shows its front face, whose lower edge lies below the top face. The far edge
    // always belongs to the top face, so that side comes first and is the one measured along.
    auto away = [&](Vec2 p) {
        const XrVector3f ray = rotate(left.pose.orientation, slope(left, p));
        return dot(surface.point - left.pose.position, surface.normal) / dot(ray, surface.normal);
    };
    if (away((corners[0] + corners[2]) * 0.5f) < away((corners[1] + corners[3]) * 0.5f)) {
        std::swap(corners[0], corners[1]);
        std::swap(corners[2], corners[3]);
        std::swap(rect.polarity[0], rect.polarity[1]);
    }

    Stereo stereo(left, right, leftImage, rightImage);
    // Samples over the far part of the face and just past its edges.
    const int nx = 90, ny = std::clamp(static_cast<int>(90 * h / w), 10, 40);
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            const float u = -0.004f + 1.008f * i / (nx - 1), v = -0.02f + 0.62f * j / (ny - 1);
            const Vec2 a = corners[0] + (corners[1] - corners[0]) * v, b = corners[2] + (corners[3] - corners[2]) * v;
            stereo.points.push_back(a + (b - a) * u);
        }
    XrVector3f m;
    Mat3 covariance{};
    const Vec2 middlePixel = (corners[0] + corners[1] + corners[2] + corners[3]) * 0.25f;
    const bool face = stereo.placeFace(surface, middlePixel, m, covariance, result.match);
    const XrVector3f normalHere = rotate(inverse(left.pose.orientation), surface.normal);
    const XrVector3f rough = normalHere * (1 / dot(normalHere, toLocal(left.pose, surface.point)));
    // Ends that run along the line between the cameras say nothing about the distance; then the long sides do.
    Vec2 q, further;
    const Vec2 alongEnd = corners[1] - corners[0] + corners[3] - corners[2];
    const bool upright = stereo.toRight(rough, middlePixel, q) && stereo.toRight(rough * 1.05f, middlePixel, further) &&
                         std::abs(dot(alongEnd, further - q)) > 0.87f * length(alongEnd) * length(further - q);
    if (upright) {
        // How well the images agree right at the two sides tells the better start.
        Stereo sides(left, right, leftImage, rightImage);
        for (int side = 0; side < (rect.widthUnsure ? 1 : 2); side++)
            for (int i = 0; i < 60; i++)
                for (float inward = 0; inward < 13; inward++) {
                    const Vec2 p = corners[side] + (corners[side + 2] - corners[side]) * (0.05f + 0.9f * i / 59);
                    const Vec2 in = corners[1 - side] - corners[side];
                    sides.points.push_back(p + in * ((inward - 2) / std::max(length(in), 1.0f)));
                }
        XrVector3f best{};
        Mat3 bestCovariance{};
        float most = 0.6f;
        for (XrVector3f start : {m, rough, rough * 1.08f}) {
            if (!face && start.x == m.x && start.y == m.y && start.z == m.z) continue;
            Mat3 c{};
            if (!placeSides(stereo, corners, &rect.polarity[0], rect.widthUnsure, start, c)) continue;
            if (const float agree = sides.match(start, 0); agree > most)
                most = agree, best = start, bestCovariance = c;
        }
        if (most > 0.6f) m = best, covariance = bestCovariance, result.match = most, result.how = "sides";
        else if (!face) return fail("The two cameras do not agree yet");
    } else if (!face) {
        return fail("The two cameras do not agree yet");
    }
    // The depth map is up to 13 % too far, hardly ever too near, and a thick object is nearer than what it lies on.
    if (const float off = dot(rough, slope(left, middlePixel)) / dot(m, slope(left, middlePixel)); off < 0.74f || off > 1.06f)
        return fail("Cameras and depth do not agree yet");

    XrVector3f shift{};
    auto ends = [&](XrVector3f plane, XrVector3f &a, XrVector3f &b) {
        XrVector3f p[4];
        for (int i = 0; i < 4; i++) {
            const XrVector3f s = slope(left, corners[i]);
            p[i] = s * (1 / dot(plane, s));
        }
        a = p[0], b = p[2];
        // Where to draw the line: the same length, moved onto the middle of the face.
        shift = ((p[1] + p[3]) - (p[0] + p[2])) * 0.2f;
    };
    XrVector3f a, b;
    ends(m, a, b);
    // The far part of each end, away from the front face of a thick object.
    XrVector3f ownA, ownB;
    float sigmaA = 0, sigmaB = 0;
    const bool own = placeEnd(stereo, corners[0], corners[1], middlePixel, rect.polarity[2], m, ownA, sigmaA) &&
                     placeEnd(stereo, corners[2], corners[3], middlePixel, rect.polarity[3], m, ownB, sigmaB);
    if (own) a = ownA, b = ownB, shift = {}, result.how = "ends";
    result.metres = length(b - a);
    auto onFace = [&](Vec2 p) {
        const XrVector3f q = slope(left, p);
        return q * (1 / dot(m, q));
    };
    result.centre = transform(left.pose, (onFace(corners[0]) + onFace(corners[1]) + onFace(corners[2]) +
                                          onFace(corners[3])) * 0.25f);
    result.width = length((onFace(corners[1]) + onFace(corners[3]) - onFace(corners[0]) - onFace(corners[2])) * 0.5f);
    // Along the ends as the face's plane has them; good enough to draw.
    auto along = [&](int i, int j) {
        const XrVector3f p = slope(left, corners[i]), q = slope(left, corners[j]);
        return rotate(left.pose.orientation, unit(q * (1 / dot(m, q)) - p * (1 / dot(m, p))));
    };
    result.alongA = along(0, 1);
    result.alongB = along(2, 3);
    result.a = transform(left.pose, a + shift);
    result.b = transform(left.pose, b + shift);
    if (!(result.metres > 0.02f && result.metres < 5)) return fail("Look at the object");

    // Expected error: from the plane, and from placing the two ends in the image.
    double variance = 0;
    std::array<double, 3> g;
    const float tiny = 1e-3f;
    const XrVector3f axes[3] = {{tiny, 0, 0}, {0, tiny, 0}, {0, 0, tiny}};
    for (int i = 0; i < 3; i++) {
        XrVector3f c, d;
        ends(m + axes[i], c, d);
        g[i] = (length(d - c) - result.metres) / tiny;
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) variance += g[i] * covariance[i][j] * g[j];
    if (own) {
        const XrVector3f along = unit(b - a);
        const float da = dot(a, along) / a.z * sigmaA, db = dot(b, along) / b.z * sigmaB;
        variance = da * da + db * db;
    }
    const float place = 0.3f * (a.z + b.z) / 2 / left.focal;
    result.sigma = static_cast<float>(std::sqrt(variance + 2 * place * place));
    return result;
}

// ---- Gaps -------------------------------------------------------------------------------------------------

// The space between two battens: two parallel edges, lighter on the outside, in cells around the grid's centre.
struct Band {
    float angle = 0, y0 = 0, y1 = 0, x0 = 0, x1 = 0; // x: the stretch along the edges where both are seen
    float clear = 0;                                 // the fainter side
    int wide0 = 0, wide1 = 0;                        // of the battens; 0 when not seen
};

int thinnest(const Grid &grid) { return static_cast<int>(0.032f / grid.cell); } // cells

// `most` battens to either side; with 1 only the nearest. The gap can end near the point, at a wall or a stairwell,
// so the stretch looked at may lie to one side of it. `thin`: the least width of a batten, cells; ridges in insulation
// are thinner.
void searchBand(const Field &f, float angle, size_t most, int thin, std::vector<Band> &out) {
    Field seen(f.size());
    for (size_t i = 0; i < f.size(); i++) seen[i] = f[i] >= 0 ? 1.0f : 0.0f;
    const Sums rows(f, true), whole(seen, true);
    // A batten's lit side can be a thin line much brighter than its front, so brightness is compared over a wide strip.
    constexpr int mid = kGrid / 2, kWidest = 45, kWide = 7, kParts = 4;
    struct Side {
        int y, wide; // wide: 0 when its other edge is not seen
        float clear;
    };
    for (int half : {120, 60})
        for (int shift = -120; shift <= 120; shift += 30) {
            if (std::abs(shift) > half + 20) continue;
            const int from = mid + shift - half, part = 2 * half / kParts;
            // Per row: how much lighter it gets downward, and how clearly in every part of the stretch.
            std::vector<float> step(kGrid), clear(kGrid);
            std::vector<float> light(static_cast<size_t>(kGrid) * kParts);
            for (int y = 0; y < kGrid; y++)
                for (int k = 0; k < kParts; k++) {
                    const int x = from + k * part;
                    light[static_cast<size_t>(y) * kParts + k] =
                        whole.mean(y, x, x + part) > 0.999f ? rows.mean(y, x, x + part) : -1;
                }
            for (int k = 0; k < kParts; k++)
                for (int y = kWide + 1; y < kGrid - kWide - 1; y++) {
                    float above = 0, below = 0;
                    bool all = true;
                    for (int d = 1; d <= kWide; d++) {
                        const float a = light[static_cast<size_t>(y - d) * kParts + k],
                                    b = light[static_cast<size_t>(y + d) * kParts + k];
                        all &= a >= 0 && b >= 0;
                        above += a / kWide, below += b / kWide;
                    }
                    if (!all) continue;
                    step[y] += (below - above) / kParts;
                    clear[y] += std::clamp((below - above) / (2 * fullStep((above + below) / 2)), -1.0f, 1.0f) / kParts;
                }
            auto peak = [&](int y, int sign) {
                for (int d = 1; d <= 4; d++)
                    if (sign * step[y + d] > sign * step[y] || sign * step[y - d] > sign * step[y]) return false;
                return true;
            };
            auto level = [&](int y) {
                float sum = 0;
                for (int k = 0; k < kParts; k++) sum += light[static_cast<size_t>(std::clamp(y, 0, kGrid - 1)) * kParts + k];
                return sum / kParts;
            };
            // Pointing at a batten itself means the gap beside it, on the nearer side, not the one that runs on behind it.
            int start = mid;
            int leaves[2] = {};
            for (int side = 0; side < 2; side++)
                for (int d = -4; d <= kWidest && !leaves[side]; d++) {
                    const int way = side ? 1 : -1, y = mid + d * way;
                    if (way * clear[y] > 0.45f && d > 0 && peak(y, way)) break; // something lighter begins: this is a gap
                    if (-way * clear[y] > 0.7f && peak(y, -way)) leaves[side] = y; // clearer than a ridge in insulation
                }
            if (leaves[0] && leaves[1] && leaves[1] - leaves[0] >= thin && leaves[1] - leaves[0] <= kWidest)
                start = mid - leaves[0] < leaves[1] - mid ? leaves[0] - 8 : leaves[1] + 8;
            auto battens = [&](int way) {
                std::vector<Side> found;
                // An edge just behind the point counts too: in a narrow gap one is always close.
                for (int y = start == mid ? mid - 4 * way : start + way; y > 12 && y < kGrid - 12 && found.size() < most; y += way) {
                    if (way * clear[y] < 0.45f || !peak(y, way)) continue;
                    int end = 0; // its other edge
                    const float dark = level(y - 4 * way), lit = level(y + 5 * way);
                    for (int d = 6; d <= kWidest && !end; d++) {
                        const int o = y + d * way;
                        if (o <= 12 || o >= kGrid - 12) break;
                        if (-way * clear[o] > 0.35f && peak(o, -way)) {
                            // A knot or a shadow on the batten is not its end: that is as dark as the gap.
                            if (d >= thin || level(o + 5 * way) < dark + 0.6f * (lit - dark)) end = o;
                        } else if (d >= thin && way * clear[o] > 0.7f && peak(o, way) && level(o + 5 * way) - lit < lit - dark) {
                            end = o; // against a wall that is lighter still; a big step is from a dark side to the front
                        }
                    }
                    if (end ? std::abs(end - y) < thin : way * clear[y] < 0.8f) continue;
                    // A few degrees off, the edge is spread over many rows: how much of the step is in the middle ones?
                    float sharp = 0;
                    for (int d = -3; d <= 3; d++) {
                        float across = 0;
                        for (int k = 0; k < kParts; k++)
                            across += (light[static_cast<size_t>(y + d + 2) * kParts + k] -
                                       light[static_cast<size_t>(y + d - 2) * kParts + k]) / kParts;
                        sharp = std::max(sharp, std::min(1.0f, way * across / std::max(1.0f, std::abs(step[y]))));
                    }
                    found.push_back({y, std::abs(end ? end - y : 0), (0.4f + 0.6f * sharp) *
                                     (end ? 0.5f * way * clear[y] + 0.5f * std::abs(clear[end]) : 0.7f * way * clear[y])});
                    y = end ? end : y + 8 * way;
                }
                return found;
            };
            for (const Side &a : battens(-1))
                for (const Side &b : battens(1)) {
                    if (b.y - a.y < 8) continue;
                    // Two battens of one ceiling are about as wide.
                    const float same = a.wide && b.wide ? std::min(a.wide, b.wide) / static_cast<float>(std::max(a.wide, b.wide)) : 0.6f;
                    out.push_back({angle, static_cast<float>(a.y - mid), static_cast<float>(b.y - mid),
                                   static_cast<float>(shift - half), static_cast<float>(shift + half),
                                   std::min(a.clear, b.clear) * std::min(1.0f, 1.15f * same), a.wide, b.wide});
                }
        }
}

// The same band with its direction taken from the edge itself: a few degrees off, one end of the line lies on the
// batten's front and the other on its side.
Band straighten(const CameraView &left, const Pyramid &leftImage, const Grid &grid, const Band &band) {
    Rect turn;
    turn.angle = band.angle;
    auto pixel = [&](float x, float y) { return project(left, grid.at(turn.toGrid({x, y}))); };
    const XrVector3f normal = cross(grid.x, grid.y);
    auto inGrid = [&](Vec2 p) {
        const XrVector3f ray = rotate(left.pose.orientation, slope(left, p)), to = grid.origin - left.pose.position;
        const XrVector3f at = left.pose.position + ray * (dot(to, normal) / dot(ray, normal)) - grid.origin;
        return Vec2{dot(at, grid.x), dot(at, grid.y)};
    };
    Band best = band;
    const float centre = (band.x0 + band.x1) / 2;
    for (float y : {band.y0, band.y1}) {
        Line line;
        float rms;
        if (!refineLine(leftImage, pixel(band.x0, y), pixel(band.x1, y), pixel(centre, (band.y0 + band.y1) / 2), 1, 24,
                        line, rms))
            continue;
        const Vec2 d = inGrid(line.point + line.direction * 50) - inGrid(line.point - line.direction * 50);
        const Vec2 x = turn.toGrid({1, 0}), across = turn.toGrid({0, 1});
        const float off = std::atan(dot(d, across) / dot(d, x));
        if (!(std::abs(off) < 0.2f)) continue;
        const float angle = band.angle + off;
        std::vector<Band> again;
        searchBand(sampleGrid(left, leftImage, grid, angle), angle, 2, thinnest(grid), again);
        for (const Band &b : again)
            if (b.x0 == band.x0 && b.x1 == band.x1 && std::abs(b.y0 - band.y0) < 16 && std::abs(b.y1 - band.y1) < 16 && b.clear > best.clear) best = b;
    }
    return best;
}

// The width of a gap, only when the wearer asks for one: a dark tile or slat looks the same, and insulation can bulge
// out as far as the battens. What lies beside it gives the distance.
Measurement measureGap(const CameraView &left, const CameraView &right, const Pyramid &leftImage,
                       const Pyramid &rightImage, const Surface &surface, const Grid &grid, const Band &band,
                       float height, float thick) {
    Measurement result;
    result.gap = true;
    auto fail = [&](const char *why) {
        result.problem = why;
        return result;
    };
    Rect turn;
    turn.angle = band.angle;
    auto pixel = [&](float x, float y) { return project(left, grid.at(turn.toGrid({x, y}))); };
    const Vec2 middle = pixel((band.x0 + band.x1) / 2, (band.y0 + band.y1) / 2);
    const Vec2 turns[4] = {{band.x0, band.y0}, {band.x1, band.y0}, {band.x1, band.y1}, {band.x0, band.y1}};
    result.outlineCount = 4;
    for (int i = 0; i < 4; i++) result.outline[i] = grid.at(turn.toGrid(turns[i]));
    Line top, bottom;
    float rms;
    const float reach = std::clamp(4.0f * grid.cell / length(grid.origin - left.pose.position) * left.focal, 8.0f, 14.0f);
    if (!refineLine(leftImage, pixel(band.x0, band.y0), pixel(band.x1, band.y0), middle, 1, reach, top, rms) ||
        !refineLine(leftImage, pixel(band.x0, band.y1), pixel(band.x1, band.y1), middle, 1, reach, bottom, rms))
        return fail("The sides are not straight enough");

    // Of a batten that lies to one side of the viewer the side is seen too, lighter or darker than its front. The front
    // is what counts: it starts at the furthest line that can still be that side.
    float polarity[2] = {1, 1};
    bool hidden = false;
    const XrVector3f away3 = grid.origin - left.pose.position, up = unit(cross(grid.x, grid.y));
    const float below = std::abs(dot(away3, up));
    const Vec2 across = turn.toGrid({0, 1});
    const float foot = -dot(away3, grid.x * across.x + grid.y * across.y) / grid.cell; // straight below the viewer
    for (int side = 0; side < 2; side++) {
        const float way = side ? 1.0f : -1.0f, y = side ? band.y1 : band.y0;
        const int wide = side ? band.wide1 : band.wide0;
        const float seen = (y - foot) * way * grid.cell / below; // slope at which its inner side is seen
        if (seen <= 0.05f) continue;
        constexpr float kThickest = 0.055f;
        const float most = std::min(kThickest * seen / grid.cell + 3, wide ? wide - 5.0f : 14.0f);
        Line &line = side ? bottom : top;
        const Vec2 centre = pixel((band.x0 + band.x1) / 2, y), outward = pixel((band.x0 + band.x1) / 2, y + way * most);
        Vec2 normal{-line.direction.y, line.direction.x};
        if (dot(normal, outward - centre) < 0) normal = normal * -1.0f;
        const float reachOut = dot(outward - centre, normal), size = length(pixel(band.x1, y) - pixel(band.x0, y));
        const Vec2 start = line.point + line.direction * dot(centre - line.point, line.direction);
        auto edge = [&](float d) { // -1..1: how clearly it gets lighter outward at this distance
            float sum = 0;
            for (int i = 0; i < 80; i++) {
                const Vec2 p = start + line.direction * (((i + 0.5f) / 80 - 0.5f) * 0.9f * size) + normal * d;
                const float in = (leftImage.at(p - normal * 2, 0) + leftImage.at(p - normal * 3.5f, 0)) / 2,
                            beyond = (leftImage.at(p + normal * 2, 0) + leftImage.at(p + normal * 3.5f, 0)) / 2;
                if (in >= 0 && beyond >= 0) sum += std::clamp((beyond - in) / fullStep((in + beyond) / 2), -1.0f, 1.0f) / 80;
            }
            return sum;
        };
        // How thick the batten is when its front starts at this distance.
        auto thickness = [&](float d) { return d * most / reachOut * grid.cell / seen; };
        float last = 0, sign = 1, clearest = 0;
        for (float d = 5; d < reachOut; d += 0.5f) {
            const float e = edge(d), size2 = std::abs(e);
            if (size2 < std::abs(edge(d - 1)) || size2 <= std::abs(edge(d + 1))) continue;
            // Battens of one ceiling are as thick: with that known, a fainter line at the right place will do.
            if (thick != 0 ? size2 > 0.15f && size2 > clearest && std::abs(std::log(thickness(d) / thick)) < 0.35f : size2 > 0.5f)
                last = d, sign = e > 0 ? 1.0f : -1.0f, clearest = size2;
        }
        if (last == 0) {
            // Either the side is as dark as the gap and the front was found at once, or it looks like the front.
            if (thick != 0) hidden |= thick * seen > 0.006f;
            else result.unsure |= 0.02f * seen > 0.006f;
            continue;
        }
        if (clearest > 0.5f) result.thick = thickness(last);
        const Vec2 at = start + normal * last, along = line.direction * (0.45f * size);
        Line front;
        // A faint line shows only over its whole length: as straight as the one beside it, then.
        if (refineLine(leftImage, at - along, at + along, middle, sign, 6, front, rms)) line = front;
        else line.point = line.point + normal * last;
        polarity[side] = sign;
    }
    if (hidden) return fail("Stand right under this gap");
    auto onto = [](const Line &l, Vec2 p) { return l.point + l.direction * dot(p - l.point, l.direction); };
    const Vec2 corners[4] = {onto(top, pixel(band.x0, band.y0)), onto(bottom, pixel(band.x0, band.y1)),
                             onto(top, pixel(band.x1, band.y0)), onto(bottom, pixel(band.x1, band.y1))};

    Stereo beside(left, right, leftImage, rightImage);
    const float inner = band.y1 - band.y0;
    for (int i = 0; i < 90; i++) {
        const float t = (i + 0.5f) / 90;
        const Vec2 a = corners[0] + (corners[2] - corners[0]) * t, b = corners[1] + (corners[3] - corners[1]) * t;
        const Vec2 cell = (b - a) * (1 / inner); // one cell across
        for (float d = -1; d < 10; d++) {
            beside.points.push_back(a - cell * d);
            beside.points.push_back(b + cell * d);
        }
    }
    const XrVector3f ray = slope(left, middle);
    XrVector3f m{};
    Mat3 covariance{};
    const bool besideSeen = beside.placeFace(surface, middle, m, covariance, result.match);

    // The edges themselves are the most exact, unless they run along the line between the cameras.
    const XrVector3f normal = rotate(inverse(left.pose.orientation), surface.normal);
    const XrVector3f rough = normal * (1 / dot(normal, toLocal(left.pose, surface.point)));
    const bool level = std::abs(surface.normal.y) == 1;
    beside.tilt = level || surface.normal.y == 0 ? 0.006 : 0.035; // battens of one ceiling lie at one height
    bool exact = false;
    float most = 0.6f;
    XrVector3f best{};
    Mat3 bestCovariance{};
    for (int i = besideSeen ? -1 : 0; i < 8; i++) {
        XrVector3f start = rough * (i < 0 ? dot(m, ray) / dot(rough, ray) : 0.96f + 0.05f * i);
        Mat3 c{};
        if (!placeSides(beside, corners, polarity, false, start, c)) continue;
        // Each side by itself must give about the same distance, or one of them was mistaken for another edge.
        const Vec2 swapped[4] = {corners[1], corners[0], corners[3], corners[2]};
        const float turned[2] = {polarity[1], polarity[0]};
        XrVector3f one = start, other = start;
        Mat3 unused{};
        if (!placeSides(beside, corners, polarity, true, one, unused) ||
            !placeSides(beside, swapped, turned, true, other, unused) ||
            std::abs(dot(one, ray) / dot(other, ray) - 1) > 0.035f)
            continue;
        if (const float match = beside.match(start, 0); match > most)
            most = match, best = start, bestCovariance = c, exact = true;
        if (i < 0 && exact) break;
    }
    if (exact) {
        m = best, covariance = bestCovariance, result.match = most, result.how = "sides";
        if (level) result.height = transform(left.pose, ray * (1 / dot(m, ray))).y;
    }
    if (!exact || (level && height != 0 && std::abs(result.height - height) < 0.03f)) {
        // The depth map is too coarse to measure with, but tells whether this is still the same ceiling.
        if (!level || height == 0 || std::abs(height - surface.point.y) > 0.16f)
            return fail("A gap: tilt your head sideways once");
        m = normal * (1 / dot(normal, toLocal(left.pose, {surface.point.x, height, surface.point.z})));
        covariance = {};
        const double off = 0.004 / std::abs(height - left.pose.position.y); // it is known to about 4 mm
        const double v[3] = {m.x, m.y, m.z};
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) covariance[i][j] = off * off * v[i] * v[j];
        result.match = beside.match(m, 0), result.how = "height";
    }

    const float away = 1 / dot(m, ray);

    // Straight across, through the point the wearer chose: battens can be crooked, so it is not the same everywhere.
    auto onPlane = [&](XrVector3f plane, Vec2 p) {
        const XrVector3f s = slope(left, p);
        return s * (1 / dot(plane, s));
    };
    // One line on a batten's front and the other slanting over to its side is no gap.
    if (std::abs(dot(unit(onPlane(m, corners[2]) - onPlane(m, corners[0])),
                     unit(onPlane(m, corners[3]) - onPlane(m, corners[1])))) < 0.998f)
        return fail("The sides of the gap are not parallel");
    XrVector3f a, b;
    const Vec2 aim = project(left, grid.origin);
    auto acrossAt = [&](XrVector3f plane) {
        const XrVector3f p = onPlane(plane, corners[0]), q = onPlane(plane, corners[2]), r = onPlane(plane, corners[1]),
                         s = onPlane(plane, corners[3]);
        const XrVector3f along = unit(unit(q - p) + unit(s - r));
        const XrVector3f here = onPlane(plane, aim);
        a = p + (q - p) * (dot(here - p, along) / dot(q - p, along));
        b = r + (s - r) * (dot(here - r, along) / dot(s - r, along));
        return length(b - a);
    };
    double variance = 0;
    std::array<double, 3> g;
    const float size = acrossAt(m), tiny = 1e-3f;
    const XrVector3f axes[3] = {{tiny, 0, 0}, {0, tiny, 0}, {0, 0, tiny}};
    for (int i = 0; i < 3; i++) g[i] = (acrossAt(m + axes[i]) - size) / tiny;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) variance += g[i] * covariance[i][j] * g[j];
    result.metres = acrossAt(m);
    const float place = 0.3f * away / left.focal;
    result.sigma = static_cast<float>(std::sqrt(variance + 2 * place * place));
    if (!(result.metres > 0.01f && result.metres < 5)) return fail("No gap with two clear sides there");
    const XrVector3f along = unit(onPlane(m, corners[2]) - onPlane(m, corners[0]));
    result.alongA = result.alongB = rotate(left.pose.orientation, along);
    result.a = transform(left.pose, a);
    result.b = transform(left.pose, b);
    result.centre = (result.a + result.b) * 0.5f;
    return result;
}

} // namespace

Measurement measureObject(const CameraView &left, const CameraView &right, const Surface &surface,
                          const Choice &choice) {
    const Pyramid leftImage(left), rightImage(right);
    Grid grid;
    grid.origin = surface.point;
    grid.cell = kCellPerMetre * length(surface.point - left.pose.position);
    // Close by, a batten would be more cells wide than searchBand() looks.
    if (choice.gap) grid.cell = std::max(grid.cell, 0.0024f);
    const XrVector3f right3 = rotate(left.pose.orientation, {1, 0, 0});
    grid.x = unit(right3 - surface.normal * dot(right3, surface.normal));
    grid.y = cross(grid.x, surface.normal);

    const Field level = sampleGrid(left, leftImage, grid, 0);
    // Each direction on its own, spread over three threads: the search takes most of the time.
    Round round;
    std::vector<Rect> rects;
    Rect nearest;
    float sides = 0;
    std::vector<Band> bands;
    {
        const std::vector<float> angles = mainAngles(level);
        struct Found {
            std::vector<Rect> rects;
            Rect nearest;
            float sides = 0;
            std::vector<Band> bands;
        };
        std::vector<Found> found(angles.size());
        std::atomic<size_t> next{0};
        auto work = [&] {
            for (size_t i; (i = next++) <= angles.size();) {
                if (i == angles.size()) {
                    round = searchRound(level);
                    continue;
                }
                const float angle = angles[i] / 57.29578f;
                const Field f = sampleGrid(left, leftImage, grid, angle);
                searchAngle(f, angle, found[i].rects, found[i].nearest, found[i].sides);
                if (choice.gap)
                    searchBand(f, angle, choice.kind == Choice::Smallest ? 1 : 2, thinnest(grid), found[i].bands);
            }
        };
        std::thread second(work), third(work);
        work();
        second.join();
        third.join();
        for (const Found &f : found) {
            rects.insert(rects.end(), f.rects.begin(), f.rects.end());
            if (f.nearest.score > nearest.score) nearest = f.nearest;
            sides = std::max(sides, f.sides);
            bands.insert(bands.end(), f.bands.begin(), f.bands.end());
        }
    }

    const float baseline = length(right.pose.position - left.pose.position);
    const float fixed = 0.5f * length(surface.point - left.pose.position) / (left.focal * baseline);
    if (choice.gap) {
        auto size = [&](const Band &b) { return (b.y1 - b.y0) * grid.cell; };
        const bool again = choice.kind == Choice::Near;
        if (choice.kind == Choice::Larger)
            std::erase_if(bands, [&](const Band &b) { return size(b) < 1.12f * choice.length; });
        if (choice.kind == Choice::Smaller) {
            std::erase_if(bands, [&](const Band &b) { return size(b) > choice.length / 1.12f; });
        }
        if (again) std::erase_if(bands, [&](const Band &b) { return std::abs(std::log(size(b) / choice.length)) > 0.2f; });
        float clearest = 0;
        for (const Band &b : bands) clearest = std::max(clearest, b.clear);
        std::sort(bands.begin(), bands.end(), [&](const Band &a, const Band &b) {
            // The nearest of those that are about as clear as the clearest.
            const bool clearA = a.clear > 0.75f * clearest, clearB = b.clear > 0.75f * clearest;
            if (!again && clearA != clearB) return clearA;
            return again                             ? std::abs(size(a) - choice.length) < std::abs(size(b) - choice.length)
                   : choice.kind == Choice::Smaller ? size(a) > size(b)
                                                    : size(a) < size(b);
        });
        // The same gap is found from several stretches and directions: the clearest of those first.
        if (!bands.empty()) {
            const float first = size(bands[0]);
            const auto other = std::stable_partition(bands.begin(), bands.end(), [&](const Band &b) {
                return std::abs(size(b) / first - 1) < 0.12f && b.clear > 0.75f * clearest;
            });
            auto rank = [](const Band &b) { return b.clear * (1 - 0.0008f * std::abs(b.x0 + b.x1) / 2) * (b.x1 - b.x0 > 200 ? 1.0f : 0.92f); };
            std::sort(bands.begin(), other, [&](const Band &a, const Band &b) { return rank(a) > rank(b); });
        }
        Measurement gap;
        int tries = 0;
        for (const Band &found : bands) {
            if (++tries > 4) break;
            const Band b = straighten(left, leftImage, grid, found);
            Measurement m = measureGap(left, right, leftImage, rightImage, surface, grid, b, choice.height, choice.thick);
            m.roughLength = m.roughWidth = size(b);
            m.fixed = fixed;
            if (!m.problem || std::strncmp(m.problem, "A gap", 5) == 0 || std::strncmp(m.problem, "Stand", 5) == 0) return m;
            gap = m;
        }
        if (gap.problem) return gap;
        gap.problem = again                            ? "Lost it: look at both sides of the gap"
                      : choice.kind == Choice::Larger  ? "Nothing larger found"
                      : choice.kind == Choice::Smaller ? "Nothing smaller found"
                                                       : "No gap with two clear sides there";
        return gap;
    }

    // Everything there is to choose from, by size on the rough surface.
    struct Shape {
        float length, width, order;
        const Rect *rect; // null for the circle
    };
    std::vector<Shape> shapes;
    rects = distinct(std::move(rects), 40);
    for (const Rect &rect : rects)
        shapes.push_back({(rect.x1 - rect.x0) * grid.cell, (rect.y1 - rect.y0) * grid.cell, -rect.score, &rect});
    if (round.clear > 0.85f) {
        // Rectangles that cut through the circle are made of its own rim.
        std::erase_if(shapes, [&](const Shape &s) {
            float nearestCorner = 1e9f, furthest = 0;
            for (float x : {s.rect->x0, s.rect->x1})
                for (float y : {s.rect->y0, s.rect->y1}) {
                    const float away = length(s.rect->toGrid({x, y}) - round.centre);
                    nearestCorner = std::min(nearestCorner, away), furthest = std::max(furthest, away);
                }
            return furthest > 0.9f * round.radius && nearestCorner < 1.3f * round.radius;
        });
        const float size = 2 * round.radius * grid.cell;
        shapes.push_back({size, size, -1000, nullptr}); // nothing but a circle is that clear all round
    }
    if (choice.kind == Choice::Best) {
        // The clearest; close seconds only in case that one cannot be measured.
        float most = 0;
        for (const Shape &s : shapes)
            if (s.rect) most = std::max(most, s.rect->score);
        std::erase_if(shapes, [&](const Shape &s) { return s.rect && s.rect->score < 0.85f * most; });
    } else {
        const std::vector<Shape> all = shapes;
        const float area = choice.length * choice.width;
        // The current shape lies around the grid's centre. The next larger one has it inside, whichever way round.
        auto holds = [&](const Rect &q) {
            auto fits = [&](float along, float across) {
                const float a = 0.42f * along / grid.cell, b = 0.42f * across / grid.cell;
                return -q.x0 > a && q.x1 > a && -q.y0 > b && q.y1 > b;
            };
            return fits(choice.length, choice.width) || fits(choice.width, choice.length);
        };
        for (Shape &s : shapes) {
            const float size = s.length * s.width;
            s.order = -1;
            if (choice.kind == Choice::Near) {
                const float off = std::max(std::abs(std::log(s.length / choice.length)),
                                           std::abs(std::log(s.width / choice.width)));
                if (off < 0.2f && !s.rect == choice.round) s.order = off;
            } else if (s.width < std::max(0.02f, 12 * grid.cell)) {
                continue; // too small to have been meant
            } else if (s.rect && s.rect->clear < 0.65f) {
                continue; // too unsure to offer
            } else if (choice.kind == Choice::Smallest ||
                       (choice.kind == Choice::Larger && size > 1.2f * area && (!s.rect || holds(*s.rect)))) {
                s.order = size;
            } else if (choice.kind == Choice::Smaller && size < area / 1.2f) {
                s.order = 1 / size;
            }
        }
        // Faint stripes in a dark window are not what was clicked when a far clearer outline lies around them.
        if (choice.kind == Choice::Smallest)
            for (Shape &s : shapes)
                for (const Shape &q : all)
                    if (s.rect && q.rect && q.rect->clear > 0.65f && q.rect->contrast > 2.5f * s.rect->contrast &&
                        q.length * q.width > 1.2f * s.length * s.width && q.length * q.width < 12 * s.length * s.width &&
                        q.length > 0.9f * s.length && q.width > 0.9f * s.width)
                        s.order = -1;
        std::erase_if(shapes, [](const Shape &s) { return s.order < 0; });
        // Only unsure shapes around the click: then the clearest of them.
        if (choice.kind == Choice::Smallest && shapes.empty()) shapes = all;
    }
    std::sort(shapes.begin(), shapes.end(), [](const Shape &a, const Shape &b) { return a.order < b.order; });

    Measurement first;
    for (size_t i = 0; i < std::min<size_t>(shapes.size(), 5); i++) {
        const Shape &s = shapes[i];
        Measurement m;
        if (s.rect) {
            m = measureRect(left, right, leftImage, rightImage, surface, grid, *s.rect);
            m.outlineCount = 4;
            const Rect &q = *s.rect;
            const Vec2 turns[4] = {{q.x0, q.y0}, {q.x1, q.y0}, {q.x1, q.y1}, {q.x0, q.y1}};
            for (int k = 0; k < 4; k++) m.outline[k] = grid.at(q.toGrid(turns[k]));
        } else {
            m = measureRound(left, right, leftImage, rightImage, surface, grid, round);
        }
        m.roughLength = s.length, m.roughWidth = s.width;
        if (s.rect && s.rect->widthUnsure) m.width = 0;
        // What stays the same between images: the calibration, good to about half a pixel.
        m.fixed = fixed;
        if (!m.problem) return m;
        if (i == 0) first = m;
    }
    if (first.problem) return first;
    if (choice.kind == Choice::Larger) first.problem = "Nothing larger found";
    else if (choice.kind == Choice::Smaller) first.problem = "Nothing smaller found";
    else if (choice.kind == Choice::Near) first.problem = "Lost it: look at the whole object";
    else if (nearest.score > 0) {
        first.problem = "Edges not clear enough";
        first.outlineCount = 4;
        const Vec2 turns[4] = {{nearest.x0, nearest.y0}, {nearest.x1, nearest.y0}, {nearest.x1, nearest.y1},
                               {nearest.x0, nearest.y1}};
        for (int k = 0; k < 4; k++) first.outline[k] = grid.at(nearest.toGrid(turns[k]));
    } else {
        first.problem = sides > kClear ? "No clear ends: get both ends in view" : "Nothing with clear edges there";
    }
    return first;
}

void Track::add(const Measurement &m, double time, bool held) {
    const int patience = held ? 15 : 4;
    // Looking at something else starts over; a single odd measurement does not.
    if (samples_.size() >= 3 && (m.round != round_ || m.gap != gap_)) {
        if (++odd_ < patience) return;
        samples_.clear();
    }
    if (samples_.size() >= 3) {
        XrVector3f a = m.a, b = m.b;
        const float near = std::max(0.03f, 0.05f * metres_);
        if (length(a - a_) > length(b - a_)) std::swap(a, b);
        if (length(a - a_) > near || length(b - b_) > near) {
            if (++odd_ < patience) return;
            samples_.clear();
        }
    }
    odd_ = 0;
    Sample s{m.a, m.b, m.metres, m.width, time};
    alongA_ = m.alongA, alongB_ = m.alongB;
    if (!samples_.empty() && length(s.a - samples_[0].a) > length(s.b - samples_[0].a)) {
        std::swap(s.a, s.b);
        std::swap(alongA_, alongB_);
    }
    samples_.push_back(s);
    if (samples_.size() > 40) samples_.erase(samples_.begin());

    auto middle = [&](auto get) {
        std::vector<float> v;
        for (const Sample &x : samples_) v.push_back(get(x));
        return median(v);
    };
    metres_ = middle([](const Sample &x) { return x.metres; });
    width_ = middle([](const Sample &x) { return x.width; });
    round_ = m.round;
    gap_ = m.gap;
    a_ = {middle([](const Sample &x) { return x.a.x; }), middle([](const Sample &x) { return x.a.y; }),
          middle([](const Sample &x) { return x.a.z; })};
    b_ = {middle([](const Sample &x) { return x.b.x; }), middle([](const Sample &x) { return x.b.y; }),
          middle([](const Sample &x) { return x.b.z; })};

    const float spread = 1.48f * middle([&](const Sample &x) { return std::abs(x.metres - metres_); });
    // Averaging helps against noise, not against what stays the same between images: the calibration.
    const float noise = 2 * spread / std::sqrt(std::max(1.0f, samples_.size() / 4.0f)), fixed = std::hypot(0.007f, m.fixed) * metres_;
    uncertainty_ = std::sqrt(noise * noise + fixed * fixed + 0.001f * 0.001f);

    settled_ = false;
    if (samples_.size() >= 8) {
        std::vector<float> older, newer;
        for (size_t i = 0; i < samples_.size(); i++)
            (i < samples_.size() / 2 ? older : newer).push_back(samples_[i].metres);
        settled_ = std::abs(median(older) - median(newer)) < std::max(0.002f, 0.004f * metres_) &&
                   spread < std::max(0.004f, 0.01f * metres_);
    }
}

bool Track::hasValue(double time, bool held) const {
    return samples_.size() >= 4 && (held || time - samples_.back().time < 2.5);
}
bool Track::stable() const { return settled_; }
