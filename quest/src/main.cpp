// Quest Deck headset app. Milestone 0c: measures the object at the centre of view and draws its length over it.
#include "camera.h"
#include "depth.h"
#include "depth_probe.h"
#include "hands.h"
#include "measurer.h"
#include "pointer.h"
#include "panel.h"
#include "permissions.h"
#include "text.h"
#include "xr.h"

#include <algorithm>
#include <android_native_app_glue.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace {

constexpr const char *kCameraPermission = "horizonos.permission.HEADSET_CAMERA";
constexpr const char *kDepthPermission = "com.oculus.permission.USE_SCENE";
constexpr const char *kHandPermission = "com.oculus.permission.HAND_TRACKING";
constexpr int64_t kSecond = 1'000'000'000;

int64_t now(clockid_t clock = CLOCK_MONOTONIC) {
    timespec t{};
    clock_gettime(clock, &t);
    return t.tv_sec * kSecond + t.tv_nsec;
}

struct App {
    android_app *android = nullptr;
    JNIEnv *env = nullptr;

    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace head = XR_NULL_HANDLE;
    XrSpace floor = XR_NULL_HANDLE; // y = 0 is the floor the headset knows
    XrPassthroughFB passthrough = XR_NULL_HANDLE;
    XrPassthroughLayerFB passthroughLayer = XR_NULL_HANDLE;
    bool running = false;
    bool focused = false;
    bool quit = false;

    bool depthSupported = false;
    bool askedPermissions = false;
    bool cameraAllowed = false, depthAllowed = false;
    int64_t nextCheck = 0;

    Camera cameras[2]; // left, right
    CameraFrame frames[2];
    XrPosef headAtFrame[2] = {}; // where the head was when each picture was taken
    bool frameReady[2] = {};
    PFN_xrConvertTimespecTimeToTimeKHR toXrTime = nullptr;
    Depth depth;
    DepthProbe probe;
    int framesSeen[2] = {}, depthsSeen = 0; // since the last health line in the log
    XrSpaceLocationFlags headFlags = 0;
    int64_t nextHealth = 0;
    int64_t lastPair = 0, lastDepth = 0; // when both cameras, and the depth map, last delivered

    Measurer measurer;
    MeasureJob job;
    Track track;
    const char *problem = nullptr; // why the last pair gave no measurement
    XrVector3f outline[Measurement::kOutline]{}; // what it is looking at, shown while there is no value
    int outlineCount = 0;
    int64_t outlineAt = 0;

    Panel textPanel, dotPanel, guidePanel;
    Panel linePanels[2]; // still changing, stable
    std::string shownText;
    int64_t nextText = 0;
    // The point straight ahead of the left eye, where the depth map is seen from.
    bool hasPoint = false;
    XrVector3f point{}, roomPoint{}; // in head space and in the room
    float distance = 0;              // from the left eye
    XrPosef headInRoom{};

    // Pointing with a finger or a controller picks the object instead; then `point` and `roomPoint` are there.
    Hands hands;
    Controllers controllers;
    bool handsAllowed = false;
    bool isPointing = false;
    Ray ray; // in the room
    // The last depth map read back, to find where the ray lands.
    std::vector<float> map;
    int mapWidth = 0, mapHeight = 0;
    XrFovf mapFov{};
    XrPosef mapPose{}; // in the room

    // An object picked with a controller stays the one that is measured, wherever the wearer looks.
    bool picked = false;
    Choice choice;
    int pick = 0;                       // counts the choices made
    std::vector<Measurement> votes;     // since the pick, until enough of them agree
    XrVector3f clicked{}, anchor{};     // where the ray landed; the middle of the object once measured
    Shift shift;                        // of the right camera, that the measurements were made with
    bool calibrated = false;
    bool thickKnown = false;            // of the battens
    bool heightKnown = false;           // of the ceiling: a gap in it can be measured from anywhere

    // Photo test, only when started with `--ez photo true`: a pinch saves one pair of camera images with the
    // depth map in the app's private folder. A normal start never saves an image.
    bool photoMode = false;
    // Recording, only when started with `--ez record true`: from the first press of the trigger or grip, every image pair
    // that is measured goes to one file in the app's private folder, until it is full. Never in a normal start.
    bool recordMode = false;
    int photos = 0;
    int64_t photoAt = 0;
};

