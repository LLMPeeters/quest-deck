// Runs the measuring code on simulated scenes of known size: a box on a wooden table, seen by two cameras with
// the headset's own calibration, with a rough surface as wrong as the headset's depth map.
//   sh quest/test/run.sh [scene] [variant]   a variant moves the head a little and changes the image noise
#include "../src/calibrate.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <random>
#include <string>

namespace {

struct Scene {
    const char *name;
    float metres, width, height; // the box
    float turn;                  // degrees on the table
    float distance, tilt;        // from the eye to the box, and how far down it looks, degrees
    enum Look { Keyboard, Slat, PlainSlat, Nothing, Disc, Hatch, Window, Tiles, Gap } look;
    float offset = 0; // of the box along its length; large values push an end out of view
    float rough = 0;  // of the depth points, a part of the distance
    enum Around { Table, Board, Clutter } around = Table; // Board: a lighter board against one long side
    enum Expect { Value, NoValue, NotWrong } expect = Value; // NotWrong: no value is fine too
    float light = 1; // of the room
    float roll = 0;  // of the head, degrees; 90 turns the scene into something upright on a wall
    bool click = false; // picked by pointing
    bool known = false; // the height of the battens is known from before
};

float hash(int x, int y, int seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}
float noise(float x, float y, int seed) {
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    const float fx = x - ix, fy = y - iy;
    return (hash(ix, iy, seed) * (1 - fx) + hash(ix + 1, iy, seed) * fx) * (1 - fy) +
           (hash(ix, iy + 1, seed) * (1 - fx) + hash(ix + 1, iy + 1, seed) * fx) * fy;
}

float table(float x, float z) {
    const float plank = std::fmod(std::fabs(z + 10), 0.09f) < 0.001f ? -18.0f : 0.0f;
    return 118 + 14 * noise(x * 12, z * 250, 1) + 8 * noise(x * 60, z * 400, 2) + plank;
}
float boxTop(const Scene &s, float u, float v) {
    if (s.look == Scene::PlainSlat) return 168 + 3 * noise(u * 30, v * 200, 3);
    if (s.look == Scene::Slat) return 66 + 22 * noise(u * 14, v * 220, 3) + 8 * noise(u * 90, v * 500, 4);
    // Keys: dark caps with lighter legends, dark gaps, a plain rim.
    const float border = 0.008f, pitch = 0.019f;
    const float x = u + s.metres / 2 - border, y = v + s.width / 2 - border;
    if (x < 0 || y < 0 || x > s.metres - 2 * border || y > s.width - 2 * border) return 30;
    const float kx = std::fmod(x, pitch), ky = std::fmod(y, pitch);
    if (kx < 0.002f || ky < 0.002f) return 18;
    const int id = static_cast<int>(x / pitch) * 31 + static_cast<int>(y / pitch);
    if (kx > 0.006f && kx < 0.012f && ky > 0.006f && ky < 0.012f)
        return hash(static_cast<int>(kx * 1500), static_cast<int>(ky * 1500), id) > 0.5f ? 150 : 40;
    return 42;
}

XrQuaternionf turnAbout(XrVector3f axis, float degrees) {
    const float h = degrees / 57.29578f / 2, s = std::sin(h);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}

std::vector<uint8_t> render(const Scene &s, const CameraView &view, int seed) {
    std::vector<uint8_t> out(static_cast<size_t>(view.width) * view.height);
    std::minstd_rand random(seed);
    std::normal_distribution<float> grain(0, 2.0f);
    const float c = std::cos(s.turn / 57.29578f), sn = std::sin(s.turn / 57.29578f);
    const XrVector3f eye = view.pose.position;
    auto shade = [&](float px, float py) -> float {
        const XrVector3f d = rotate(view.pose.orientation,
                                    {(px - view.centerX) / view.focal, (py - view.centerY) / view.focal, 1});
        if (d.y > -0.02f) return 60;
        if (s.look == Scene::Gap) { // two battens, 45 mm wide, over dark insulation; `metres` between them
            const XrVector3f o{c * eye.x + sn * eye.z, eye.y, -sn * eye.x + c * eye.z}, r{c * d.x + sn * d.z, d.y, -sn * d.x + c * d.z};
            auto wood = [](float u, float v) { return 128 + 10 * noise(u * 9, v * 250, 3) + 7 * noise(u * 60, v * 500, 4); };
            const float t = (s.height - o.y) / r.y, u = o.x + r.x * t, v = o.z + r.z * t, half = s.metres / 2;
            if (std::fabs(v) > half && std::fabs(v) < half + 0.045f) return wood(u, v);
            for (float side : {-half, half, -half - 0.045f, half + 0.045f}) { // their sides
                const float w = (side - o.z) / r.z, y = o.y + r.y * w;
                const bool faces = std::fabs(side) > half + 0.01f ? side * r.z < 0 : side * r.z > 0;
                if (faces && w > 0 && y > 0 && y < s.height) return 0.6f * wood(o.x + r.x * w, y);
            }
            const float back = -o.y / r.y, x = o.x + r.x * back, z = o.z + r.z * back;
            return 34 + 50 * noise(x * 35, z * 35, 9) + 20 * noise(x * 150, z * 150, 10);
        }
        if (s.look != Scene::Nothing) {
            // Into the box's own axes: u along, v across; the top is at y = height.
            const XrVector3f o{c * eye.x + sn * eye.z - s.offset, eye.y, -sn * eye.x + c * eye.z},
                r{c * d.x + sn * d.z, d.y, -sn * d.x + c * d.z};
            const float t = (s.height - o.y) / r.y;
            const float u = o.x + r.x * t, v = o.z + r.z * t;
            if (s.look == Scene::Disc) {
                if (std::hypot(u, v) <= s.metres / 2) return 165 + 14 * noise(u * 14, v * 220, 3);
                const float floor = -eye.y / d.y;
                return table(eye.x + d.x * floor, eye.z + d.z * floor);
            }
            if (s.look == Scene::Window) { // dark striped glass in a light door
                if (std::fabs(u) > s.metres / 2 || std::fabs(v) > s.width / 2) return 150 + 5 * noise(u * 40, v * 40, 8);
                return std::fmod(v + 1, 0.016f) < 0.008f ? 24 : 38;
            }
            if (s.look == Scene::Tiles) { // 3 mm joints
                const float pitch = s.metres + 0.003f, x = std::fmod(u + pitch * 20.5f, pitch), y = std::fmod(v + pitch * 20.5f, pitch);
                return std::max(std::fabs(x - pitch / 2), std::fabs(y - pitch / 2)) > s.metres / 2 ? 112 : 150 + 5 * noise(u * 40, v * 40, 8);
            }
            if (s.look == Scene::Hatch) { // plain all over, with a 3 mm gap around it
                const float du = std::fabs(u) - s.metres / 2, dv = std::fabs(v) - s.width / 2, out = std::max(du, dv);
                return out > 0 && out < 0.003f ? 50 : 150 + 5 * noise(u * 40, v * 40, 8);
            }
            if (std::fabs(u) <= s.metres / 2 && std::fabs(v) <= s.width / 2) return boxTop(s, u, v);
            // The sides, seen where the ray enters the box below its top.
            const float t0 = std::max(std::min((-s.metres / 2 - o.x) / r.x, (s.metres / 2 - o.x) / r.x),
                                      std::min((-s.width / 2 - o.z) / r.z, (s.width / 2 - o.z) / r.z)),
                        t1 = std::min(std::max((-s.metres / 2 - o.x) / r.x, (s.metres / 2 - o.x) / r.x),
                                      std::max((-s.width / 2 - o.z) / r.z, (s.width / 2 - o.z) / r.z));
            const float y = o.y + r.y * t0;
            if (t0 < t1 && y > 0 && y < s.height) return boxTop(s, 0, 0) * 0.7f;
        }
        const float t = -eye.y / d.y;
        const float gx = eye.x + d.x * t, gz = eye.z + d.z * t, u = c * gx + sn * gz, v = -sn * gx + c * gz;
        if (s.around == Scene::Board && v < -s.width / 2 && v > -s.width / 2 - 0.2f)
            return 225 + 8 * noise(u * 20, v * 200, 5);
        // Pale scraps lying over the table and up to the object, a few of them along each side.
        if (s.around == Scene::Clutter && std::fabs(v) < s.width / 2 + 0.05f && noise(u * 14, v * 14, 6) > 0.72f)
            return 60 + 150 * hash(static_cast<int>(u * 40 + 99), static_cast<int>(v * 40 + 99), 7);
        return table(eye.x + d.x * t, eye.z + d.z * t);
    };
    for (int y = 0; y < view.height; y++)
        for (int x = 0; x < view.width; x++) {
            float sum = 0;
            for (float dy : {-0.25f, 0.25f})
                for (float dx : {-0.25f, 0.25f}) sum += shade(x + dx, y + dy);
            out[static_cast<size_t>(y) * view.width + x] =
                static_cast<uint8_t>(std::clamp(sum / 4 * s.light + grain(random), 0.0f, 255.0f));
        }
    return out;
}

} // namespace

