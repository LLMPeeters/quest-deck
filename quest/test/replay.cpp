// Replays a recording from the headset (`--ez record true`): measures every recorded image pair again.
//   replay <file> [first] [last]
// Each line: time, choice, what the headset said, what this code says now.
#include "../src/measurer.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv) {
    std::FILE *file = argc > 1 ? std::fopen(argv[1], "rb") : nullptr;
    if (!file) return puts("replay <file> [first] [last]"), 1;
    const int first = argc > 2 ? std::atoi(argv[2]) : 0, last = argc > 3 ? std::atoi(argv[3]) : 1 << 30;
    RecordHead head;
    double start = 0;
    for (int n = 0; n <= last && std::fread(&head, sizeof head, 1, file) == 1; n++) {
        if (head.magic != RecordHead{}.magic) return puts("not a recording"), 1;
        if (n == 0) start = head.time;
        std::vector<XrVector3f> points(head.points);
        std::vector<uint8_t> pixels[2];
        CameraView views[2];
        bool whole = std::fread(points.data(), sizeof(XrVector3f), points.size(), file) == points.size();
        for (int i = 0; i < 2; i++) {
            const auto &v = head.views[i];
            pixels[i].resize(static_cast<size_t>(v.width) * v.height);
            whole &= std::fread(pixels[i].data(), 1, pixels[i].size(), file) == pixels[i].size();
            views[i] = {pixels[i].data(), v.width, v.height, v.focal, v.centerX, v.centerY, v.pose};
        }
        if (!whole) return puts("the recording ends halfway"), 0;
        if (n < first) continue;
        views[1].centerX += head.shift.x, views[1].centerY += head.shift.y;
        Choice choice;
        choice.kind = static_cast<Choice::Kind>(head.kind);
        choice.length = head.length, choice.width = head.width, choice.height = head.height;
        choice.round = head.round, choice.gap = head.gap;
        Surface surface;
        Measurement m;
        m.problem = fitSurface(points, head.at, head.eye, surface);
        if (!m.problem) m = measureObject(views[0], views[1], surface, choice);
        printf("%3d %5.1fs pick %d kind %d%s h %.3f shift %+.1f %+.1f%s | then %.2f %s | now %.2f %s\n", n, head.time - start,
               head.pick, head.kind, head.gap ? " gap" : "", head.height, head.shift.x, head.shift.y,
               head.calibrated ? "" : "?", head.metres * 100, head.problem, m.metres * 100, m.problem ? m.problem : m.how);
        fflush(stdout);
    }
    return 0;
}
