#pragma once
// Where a held controller points, and its buttons.
#include "xr.h"

struct Ray {
    XrVector3f from{}, direction{}; // direction has length 1
};

class Controllers {
  public:
    bool create(XrInstance instance, XrSession session); // once per session
    void update(); // once per frame, before the calls below
    enum Button { Trigger, Larger, Smaller, Grip, kButtons }; // Larger is A or X, Smaller B or Y
    // True in the one frame in which it goes down on either controller.
    bool pressed(Button button);
    // False when no controller is held: one lying still on a table does not count.
    bool pointing(XrSpace space, XrTime time, Ray &out);

  private:
    XrInstance instance_ = XR_NULL_HANDLE;
    XrSession session_ = XR_NULL_HANDLE;
    XrActionSet set_ = XR_NULL_HANDLE;
    XrAction aim_ = XR_NULL_HANDLE, buttons_[kButtons] = {};
    bool synced_ = false;
    XrPath hands_[2] = {};
    XrSpace spaces_[2] = {};
    XrVector3f rested_[2] = {}; // where it pointed when it last moved
    XrTime moved_[2] = {};
};