// The right camera reported a few pixels off: moving the head must bring that out.
bool testCalibration(const Scene &s, Shift wrong) {
    Calibration calibration;
    for (int i = 0; i < 14; i++) {
        XrPosef head;
        const float round = i * 0.9f, down = 60 / 57.29578f;
        head.orientation = turnAbout({0, 1, 0}, 6 * std::sin(round)) * turnAbout({1, 0, 0}, -60 + 4 * std::cos(round)) *
                           turnAbout({0, 0, 1}, 12 * std::sin(round * 0.6f));
        head.position = {0.14f * std::sin(round), 1.2f * std::sin(down) + 0.05f * std::cos(round),
                         1.2f * std::cos(down) + 0.12f * std::cos(round * 1.3f)};
        auto camera = [&](XrVector3f at) {
            CameraView v;
            v.width = v.height = 1728;
            v.focal = 1172, v.centerX = 862, v.centerY = 862;
            v.pose = {head.orientation * inverse({-0.9953f, -0.0040f, 0.0004f, 0.0971f}), transform(head, at)};
            return v;
        };
        CameraView left = camera({-0.032f, -0.0172f, -0.063f}), right = camera({0.0315f, -0.0174f, -0.063f});
        const std::vector<uint8_t> l = render(s, left, 2 * i + 1), r = render(s, right, 2 * i + 2);
        left.pixels = l.data(), right.pixels = r.data();
        right.centerX -= wrong.x, right.centerY -= wrong.y;
        const XrVector3f look = rotate(head.orientation, {0, 0, -1});
        Surface surface;
        surface.point = head.position + look * (-head.position.y / look.y * 1.05f);
        surface.normal = {0, 1, 0};
        surface.near = surface.flat = 500;
        calibration.update(left, right, surface, i * 2.0);
    }
    const Shift found = calibration.value();
    const bool good = calibration.known() && std::hypot(found.x - wrong.x, found.y - wrong.y) < 0.4f;
    printf("%s  right camera off by %.1f %.1f: found %.2f %.2f +- %.2f from %zu\n", good ? "ok  " : "FAIL", wrong.x, wrong.y,
           found.x, found.y, calibration.error(), calibration.count());
    return good;
}