bool createInstance(App &app) {
    PFN_xrInitializeLoaderKHR initLoader = nullptr;
    if (!load(app.instance, "xrInitializeLoaderKHR", initLoader)) return false;
    XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loaderInfo.applicationVM = app.android->activity->vm;
    loaderInfo.applicationContext = app.android->activity->clazz;
    if (!check(app.instance, initLoader(reinterpret_cast<XrLoaderInitInfoBaseHeaderKHR *>(&loaderInfo)),
               "xrInitializeLoaderKHR"))
        return false;

    const char *extensions[] = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
        XR_FB_PASSTHROUGH_EXTENSION_NAME,
        XR_META_ENVIRONMENT_DEPTH_EXTENSION_NAME,
        XR_EXT_HAND_TRACKING_EXTENSION_NAME,
        XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME,
    };
    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = app.android->activity->vm;
    androidInfo.applicationActivity = app.android->activity->clazz;
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO, &androidInfo};
    info.enabledExtensionCount = std::size(extensions);
    info.enabledExtensionNames = extensions;
    strcpy(info.applicationInfo.applicationName, "Quest Deck");
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    if (!check(app.instance, xrCreateInstance(&info, &app.instance), "xrCreateInstance")) return false;

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!check(app.instance, xrGetSystem(app.instance, &systemInfo, &app.system), "xrGetSystem")) return false;

    XrSystemEnvironmentDepthPropertiesMETA depth{XR_TYPE_SYSTEM_ENVIRONMENT_DEPTH_PROPERTIES_META};
    XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES, &depth};
    if (!check(app.instance, xrGetSystemProperties(app.instance, app.system, &properties), "system properties"))
        return false;
    app.depthSupported = depth.supportsEnvironmentDepth;
    return true;
}

bool createGraphics(App &app) {
    app.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(app.display, nullptr, nullptr)) {
        LOGE("eglInitialize failed: 0x%x", eglGetError());
        return false;
    }
    const EGLint configAttribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                    EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(app.display, configAttribs, &app.config, 1, &count) || count == 0) {
        LOGE("eglChooseConfig failed: 0x%x", eglGetError());
        return false;
    }
    const EGLint contextAttribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
    app.context = eglCreateContext(app.display, app.config, EGL_NO_CONTEXT, contextAttribs);
    // OpenXR owns the real images; the context only needs some surface to be current.
    const EGLint surfaceAttribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    app.surface = eglCreatePbufferSurface(app.display, app.config, surfaceAttribs);
    if (!eglMakeCurrent(app.display, app.surface, app.surface, app.context)) {
        LOGE("eglMakeCurrent failed: 0x%x", eglGetError());
        return false;
    }
    return true;
}

bool createSession(App &app) {
    // The runtime refuses to create a session before the requirements were asked for.
    PFN_xrGetOpenGLESGraphicsRequirementsKHR getRequirements = nullptr;
    if (!load(app.instance, "xrGetOpenGLESGraphicsRequirementsKHR", getRequirements)) return false;
    XrGraphicsRequirementsOpenGLESKHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (!check(app.instance, getRequirements(app.instance, app.system, &requirements), "graphics requirements"))
        return false;

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = app.display;
    binding.config = app.config;
    binding.context = app.context;
    XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO, &binding};
    info.systemId = app.system;
    if (!check(app.instance, xrCreateSession(app.instance, &info, &app.session), "xrCreateSession")) return false;

    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    if (!check(app.instance, xrCreateReferenceSpace(app.session, &spaceInfo, &app.head), "head space")) return false;
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    return check(app.instance, xrCreateReferenceSpace(app.session, &spaceInfo, &app.floor), "floor space");
}

bool createPassthrough(App &app) {
    PFN_xrCreatePassthroughFB create = nullptr;
    PFN_xrCreatePassthroughLayerFB createLayer = nullptr;
    if (!load(app.instance, "xrCreatePassthroughFB", create) || !load(app.instance, "xrCreatePassthroughLayerFB", createLayer))
        return false;

    XrPassthroughCreateInfoFB info{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
    info.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
    if (!check(app.instance, create(app.session, &info, &app.passthrough), "xrCreatePassthroughFB")) return false;

    XrPassthroughLayerCreateInfoFB layerInfo{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
    layerInfo.passthrough = app.passthrough;
    layerInfo.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
    layerInfo.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
    return check(app.instance, createLayer(app.session, &layerInfo, &app.passthroughLayer), "xrCreatePassthroughLayerFB");
}

// A dot in a dark ring, so it shows on light and dark surfaces.
std::vector<uint8_t> dotPixels(int size, XrColor4f color) {
    std::vector<uint8_t> out(static_cast<size_t>(size) * size * 4);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float r = std::hypot(x + 0.5f - size / 2.0f, y + 0.5f - size / 2.0f) / (size / 2.0f);
            uint8_t *p = &out[(static_cast<size_t>(y) * size + x) * 4];
            if (r < 0.55f) {
                p[0] = static_cast<uint8_t>(color.r * 255);
                p[1] = static_cast<uint8_t>(color.g * 255);
                p[2] = static_cast<uint8_t>(color.b * 255);
            }
            p[3] = r < 0.85f ? 255 : 0;
        }
    return out;
}

// One colour across, dark rims along the long sides.
std::vector<uint8_t> linePixels(int size, XrColor4f color) {
    std::vector<uint8_t> out = dotPixels(size, color);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            uint8_t *p = &out[(static_cast<size_t>(y) * size + x) * 4];
            const bool rim = y < size / 5 || y >= size - size / 5;
            p[0] = rim ? 0 : static_cast<uint8_t>(color.r * 255);
            p[1] = rim ? 0 : static_cast<uint8_t>(color.g * 255);
            p[2] = rim ? 0 : static_cast<uint8_t>(color.b * 255);
            p[3] = 255;
        }
    return out;
}

