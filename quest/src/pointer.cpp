#include "pointer.h"

#include <cstring>
#include <iterator>

bool Controllers::create(XrInstance instance, XrSession session) {
    instance_ = instance;
    session_ = session;
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(set.actionSetName, "measure");
    strcpy(set.localizedActionSetName, "Measure");
    if (!check(instance, xrCreateActionSet(instance, &set, &set_), "xrCreateActionSet")) return false;

    const char *names[2] = {"/user/hand/left", "/user/hand/right"};
    for (int i = 0; i < 2; i++)
        if (!check(instance, xrStringToPath(instance, names[i], &hands_[i]), "hand path")) return false;
    XrActionCreateInfo action{XR_TYPE_ACTION_CREATE_INFO};
    strcpy(action.actionName, "aim");
    strcpy(action.localizedActionName, "Point at an object");
    action.actionType = XR_ACTION_TYPE_POSE_INPUT;
    action.countSubactionPaths = 2;
    action.subactionPaths = hands_;
    if (!check(instance, xrCreateAction(set_, &action, &aim_), "xrCreateAction")) return false;

    const char *buttonNames[kButtons][2] = {
        {"pick", "Pick an object"}, {"larger", "Larger"}, {"smaller", "Smaller"}, {"release", "Let go"}};
    for (int i = 0; i < kButtons; i++) {
        XrActionCreateInfo button{XR_TYPE_ACTION_CREATE_INFO};
        strcpy(button.actionName, buttonNames[i][0]);
        strcpy(button.localizedActionName, buttonNames[i][1]);
        button.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
        if (!check(instance, xrCreateAction(set_, &button, &buttons_[i]), "xrCreateAction")) return false;
    }

    const struct {
        XrAction action;
        const char *path;
    } inputs[] = {
        {aim_, "/user/hand/left/input/aim/pose"},
        {aim_, "/user/hand/right/input/aim/pose"},
        {buttons_[Trigger], "/user/hand/left/input/trigger/value"},
        {buttons_[Trigger], "/user/hand/right/input/trigger/value"},
        {buttons_[Larger], "/user/hand/left/input/x/click"},
        {buttons_[Larger], "/user/hand/right/input/a/click"},
        {buttons_[Smaller], "/user/hand/left/input/y/click"},
        {buttons_[Smaller], "/user/hand/right/input/b/click"},
        {buttons_[Grip], "/user/hand/left/input/squeeze/value"},
        {buttons_[Grip], "/user/hand/right/input/squeeze/value"},
    };
    constexpr uint32_t kInputs = std::size(inputs);
    XrActionSuggestedBinding bindings[kInputs] = {};
    for (uint32_t i = 0; i < kInputs; i++) {
        bindings[i].action = inputs[i].action;
        if (!check(instance, xrStringToPath(instance, inputs[i].path, &bindings[i].binding), inputs[i].path))
            return false;
    }
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.countSuggestedBindings = kInputs;
    suggested.suggestedBindings = bindings;
    if (!check(instance,
               xrStringToPath(instance, "/interaction_profiles/oculus/touch_controller", &suggested.interactionProfile),
               "controller profile") ||
        !check(instance, xrSuggestInteractionProfileBindings(instance, &suggested), "suggest bindings"))
        return false;

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &set_;
    if (!check(instance, xrAttachSessionActionSets(session, &attach), "attach actions")) return false;
    for (int i = 0; i < 2; i++) {
        XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        space.action = aim_;
        space.subactionPath = hands_[i];
        space.poseInActionSpace.orientation.w = 1;
        if (!check(instance, xrCreateActionSpace(session, &space, &spaces_[i]), "aim space")) return false;
    }
    return true;
}

void Controllers::update() {
    const XrActiveActionSet active{set_, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    synced_ = xrSyncActions(session_, &sync) == XR_SUCCESS; // not while the app is out of focus
}

bool Controllers::pressed(Button button) {
    XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
    get.action = buttons_[button];
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    return synced_ && XR_SUCCEEDED(xrGetActionStateBoolean(session_, &get, &state)) && state.isActive &&
           state.changedSinceLastSync && state.currentState;
}

bool Controllers::pointing(XrSpace space, XrTime time, Ray &out) {
    if (!synced_) return false;
    bool found = false;
    XrTime latest = 0;
    for (int i = 0; i < 2; i++) {
        XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
        get.action = aim_;
        get.subactionPath = hands_[i];
        XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
        XrSpaceLocation at{XR_TYPE_SPACE_LOCATION};
        constexpr XrSpaceLocationFlags kTracked =
            XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        if (XR_FAILED(xrGetActionStatePose(session_, &get, &state)) || !state.isActive ||
            XR_FAILED(xrLocateSpace(spaces_[i], space, time, &at)) || (at.locationFlags & kTracked) != kTracked)
            continue;
        const XrVector3f direction = rotate(at.pose.orientation, {0, 0, -1});
        // A hand is never perfectly still: a third of a degree within three seconds.
        if (length(direction - rested_[i]) > 0.006f) {
            rested_[i] = direction;
            moved_[i] = time;
        }
        if (time - moved_[i] > 3'000'000'000 || moved_[i] <= latest) continue;
        latest = moved_[i];
        out = {at.pose.position, direction};
        found = true;
    }
    return found;
}
