#include "hands.h"

// Fingertip joints sit inside the finger, so touching tips still leave a gap. Opening needs more room than
// closing, or one pinch would count several times.
constexpr float kClose = 0.018f, kOpen = 0.035f;

bool Hands::start(XrInstance instance, XrSession session) {
    instance_ = instance;
    PFN_xrCreateHandTrackerEXT create = nullptr;
    if (!load(instance, "xrCreateHandTrackerEXT", create) || !load(instance, "xrDestroyHandTrackerEXT", destroy_) ||
        !load(instance, "xrLocateHandJointsEXT", locate_))
        return false;
    for (int i = 0; i < 2; i++) {
        XrHandTrackerCreateInfoEXT info{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
        info.hand = i == 0 ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
        info.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
        if (!check(instance, create(session, &info, &trackers_[i]), "xrCreateHandTrackerEXT")) {
            stop();
            return false;
        }
    }
    LOGI("hand tracking started");
    return true;
}

void Hands::stop() {
    for (int i = 0; i < 2; i++) {
        if (trackers_[i]) destroy_(trackers_[i]);
        trackers_[i] = XR_NULL_HANDLE;
        closed_[i] = true;
        smooth_[i] = {};
    }
}

bool Hands::locate(int hand, XrSpace space, XrTime time,
                   XrHandJointLocationEXT (&joints)[XR_HAND_JOINT_COUNT_EXT]) {
    if (!trackers_[hand]) return false;
    XrHandJointLocationsEXT locations{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
    locations.jointCount = XR_HAND_JOINT_COUNT_EXT;
    locations.jointLocations = joints;
    XrHandJointsLocateInfoEXT info{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
    info.baseSpace = space;
    info.time = time;
    return XR_SUCCEEDED(locate_(trackers_[hand], &info, &locations)) && locations.isActive &&
           (joints[XR_HAND_JOINT_THUMB_TIP_EXT].locationFlags & joints[XR_HAND_JOINT_INDEX_TIP_EXT].locationFlags &
            XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
}

bool Hands::pinched(XrSpace space, XrTime time) {
    bool started = false;
    for (int i = 0; i < 2; i++) {
        XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT] = {};
        if (!locate(i, space, time, joints)) continue;
        const float gap = length(joints[XR_HAND_JOINT_THUMB_TIP_EXT].pose.position -
                                 joints[XR_HAND_JOINT_INDEX_TIP_EXT].pose.position);
        if (!closed_[i] && gap < kClose) closed_[i] = started = true;
        else if (closed_[i] && gap > kOpen) closed_[i] = false;
    }
    return started;
}

bool Hands::pointing(XrSpace space, XrTime time, Ray &out) {
    bool found = false;
    for (int i = 0; i < 2; i++) {
        XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT] = {};
        auto at = [&](XrHandJointEXT joint) { return joints[joint].pose.position; };
        // How straight a finger is: 1 when its first and last bones run the same way.
        auto straight = [&](XrHandJointEXT proximal, XrHandJointEXT middle, XrHandJointEXT tip) {
            return dot(unit(at(middle) - at(proximal)), unit(at(tip) - at(middle)));
        };
        // Once pointing, a bit less straight will do, or the ray would flicker.
        const bool before = length(smooth_[i]) > 0;
        if (!locate(i, space, time, joints) ||
            straight(XR_HAND_JOINT_INDEX_PROXIMAL_EXT, XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,
                     XR_HAND_JOINT_INDEX_TIP_EXT) < (before ? 0.8f : 0.9f) ||
            straight(XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT, XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT,
                     XR_HAND_JOINT_MIDDLE_TIP_EXT) > (before ? 0.6f : 0.4f) ||
            straight(XR_HAND_JOINT_RING_PROXIMAL_EXT, XR_HAND_JOINT_RING_INTERMEDIATE_EXT,
                     XR_HAND_JOINT_RING_TIP_EXT) > (before ? 0.6f : 0.4f)) {
            smooth_[i] = {};
            continue;
        }
        const XrVector3f now = unit(at(XR_HAND_JOINT_INDEX_TIP_EXT) - at(XR_HAND_JOINT_INDEX_PROXIMAL_EXT));
        smooth_[i] = before ? unit(smooth_[i] * 0.85f + now * 0.15f) : now;
        if (!found) out = {at(XR_HAND_JOINT_INDEX_TIP_EXT), smooth_[i]};
        found = true;
    }
    return found;
}