bool createPanels(App &app) {
    auto make = [&](Panel &panel, const std::vector<uint8_t> &pixels) {
        return panel.create(app.instance, app.session, 32, 32) && panel.upload(pixels);
    };
    const XrColor4f orange{1, 0.55f, 0.05f, 1}, green{0.2f, 0.95f, 0.35f, 1};
    return app.textPanel.create(app.instance, app.session, 1280, 128) &&
           make(app.dotPanel, dotPixels(32, {1, 1, 1, 1})) && make(app.guidePanel, linePixels(32, {1, 1, 1, 1})) && make(app.linePanels[0], linePixels(32, orange)) &&
           make(app.linePanels[1], linePixels(32, green)) && app.probe.create() &&
           app.controllers.create(app.instance, app.session) &&
           load(app.instance, "xrConvertTimespecTimeToTimeKHR", app.toXrTime);
}

// Asks once per start, then follows what the owner allows, also when that changes later in Settings.
void updatePermissions(App &app) {
    if (now() < app.nextCheck) return;
    app.nextCheck = now() + kSecond / 2;
    jobject activity = app.android->activity->clazz;
    app.cameraAllowed = app.cameraAllowed || hasPermission(app.env, activity, kCameraPermission);
    app.depthAllowed = app.depthAllowed || hasPermission(app.env, activity, kDepthPermission);
    app.handsAllowed = app.handsAllowed || hasPermission(app.env, activity, kHandPermission);
    if (app.focused && !app.askedPermissions && !(app.cameraAllowed && app.depthAllowed && app.handsAllowed)) {
        app.askedPermissions = true;
        requestPermissions(app.env, activity, {kCameraPermission, kDepthPermission, kHandPermission});
    }

    // Both only run while the app is on screen. A failed start is tried again at the next check.
    for (Side side : {Side::Left, Side::Right}) {
        Camera &camera = app.cameras[static_cast<int>(side)];
        if (camera.lost()) camera.close();
        if (app.cameraAllowed && !camera.isOpen()) camera.open(side);
    }
    if (app.depthAllowed && app.depthSupported && !app.depth.isRunning()) app.depth.start(app.instance, app.session);
    app.measurer.start();
    if (app.handsAllowed && !app.hands.isRunning()) app.hands.start(app.instance, app.session);
}

void stopSensors(App &app) {
    app.measurer.stop();
    for (Camera &camera : app.cameras) camera.close();
    app.depth.stop();
    app.hands.stop();
    app.track.clear();
    app.map.clear();
    app.picked = false;
    app.choice = {};
    app.frameReady[0] = app.frameReady[1] = app.hasPoint = false;
    app.outlineAt = 0;
    app.lastPair = app.lastDepth = 0;
    app.nextCheck = 0;
}

std::string statusLine(const App &app) {
    if (!app.cameraAllowed && !app.depthAllowed) return "Allow camera and spatial data (pop-up or Settings)";
    if (!app.cameraAllowed) return "Allow the headset camera (pop-up or Settings)";
    if (!app.depthAllowed) return "Allow spatial data (pop-up or Settings)";
    if (app.photoMode && !app.handsAllowed) return "Allow hand tracking (pop-up or Settings)";
    if (!app.depthSupported) return "This headset has no live depth";
    const bool camera = now() - app.lastPair < kSecond, depth = now() - app.lastDepth < kSecond;
    char line[96], width[24] = "";
    if (app.track.width() > 0) snprintf(width, sizeof width, " \u00d7 %.1f", app.track.width() * 100);
    if (!camera || !depth)
        snprintf(line, sizeof line, "Waiting for %s", camera ? "depth" : depth ? "cameras" : "cameras and depth");
    else if (app.photoAt)
        snprintf(line, sizeof line, "Hold still, photo coming...");
    else if (app.photoMode)
        snprintf(line, sizeof line, "PHOTO TEST   press the trigger   (%d saved)", app.photos);
    else if (app.track.hasValue(now() * 1e-9, app.picked))
        snprintf(line, sizeof line, "%s%.1f%s cm  \u00b1 %.1f%s", app.track.round() ? "\u00d8 " : app.track.gap() ? "Gap " : "",
                 app.track.metres() * 100, width, app.track.uncertainty() * 100,
                 !app.calibrated ? "   move your head a little" : app.track.stable() ? "" : "   measuring...");
    else if (app.picked && app.choice.gap && app.problem && std::strncmp(app.problem, "A gap", 5) == 0)
        snprintf(line, sizeof line, "Found a gap. Lean forward and back a little");
    else
        snprintf(line, sizeof line, "%s", app.problem ? app.problem : "Looking...");
    if (!app.recordMode) return line;
    const int done = app.measurer.recorded();
    char rec[40];
    if (done >= Measurer::kMostRecorded) snprintf(rec, sizeof rec, "REC DONE   ");
    else if (done) snprintf(rec, sizeof rec, "REC %d%%   ", done * 100 / Measurer::kMostRecorded);
    else snprintf(rec, sizeof rec, "REC READY   ");
    return std::string(rec) + line;
}

