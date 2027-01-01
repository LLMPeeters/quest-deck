#pragma once
// Pinching and pointing with either hand (XR_EXT_hand_tracking).
#include "pointer.h"

class Hands {
  public:
    // Needs the HAND_TRACKING permission.
    bool start(XrInstance instance, XrSession session);
    void stop();
    bool isRunning() const { return trackers_[0] != XR_NULL_HANDLE; }
    // True in the one frame in which a hand closes its thumb and index finger. Call once per frame.
    bool pinched(XrSpace space, XrTime time);

    // True while a hand points: index finger straight, middle and ring finger curled. The ray follows the finger.
    bool pointing(XrSpace space, XrTime time, Ray &out);

  private:
    bool locate(int hand, XrSpace space, XrTime time, XrHandJointLocationEXT (&joints)[XR_HAND_JOINT_COUNT_EXT]);

    XrVector3f smooth_[2] = {}; // pointing direction, steadied; zero while not pointing
    XrInstance instance_ = XR_NULL_HANDLE;
    XrHandTrackerEXT trackers_[2] = {};
    // Closed until seen open, so a hand that is already closed when tracking starts does not count.
    bool closed_[2] = {true, true};
    PFN_xrDestroyHandTrackerEXT destroy_ = nullptr;
    PFN_xrLocateHandJointsEXT locate_ = nullptr;
};