int main(int argc, char **argv) {
    const std::vector<Scene> scenes = {
        {"keyboard 44.6 cm, 0.55 m", 0.446f, 0.14f, 0.03f, 4, 0.55f, 40, Scene::Keyboard},
        {"keyboard 44.6 cm, turned", 0.446f, 0.14f, 0.03f, -28, 0.7f, 50, Scene::Keyboard},
        {"slat 30 cm, 0.5 m", 0.30f, 0.027f, 0.011f, 10, 0.5f, 55, Scene::Slat},
        {"slat 80 cm, 0.9 m", 0.80f, 0.04f, 0.02f, -7, 0.9f, 50, Scene::Slat},
        {"slat 120 cm, 1.2 m", 1.20f, 0.06f, 0.02f, 5, 1.2f, 50, Scene::Slat},
        {"slat 60 cm, slanting away", 0.60f, 0.04f, 0.02f, 35, 0.8f, 55, Scene::Slat},
        // The end that faces the viewer hides where the top face stops.
        {"slat 60 cm, pointing away", 0.60f, 0.04f, 0.02f, 75, 0.8f, 55, Scene::Slat, 0, 0, Scene::Table, Scene::NotWrong},
        {"panel 120 cm, 1.3 m", 1.20f, 0.30f, 0.021f, -4, 1.3f, 55, Scene::Slat},
        {"plain light slat 70 cm", 0.70f, 0.05f, 0.02f, 12, 0.8f, 50, Scene::PlainSlat},
        {"empty table", 0.5f, 0.1f, 0.02f, 0, 0.6f, 50, Scene::Nothing, 0, 0, Scene::Table, Scene::NoValue},
        {"slat with an end out of view", 0.90f, 0.04f, 0.02f, 0, 0.5f, 50, Scene::Slat, 0.25f, 0, Scene::Table, Scene::NoValue},
    };
    // Harder ones, a value is not always possible but must be right.
    auto hard = std::vector<Scene>{
        {"slat 120 cm at 1.8 m, rough depth", 1.20f, 0.09f, 0.02f, 8, 1.8f, 50, Scene::Slat, 0, 0.012f},
        {"slat 80 cm against a board", 0.80f, 0.05f, 0.02f, 6, 0.9f, 55, Scene::PlainSlat, 0, 0.005f, Scene::Board, Scene::NotWrong},
        {"slat 80 cm, things on its edge", 0.80f, 0.06f, 0.02f, -9, 0.9f, 55, Scene::Slat, 0, 0.005f, Scene::Clutter},
        {"empty table, rough depth", 0.5f, 0.1f, 0.02f, 0, 1.5f, 50, Scene::Nothing, 0, 0.012f, Scene::Table, Scene::NoValue},
        {"board edge, no object", 0.8f, 0.05f, 0.0f, 6, 0.9f, 55, Scene::Nothing, 0, 0, Scene::Board, Scene::NoValue},
    };
    hard.push_back({"round stool 32 cm", 0.32f, 0.32f, 0.45f, 0, 0.8f, 60, Scene::Disc});
    hard.push_back({"round stool 32 cm, slanted, dim", 0.32f, 0.32f, 0.45f, 0, 1.1f, 40, Scene::Disc, 0, 0.005f,
                    Scene::Table, Scene::Value, 0.4f});
    hard.push_back({"slat 80 cm, dim room", 0.80f, 0.06f, 0.02f, 6, 0.9f, 55, Scene::Slat, 0, 0.005f, Scene::Table,
                    Scene::Value, 0.4f});
    hard.push_back({"hatch with a thin gap, dim", 0.44f, 0.25f, 0.0f, 5, 0.7f, 60, Scene::Hatch, 0, 0, Scene::Table,
                    Scene::Value, 0.5f});
    // Upright, plain and seen from aside, as a door that stands open.
    hard.push_back({"door 210 cm, 2.4 m", 2.10f, 0.83f, 0.04f, 0, 2.4f, 62, Scene::PlainSlat, 0, 0.01f, Scene::Table,
                    Scene::Value, 0.7f, 90});
    hard.push_back({"dark window 28 cm, clicked", 0.28f, 0.11f, 0.0f, 0, 0.9f, 65, Scene::Window, 0, 0.005f, Scene::Table,
                    Scene::Value, 0.7f, 90, true});
    hard.push_back({"tile 15 cm, clicked at its edge", 0.15f, 0.15f, 0.0f, 0, 1.0f, 60, Scene::Tiles, 0.055f, 0.005f,
                    Scene::Table, Scene::Value, 0.6f, 0, true});
    // Between battens. Along the line between the cameras their edges do not tell the distance.
    hard.push_back({"gap 30 cm, head tilted", 0.30f, 0, 0.05f, 0, 1.1f, 62, Scene::Gap, 0, 0.005f, Scene::Table,
                    Scene::Value, 0.8f, 40, true});
    hard.push_back({"gap 45 cm, upright", 0.45f, 0, 0.04f, 0, 1.3f, 70, Scene::Gap, 0, 0.005f, Scene::Table,
                    Scene::Value, 0.7f, 90, true});
    hard.push_back({"gap 30 cm, along the cameras", 0.30f, 0, 0.05f, 0, 1.1f, 62, Scene::Gap, 0, 0.005f, Scene::Table,
                    Scene::NoValue, 0.8f, 0, true});
    // The insulation bulges out almost to the front of the battens.
    hard.push_back({"gap 25 cm, bulging insulation", 0.25f, 0, 0.004f, 0, 1.2f, 65, Scene::Gap, 0, 0.005f, Scene::Table,
                    Scene::Value, 0.7f, 40, true});
    hard.push_back({"gap 25 cm, bulging, along cameras", 0.25f, 0, 0.004f, 0, 1.2f, 65, Scene::Gap, 0, 0.005f,
                    Scene::Table, Scene::NoValue, 0.7f, 0, true});
    hard.push_back({"gap 30 cm, along, height known", 0.30f, 0, 0.05f, 0, 1.1f, 62, Scene::Gap, 0, 0.005f, Scene::Table,
                    Scene::Value, 0.8f, 0, true, true});
    std::vector<Scene> all = scenes;
    all.insert(all.end(), hard.begin(), hard.end());
    const std::string only = argc > 1 ? argv[1] : "";
    const int variant = argc > 2 ? std::atoi(argv[2]) : 0;
    int bad = 0, index = 0;
    if (only == "calibrate") {
        const Scene &floor = hard[hard.size() - 3]; // battens over bulging insulation
        auto run = [&](Shift wrong) { return std::async(std::launch::async, [&floor, wrong] { return testCalibration(floor, wrong); }); };
        auto one = run({2, -1.5f}), two = run({-1.2f, 1}), three = run({0, 0});
        const bool good[] = {one.get(), two.get(), three.get()};
        return good[0] && good[1] && good[2] ? 0 : 1;
    }
    for (Scene s : all) {
        index++;
        if (!only.empty() && only != std::to_string(index)) continue;
        s.turn += 3 * std::sin(variant * 2.1f);
        s.distance *= 1 + 0.08f * std::sin(variant * 1.3f);
        s.tilt += 5 * std::sin(variant * 0.7f);
        // The head looks at the box; both cameras sit in it as the headset reports them.
        const float down = s.tilt / 57.29578f;
        XrPosef head;
        head.orientation = turnAbout({0, 1, 0}, 3) * turnAbout({1, 0, 0}, -s.tilt) * turnAbout({0, 0, 1}, s.roll);
        head.position = {0.0f, s.height + s.distance * std::sin(down), s.distance * std::cos(down)};
        auto camera = [&](XrQuaternionf toCamera, XrVector3f at, float focal, float cx, float cy) {
            CameraView v;
            v.width = v.height = 1728;
            v.focal = focal, v.centerX = cx, v.centerY = cy;
            v.pose = {head.orientation * inverse(toCamera), transform(head, at)};
            return v;
        };
        CameraView left = camera({-0.99531370f, -0.00562183f, -0.00354347f, 0.09647018f},
                                 {-0.03237997f, -0.01719099f, -0.06304102f}, 1173.73706f, 864.12830f, 863.42932f);
        CameraView right = camera({-0.99519819f, -0.00215905f, 0.00437499f, 0.09775876f},
                                  {0.03144859f, -0.01744777f, -0.06304462f}, 1170.82556f, 858.77533f, 860.77893f);
        const std::vector<uint8_t> l = render(s, left, 2 * variant + 1), r = render(s, right, 2 * variant + 2);
        left.pixels = l.data();
        right.pixels = r.data();

        // The rough surface: 8 % too far and tilted, with the level surface found through fitSurface.
        const XrVector3f eye = head.position, look = rotate(head.orientation, {0, 0, -1});
        const float level = s.look == Scene::Disc ? eye.y - s.height : eye.y; // down to what it looks at
        std::vector<XrVector3f> points;
        std::minstd_rand random(variant + 1);
        std::normal_distribution<float> spread(0, 1);
        for (int i = -40; i <= 40; i++)
            for (int j = -40; j <= 40; j++) {
                const XrVector3f d = unit(rotate(head.orientation, {i * 0.01f, j * 0.01f, -1}));
                if (d.y > -0.05f) continue;
                points.push_back(eye + d * (-level / d.y * (1.08f + 0.05f * i * 0.01f + s.rough * spread(random))));
            }
        const XrVector3f at = eye + look * (-level / look.y * 1.08f);
        Surface surface;
        const char *problem = fitSurface(points, at, eye, surface);
        const auto begin = std::chrono::steady_clock::now();
        const Measurement m = problem ? Measurement{problem} : measureObject(left, right, surface,
                                                              {s.click ? Choice::Smallest : Choice::Best, 0, 0, false,
                                                               s.click && s.look == Scene::Gap,
                                                               s.known ? s.height : 0.0f});
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        const float error = (m.metres - s.metres) * 1000;
        // It leaves the width out when the front face may be part of it.
        const bool goodWidth = m.width == 0 || s.look == Scene::Gap || std::fabs(m.width - s.width) * 1000 < 4 + 10 * s.width;
        // A third of the 1.5 cm of slack the owner has, less for short pieces.
        const bool good = m.problem ? s.expect != Scene::Value
                                    : s.expect != Scene::NoValue && std::fabs(error) < 2 + 2.5f * s.metres && goodWidth &&
                                          m.gap == (s.look == Scene::Gap);
        bad += !good;
        if (m.problem) printf("%s  %-34s no value: %s  (%.0f ms)\n", good ? "ok  " : "FAIL", s.name, m.problem, ms);
        else
            printf("%s  %-34s %.2f x %.2f cm, off by %+.1f mm, expected error %.1f mm, match %.2f  (%.0f ms)\n",
                   good ? "ok  " : "FAIL", s.name, m.metres * 100, m.width * 100, error, m.sigma * 1000, m.match, ms);
        fflush(stdout);
    }
    return bad ? 1 : 0;
}