// Every five seconds: what the sensors deliver, to tell a lost sensor from a lost head position.
void logHealth(App &app) {
    if (now() < app.nextHealth) return;
    app.nextHealth = now() + 5 * kSecond;
    LOGI("health: %d left, %d right, %d depth frames, head flags %llx", app.framesSeen[0], app.framesSeen[1],
         app.depthsSeen, static_cast<unsigned long long>(app.headFlags));
    app.framesSeen[0] = app.framesSeen[1] = app.depthsSeen = 0;
}

void updateText(App &app) {
    if (now() < app.nextText) return;
    app.nextText = now() + kSecond / 5;
    std::string line = statusLine(app);
    if (line == app.shownText) return;
    LOGI("text: %s", line.c_str());
    if (app.textPanel.upload(
            renderText(app.env, line.c_str(), app.textPanel.width(), app.textPanel.height(), 56.0f)))
        app.shownText = line;
}

void updateCameras(App &app) {
    for (int i = 0; i < 2; i++) {
        if (!app.cameras[i].latest(app.frames[i])) continue;
        app.framesSeen[i]++;
        const int64_t stamp = app.frames[i].timestamp;
        const timespec t{static_cast<time_t>(stamp / kSecond), static_cast<long>(stamp % kSecond)};
        XrTime time = 0;
        XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
        constexpr XrSpaceLocationFlags kTracked =
            XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        app.frameReady[i] = XR_SUCCEEDED(app.toXrTime(app.instance, &t, &time)) &&
                            XR_SUCCEEDED(xrLocateSpace(app.head, app.floor, time, &head)) &&
                            (head.locationFlags & kTracked) == kTracked;
        app.headAtFrame[i] = head.pose;
    }
    if (!app.frameReady[0] || !app.frameReady[1]) return;
    if (std::abs(app.frames[0].timestamp - app.frames[1].timestamp) > kSecond / 100) return;
    if (app.lastPair == 0)
        LOGI("camera pair: taken %.2f ms apart, %.1f ms ago",
             (app.frames[1].timestamp - app.frames[0].timestamp) / 1e6, (now() - app.frames[0].timestamp) / 1e6);
    app.lastPair = now();
}

bool havePair(const App &app) {
    return app.frameReady[0] && app.frameReady[1] &&
           std::abs(app.frames[0].timestamp - app.frames[1].timestamp) <= kSecond / 100;
}

CameraView cameraView(const App &app, int i) {
    const CameraLens &lens = app.cameras[i].lens();
    CameraView view;
    view.width = app.frames[i].width;
    view.height = app.frames[i].height;
    view.focal = lens.focal, view.centerX = lens.centerX, view.centerY = lens.centerY;
    const XrQuaternionf toCamera{lens.rotation[0], lens.rotation[1], lens.rotation[2], lens.rotation[3]};
    view.pose.orientation = app.headAtFrame[i].orientation * inverse(toCamera);
    view.pose.position = transform(app.headAtFrame[i], {lens.position[0], lens.position[1], lens.position[2]});
    return view;
}

bool startedWith(App &app, const char *option) {
    JNIEnv *env = app.env;
    if (env->PushLocalFrame(8) != 0) return false;
    jobject activity = app.android->activity->clazz;
    jobject intent = env->CallObjectMethod(
        activity, env->GetMethodID(env->GetObjectClass(activity), "getIntent", "()Landroid/content/Intent;"));
    bool photo = intent && env->CallBooleanMethod(intent,
                                                  env->GetMethodID(env->GetObjectClass(intent), "getBooleanExtra",
                                                                   "(Ljava/lang/String;Z)Z"),
                                                  env->NewStringUTF(option), JNI_FALSE);
    env->PopLocalFrame(nullptr);
    return photo;
}

bool writeFile(const std::string &path, const void *data, size_t size) {
    FILE *file = fopen(path.c_str(), "wb");
    if (!file) return false;
    const bool good = fwrite(data, 1, size, file) == size;
    return fclose(file) == 0 && good;
}

// Both colour images, the depth in metres, and how the cameras and the depth map were placed in the room.
void savePhoto(App &app, const DepthFrame &frame, const std::vector<float> &depth) {
    std::string meta;
    auto add = [&](const char *name, std::initializer_list<float> values) {
        meta += name;
        char text[32];
        for (float v : values) {
            snprintf(text, sizeof text, " %.7g", v);
            meta += text;
        }
        meta += '\n';
    };
    auto addPose = [&](const char *name, const XrPosef &p) {
        add(name, {p.position.x, p.position.y, p.position.z, p.orientation.x, p.orientation.y, p.orientation.z,
                   p.orientation.w});
    };
    const char *names[2] = {"left", "right"};
    for (int i = 0; i < 2; i++) {
        const CameraView v = cameraView(app, i);
        add(names[i], {static_cast<float>(v.width), static_cast<float>(v.height), v.focal, v.centerX, v.centerY});
        addPose(names[i], v.pose);
    }
    add("depth", {static_cast<float>(frame.width), static_cast<float>(frame.height), frame.fov.angleLeft,
                  frame.fov.angleRight, frame.fov.angleUp, frame.fov.angleDown});
    addPose("depth", {app.headInRoom.orientation * frame.pose.orientation,
                      transform(app.headInRoom, frame.pose.position)});
    add("at", {app.roomPoint.x, app.roomPoint.y, app.roomPoint.z});

    const std::string base =
        std::string(app.android->activity->internalDataPath) + "/photo" + std::to_string(app.photos + 1);
    if (writeFile(base + ".left", app.frames[0].y.data(), app.frames[0].y.size()) &&
        writeFile(base + ".right", app.frames[1].y.data(), app.frames[1].y.size()) &&
        writeFile(base + ".leftuv", app.frames[0].uv.data(), app.frames[0].uv.size()) &&
        writeFile(base + ".rightuv", app.frames[1].uv.data(), app.frames[1].uv.size()) &&
        writeFile(base + ".depth", depth.data(), depth.size() * sizeof(float)) &&
        writeFile(base + ".txt", meta.data(), meta.size())) {
        app.photos++;
        LOGI("photo %d saved", app.photos);
    } else {
        LOGE("photo could not be saved");
    }
}

// Hands the newest camera pair and the depth around the viewed point to the measuring thread.
void submitJob(App &app, const DepthFrame &frame, const std::vector<float> &depth) {
    const float left = std::tan(frame.fov.angleLeft), right = std::tan(frame.fov.angleRight);
    const float down = std::tan(frame.fov.angleDown), up = std::tan(frame.fov.angleUp);
    app.job.points.clear();
    for (int j = 1; j < frame.height; j += 3)
        for (int i = 1; i < frame.width; i += 3) {
            const float z = depth[static_cast<size_t>(j) * frame.width + i];
            if (!(z > 0.15f && z < 5.0f)) continue;
            const float x = left + (i + 0.5f) / frame.width * (right - left),
                        y = down + (j + 0.5f) / frame.height * (up - down);
            app.job.points.push_back(transform(app.headInRoom, transform(frame.pose, {x * z, y * z, -z})));
        }
    for (int i = 0; i < 2; i++) {
        app.job.views[i] = cameraView(app, i);
        std::swap(app.job.pixels[i], app.frames[i].y);
        app.frameReady[i] = false;
    }
    app.job.at = app.roomPoint;
    app.job.choice = {};
    app.job.pick = app.pick;
    if (app.picked) {
        app.job.choice = app.choice;
        const bool from = app.choice.kind == Choice::Near || app.choice.kind == Choice::Larger;
        app.job.at = from ? app.anchor : app.clicked;
    }
    app.job.eye = transform(app.headInRoom, frame.pose.position);
    app.job.time = now() * 1e-9;
    app.measurer.submit(app.job);
}

void updateMeasurement(App &app) {
    MeasureResult result;
    if (!app.measurer.poll(result)) return;
    const Measurement &m = result.measurement;
    app.calibrated = result.calibrated;
    app.heightKnown = result.heightKnown;
    if (result.thickKnown && !app.thickKnown && app.picked && app.choice.gap) {
        LOGI("battens' thickness known: measuring this gap again");
        app.choice.kind = Choice::Smallest;
        app.choice.length = 0;
        app.votes.clear();
        app.track.clear();
        app.thickKnown = true;
        return;
    }
    app.thickKnown = app.thickKnown || result.thickKnown;
    if (std::hypot(result.shift.x - app.shift.x, result.shift.y - app.shift.y) > 0.4f) {
        // What was measured with the old correction does not fit the new.
        LOGI("right camera off by %.1f %.1f px, +- %.1f", result.shift.x, result.shift.y, result.shiftError);
        app.shift = result.shift;
        app.votes.clear();
        app.track.clear();
    }
    if (result.pick != app.pick) return; // the wearer chose something else meanwhile
    app.problem = m.problem;
    if (m.outlineCount) {
        app.outlineCount = m.outlineCount;
        std::copy(std::begin(m.outline), std::end(m.outline), app.outline);
        app.outlineAt = now();
    }
    // The first answer after a pick can be about the wrong edges: wait until some agree.
    if (app.picked && !m.problem && app.choice.kind == Choice::Smallest) {
        app.votes.push_back(m);
        if (app.votes.size() > 12) app.votes.erase(app.votes.begin());
        std::vector<Measurement> same;
        for (const Measurement &v : app.votes)
            if (v.round == m.round && std::abs(v.metres / m.metres - 1) < 0.03f && length(v.centre - m.centre) < 0.1f)
                same.push_back(v);
        LOGI("vote %s%.2f x %.2f cm by %s at %.2f m, %zu agree", m.gap ? "gap " : "", m.metres * 100, m.width * 100,
             m.how, result.distance, same.size());
        if (same.size() < (m.gap ? 3 : 2)) {
            app.problem = "Comparing...";
            return;
        }
        for (size_t i = 0; i + 1 < same.size(); i++) app.track.add(same[i], now() * 1e-9, true);
    }
    if (app.picked && !m.problem) {
        // Its size stays as first seen: following each new one would let it creep to another edge.
        if (app.choice.kind != Choice::Near) app.choice = {Choice::Near, m.roughLength, m.roughWidth, m.round, m.gap};
        if (app.track.count() >= 3 && std::abs(m.metres / app.track.metres() - 1) > 0.05f) {
            LOGI("ignored %.2f cm, picked %.2f cm", m.metres * 100, app.track.metres() * 100);
            return;
        }
        app.anchor = m.centre;
    } else if (app.picked && (app.choice.kind == Choice::Larger || app.choice.kind == Choice::Smaller) &&
               m.roughLength == 0) {
        app.choice.kind = Choice::Near; // nothing further that way: stay with what there was
    }
    if (m.problem) {
        LOGI("no measurement: %s (%.0f ms) at %.2f m, %d of %d points flat%s", m.problem, result.milliseconds,
             result.distance, result.surface.flat, result.surface.near, m.outlineCount ? ", outline" : "");
        return;
    }
    app.track.add(m, now() * 1e-9, app.picked);
    LOGI("measured %s%.2f x %.2f cm by %s at %.2f m, noise %.1f mm, match %.2f, %.0f ms; shown %.2f +- %.2f cm from %zu%s",
         m.round ? "round " : m.gap ? "gap " : "", m.metres * 100, m.width * 100, m.how, result.distance,
         m.sigma * 1000, m.match, result.milliseconds, app.track.metres() * 100, app.track.uncertainty() * 100,
         app.track.count(), app.track.stable() ? ", stable" : "");
}

// Where the ray first goes behind what the depth map saw.
bool land(const App &app, const Ray &ray, XrVector3f &out) {
    if (app.map.empty()) return false;
    const float left = std::tan(app.mapFov.angleLeft), right = std::tan(app.mapFov.angleRight);
    const float down = std::tan(app.mapFov.angleDown), up = std::tan(app.mapFov.angleUp);
    float before = 0; // how far the last step was in front of the surface; 0 when not known
    for (float t = 0.05f, last = 0.05f; t < 5; last = t, t += std::max(0.005f, 0.01f * t)) {
        const XrVector3f p = toLocal(app.mapPose, ray.from + ray.direction * t);
        float ahead = 0;
        if (p.z < -0.1f) {
            const int i = static_cast<int>((p.x / -p.z - left) / (right - left) * app.mapWidth),
                      j = static_cast<int>((p.y / -p.z - down) / (up - down) * app.mapHeight);
            if (i >= 0 && j >= 0 && i < app.mapWidth && j < app.mapHeight) {
                const float z = app.map[static_cast<size_t>(j) * app.mapWidth + i];
                if (z > 0.1f && z < 100) ahead = z + p.z;
            }
        }
        // A big jump is an edge of something the ray passes behind, such as the hand itself.
        if (before > 0 && ahead < 0 && ahead > -0.1f - 0.05f * t) {
            out = ray.from + ray.direction * (last + (t - last) * before / (before - ahead));
            return true;
        }
        before = std::max(ahead, 0.0f);
    }
    return false;
}

void updatePointing(App &app, XrTime displayTime) {
    app.isPointing = false;
    const bool pointed = app.controllers.pointing(app.floor, displayTime, app.ray) ||
                         (!app.photoMode && app.hands.pointing(app.floor, displayTime, app.ray));
    XrVector3f at;
    if (!pointed || !land(app, app.ray, at)) return;
    // Only what the wearer also looks at; the cameras have to see it.
    const XrVector3f seen = toLocal(app.headInRoom, at);
    if (seen.z > -0.1f || std::hypot(seen.x, seen.y) > -0.6f * seen.z) return;
    app.isPointing = app.hasPoint = true;
    app.roomPoint = at;
    app.point = seen;
    app.distance = length(seen);
}

// Trigger: the smallest shape around the point. A or X: the next larger one, B or Y the next smaller. Grip: the gap at
// the point; again, or pointing at nothing, lets go.
void updatePick(App &app) {
    auto choose = [&](Choice::Kind kind) {
        app.choice.kind = kind;
        app.pick++;
        app.votes.clear();
        app.track.clear();
        app.outlineAt = 0;
        app.problem = nullptr;
    };
    auto pickAt = [&](bool gap) {
        app.picked = true;
        app.clicked = app.roomPoint;
        app.choice = {};
        app.choice.gap = gap;
        choose(Choice::Smallest);
        LOGI("picked a %s at %.2f m", gap ? "gap" : "point", app.distance);
        if (app.recordMode) app.measurer.record(std::string(app.android->activity->internalDataPath) + "/recording");
    };
    if (app.controllers.pressed(Controllers::Trigger) && app.isPointing) pickAt(false);
    // Until the gap is found it is looked for where the wearer points, not only where that was at the press.
    if (app.picked && app.choice.gap && app.choice.kind == Choice::Smallest && app.isPointing) app.clicked = app.roomPoint;
    if (app.picked && app.choice.length > 0) {
        if (app.controllers.pressed(Controllers::Larger)) choose(Choice::Larger);
        if (app.controllers.pressed(Controllers::Smaller)) choose(Choice::Smaller);
    }
    if (app.controllers.pressed(Controllers::Grip)) {
        LOGI("grip: %s, %s", app.picked ? app.choice.gap ? "gap picked" : "object picked" : "nothing picked",
             app.isPointing ? "pointing" : "not pointing");
        if (app.isPointing && !(app.picked && app.choice.gap)) {
            pickAt(true);
        } else if (app.picked) {
            app.picked = false;
            choose(Choice::Best);
            app.choice = {};
        }
    }
}

void updateDepth(App &app, XrTime displayTime) {
    app.hasPoint = false;
    DepthFrame frame;
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(xrLocateSpace(app.head, app.floor, displayTime, &head))) app.headFlags = head.locationFlags;
    if (!app.depth.acquire(app.head, displayTime, frame)) return;
    app.depthsSeen++;
    if (!(head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) ||
        !(head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
        return;
    app.headInRoom = head.pose;
    app.lastDepth = now();

    // Straight ahead of the wearer, as a slope in the depth camera's own view (x right, y up, -z ahead).
    const XrVector3f ahead = rotate(inverse(frame.pose.orientation), {0, 0, -1});
    const float x = ahead.x / -ahead.z, y = ahead.y / -ahead.z;
    const float left = std::tan(frame.fov.angleLeft), right = std::tan(frame.fov.angleRight);
    const float down = std::tan(frame.fov.angleDown), up = std::tan(frame.fov.angleUp);
    const float z = app.probe.read(frame, {(x - left) / (right - left), (y - down) / (up - down)});
    if (z > 0) {
        app.hasPoint = true;
        app.point = transform(frame.pose, {x * z, y * z, -z});
        app.distance = z * std::sqrt(x * x + y * y + 1);
        app.roomPoint = transform(app.headInRoom, app.point);
    }
    updatePointing(app, displayTime);
    if (!app.hasPoint && !app.map.empty()) return;

    if (!havePair(app)) return;
    const bool photo = app.photoAt && now() >= app.photoAt;
    if (!photo && !app.measurer.idle()) return;
    std::vector<float> depth = app.probe.readAll(frame);
    if (depth.empty()) return;
    app.map = depth;
    app.mapWidth = frame.width, app.mapHeight = frame.height;
    app.mapFov = frame.fov;
    app.mapPose = {app.headInRoom.orientation * frame.pose.orientation, transform(app.headInRoom, frame.pose.position)};
    if (!app.hasPoint) return;
    if (photo) {
        app.photoAt = 0;
        savePhoto(app, frame, depth);
    }
    if (!app.measurer.idle()) return;
    // A picked object that is out of view keeps its value; nothing to measure.
    if (app.picked && app.choice.kind == Choice::Near) {
        const XrVector3f seen = toLocal(app.headInRoom, app.anchor);
        if (seen.z > -0.1f || std::hypot(seen.x, seen.y) > -0.6f * seen.z) return;
    }
    submitJob(app, frame, depth);
}

// The turn that lays a quad's width along a-b with its face towards the eye.
XrQuaternionf lineOrientation(XrVector3f a, XrVector3f b, XrVector3f eye) {
    const XrVector3f x = unit(b - a);
    const XrVector3f y = unit(cross(eye - a, x)), z = cross(x, y);
    // Rotation matrix (columns x, y, z) to quaternion, by its largest component.
    const float w2 = 1 + x.x + y.y + z.z, x2 = 1 + x.x - y.y - z.z, y2 = 1 - x.x + y.y - z.z,
                z2 = 1 - x.x - y.y + z.z;
    XrQuaternionf q;
    if (w2 >= x2 && w2 >= y2 && w2 >= z2) q = {y.z - z.y, z.x - x.z, x.y - y.x, w2};
    else if (x2 >= y2 && x2 >= z2) q = {x2, x.y + y.x, z.x + x.z, y.z - z.y};
    else if (y2 >= z2) q = {x.y + y.x, y2, y.z + z.y, z.x - x.z};
    else q = {z.x + x.z, y.z + z.y, z2, x.y - y.x};
    const float n = 1 / std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x * n, q.y * n, q.z * n, q.w * n};
}

void onSessionState(App &app, XrSessionState state) {
    LOGI("session state: %d", state);
    app.focused = state == XR_SESSION_STATE_FOCUSED;
    if (state == XR_SESSION_STATE_READY) {
        XrSessionBeginInfo info{XR_TYPE_SESSION_BEGIN_INFO};
        info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        app.running = check(app.instance, xrBeginSession(app.session, &info), "xrBeginSession");
        app.quit = !app.running;
    } else if (state == XR_SESSION_STATE_STOPPING) {
        app.running = false;
        stopSensors(app);
        check(app.instance, xrEndSession(app.session), "xrEndSession");
    } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
        app.running = false;
        app.quit = true;
    }
}

void pollXr(App &app) {
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(app.instance, &event) == XR_SUCCESS) {
        if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
            onSessionState(app, reinterpret_cast<XrEventDataSessionStateChanged &>(event).state);
        else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
            app.quit = true;
        event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void frame(App &app) {
    // Before the frame begins: the runtime refuses to read depth in the frame that started it.
    updatePermissions(app);

    XrFrameState state{XR_TYPE_FRAME_STATE};
    if (!check(app.instance, xrWaitFrame(app.session, nullptr, &state), "xrWaitFrame") ||
        !check(app.instance, xrBeginFrame(app.session, nullptr), "xrBeginFrame")) {
        app.quit = true;
        return;
    }

    XrCompositionLayerPassthroughFB passthrough{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    passthrough.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    passthrough.layerHandle = app.passthroughLayer;

    if (state.shouldRender) {
        app.controllers.update();
        updateCameras(app);
        updateDepth(app, state.predictedDisplayTime);
        updateMeasurement(app);
        if (!app.photoMode) updatePick(app);
        if (app.photoMode) {
            // Time for the head to settle, and after a pinch for the hand to leave the picture.
            const bool pressed = app.controllers.pressed(Controllers::Trigger);
            const bool pinched = app.hands.pinched(app.floor, state.predictedDisplayTime);
            if ((pressed || pinched) && !app.photoAt) {
                app.photoAt = now() + (pressed ? kSecond : 2 * kSecond);
                LOGI("photo asked for with a %s", pressed ? "button" : "pinch");
            }
        }
        logHealth(app);
        updateText(app);
    }

    std::vector<XrCompositionLayerQuad> quads;
    if (app.textPanel.hasContent()) quads.push_back(app.textPanel.layer(app.head, {0.0f, 0.14f, -1.0f}, 0.56f));
    // A line in the room; `width` is a part of the distance to it, so it looks equally thin near and far.
    const XrVector3f eye = app.headInRoom.position;
    auto draw = [&](const Panel &panel, XrVector3f a, XrVector3f b, float width) {
        const XrVector3f middle = (a + b) * 0.5f;
        XrCompositionLayerQuad line = panel.layer(app.floor, middle, 1.0f);
        line.size = {length(b - a), width * length(middle - eye)};
        line.pose.orientation = lineOrientation(a, b, eye);
        quads.push_back(line);
    };
    const bool value = app.track.hasValue(now() * 1e-9, app.picked);
    if (value) {
        // Over the object itself. The thin bars at the ends lie on the very edges that were measured.
        const Panel &panel = app.linePanels[app.calibrated && app.track.stable() ? 1 : 0];
        const XrVector3f a = app.track.a(), b = app.track.b();
        const float half = 0.03f * length((a + b) * 0.5f - eye);
        draw(panel, a, b, 0.003f);
        draw(panel, a - app.track.alongA() * half, a + app.track.alongA() * half, 0.003f);
        draw(panel, b - app.track.alongB() * half, b + app.track.alongB() * half, 0.003f);
    } else if (app.outlineAt && now() - app.outlineAt < kSecond) {
        for (int i = 0; i < app.outlineCount; i++)
            draw(app.guidePanel, app.outline[i], app.outline[(i + 1) % app.outlineCount], 0.0025f);
    }
    if (app.isPointing) draw(app.guidePanel, app.ray.from, app.roomPoint, 0.002f);
    if (app.isPointing || (!value && app.hasPoint))
        quads.push_back(app.dotPanel.layer(app.head, app.point, 0.01f * app.distance));
    std::vector<const XrCompositionLayerBaseHeader *> layers{
        reinterpret_cast<XrCompositionLayerBaseHeader *>(&passthrough)};
    for (const XrCompositionLayerQuad &quad : quads)
        layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader *>(&quad));

    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
    end.displayTime = state.predictedDisplayTime;
    end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    end.layerCount = state.shouldRender ? static_cast<uint32_t>(layers.size()) : 0;
    end.layers = layers.data();
    if (!check(app.instance, xrEndFrame(app.session, &end), "xrEndFrame")) app.quit = true;
}

void destroy(App &app) {
    stopSensors(app);
    // Destroying the instance destroys the session and everything made from it.
    if (app.instance) xrDestroyInstance(app.instance);
    if (app.display != EGL_NO_DISPLAY) {
        eglMakeCurrent(app.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (app.surface != EGL_NO_SURFACE) eglDestroySurface(app.display, app.surface);
        if (app.context != EGL_NO_CONTEXT) eglDestroyContext(app.display, app.context);
        eglTerminate(app.display);
    }
}

} // namespace

void android_main(android_app *android) {
    App app;
    app.android = android;
    android->activity->vm->AttachCurrentThread(&app.env, nullptr);

    app.photoMode = startedWith(app, "photo");
    app.recordMode = startedWith(app, "record");
    app.quit = !(createInstance(app) && createGraphics(app) && createSession(app) && createPassthrough(app) &&
                 createPanels(app));
    if (!app.quit) LOGI("ready");

    bool finishing = false;
    while (!android->destroyRequested) {
        if (app.quit && !finishing) {
            finishing = true;
            ANativeActivity_finish(android->activity);
        }
        // While frames run, xrWaitFrame sets the pace; otherwise wait here a little instead of spinning.
        int timeout = app.running ? 0 : 50;
        android_poll_source *source = nullptr;
        while (ALooper_pollOnce(timeout, nullptr, nullptr, reinterpret_cast<void **>(&source)) >= 0) {
            if (source) source->process(android, source);
            if (android->destroyRequested) break;
            timeout = 0;
            source = nullptr;
        }
        if (finishing || android->destroyRequested) continue;
        pollXr(app);
        if (app.running && !app.quit) frame(app);
    }

    destroy(app);
    android->activity->vm->DetachCurrentThread();
}
