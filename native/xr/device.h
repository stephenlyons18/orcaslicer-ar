// What differs between headsets, as data: the controllers' bindings and how the room is shown. No headset is named in the
// rest of the code; support for a new controller is one more row here (checked by tests/device_test.cpp).
#pragma once
#include <openxr/openxr.h>
#include <vector>

namespace oxr {

enum class Act { Aim, Grip, Select, Squeeze, Stick, Menu, Context };
/** Below /user/hand/<side>/input/; nullptr: not on that side. An action may be on more than one button. */
struct Bind { Act act; const char* left; const char* right; };
struct ControllerProfile {
    const char* path;
    const char* extension;      // must be enabled for it; nullptr: core OpenXR
    std::vector<Bind> binds;
    bool touchModel = false;    // our controller models (assets/models) show this one
    bool haptic = true;         // it vibrates (/user/hand/<side>/output/haptic)
};

/** A runtime picks the profile that fits its controllers best; one it does not know is skipped. */
inline const std::vector<ControllerProfile>& controllerProfiles() {
    // aim, grip, trigger and stick are named alike nearly everywhere
    auto with = [](const char* squeeze, const char* stick, std::vector<Bind> more) {
        std::vector<Bind> b{{Act::Aim, "aim/pose", "aim/pose"}, {Act::Grip, "grip/pose", "grip/pose"}, {Act::Select, "trigger/value", "trigger/value"},
                            {Act::Squeeze, squeeze, squeeze}, {Act::Stick, stick, stick}};
        b.insert(b.end(), more.begin(), more.end());
        return b;
    };
    const std::vector<Bind> xyab{{Act::Menu, "x/click", "a/click"}, {Act::Context, "y/click", "b/click"}};
    std::vector<Bind> touch = xyab; touch.push_back({Act::Menu, "menu/click", nullptr});   // and the left one's menu button
    static const std::vector<ControllerProfile> all{
        {"/interaction_profiles/khr/simple_controller", nullptr,
         {{Act::Aim, "aim/pose", "aim/pose"}, {Act::Grip, "grip/pose", "grip/pose"}, {Act::Select, "select/click", "select/click"}, {Act::Menu, "menu/click", "menu/click"}}},
        {"/interaction_profiles/khr/generic_controller", "XR_KHR_generic_controller",
         with("squeeze/value", "thumbstick", {{Act::Menu, "primary/click", "primary/click"}, {Act::Context, "secondary/click", "secondary/click"}})},
        // Meta Quest: 3 and 3S, Pro, then every other Touch controller (and what a runtime maps to Touch)
        {"/interaction_profiles/meta/touch_controller_plus", "XR_META_touch_controller_plus", with("squeeze/value", "thumbstick", touch), true},
        {"/interaction_profiles/facebook/touch_controller_pro", "XR_FB_touch_controller_pro", with("squeeze/value", "thumbstick", touch), true},
        {"/interaction_profiles/oculus/touch_controller", nullptr, with("squeeze/value", "thumbstick", touch), true},
        // Steam Frame (partner.steamgames.com/doc/steamhardware/steamframe/input; not in the Khronos registry yet)
        {"/interaction_profiles/valve/frame_controller_valve", "XR_VALVE_frame_controller_interaction",
         with("squeeze/value", "thumbstick", {{Act::Menu, "view/click", "menu/click"}, {Act::Context, "dpad_up/click", "b/click"}})},
        {"/interaction_profiles/valve/index_controller", nullptr,
         with("squeeze/value", "thumbstick", {{Act::Menu, "b/click", "b/click"}, {Act::Context, "a/click", "a/click"}})},
        {"/interaction_profiles/bytedance/pico_neo3_controller", "XR_BD_controller_interaction", with("squeeze/value", "thumbstick", xyab)},
        {"/interaction_profiles/bytedance/pico4_controller", "XR_BD_controller_interaction", with("squeeze/value", "thumbstick", xyab)},
        {"/interaction_profiles/bytedance/pico_ultra_controller_bd", "XR_BD_ultra_controller_interaction", with("squeeze/value", "thumbstick", xyab)},
        {"/interaction_profiles/htc/vive_focus3_controller", "XR_HTC_vive_focus3_controller_interaction", with("squeeze/click", "thumbstick", xyab)},
        {"/interaction_profiles/htc/vive_cosmos_controller", "XR_HTC_vive_cosmos_controller_interaction", with("squeeze/click", "thumbstick", xyab)},
        {"/interaction_profiles/htc/vive_controller", nullptr,
         with("squeeze/click", "trackpad", {{Act::Menu, "menu/click", "menu/click"}, {Act::Context, "trackpad/click", "trackpad/click"}})},
        {"/interaction_profiles/hp/mixed_reality_controller", "XR_EXT_hp_mixed_reality_controller", with("squeeze/value", "thumbstick", xyab)},
        {"/interaction_profiles/microsoft/motion_controller", nullptr,
         with("squeeze/click", "thumbstick", {{Act::Menu, "menu/click", "menu/click"}, {Act::Context, "thumbstick/click", "thumbstick/click"}})},
    };
    return all;
}

/** Hands: the system's pinch (its "select") and grasp, as on its own UI. */
inline const ControllerProfile& handProfileBindings() {
    static const ControllerProfile p{"/interaction_profiles/ext/hand_interaction_ext", "XR_EXT_hand_interaction",
        {{Act::Aim, "aim/pose", "aim/pose"}, {Act::Grip, "grip/pose", "grip/pose"},
         {Act::Select, "aim_activate_ext/value", "aim_activate_ext/value"}, {Act::Squeeze, "grasp_ext/value", "grasp_ext/value"}}, false, false};
    return p;
}

/** How the room is shown behind the plate. Meta: a camera layer of its own (XR_FB_passthrough). Everyone else: the
 *  standard blend modes. Neither: the app draws a floor and background instead, and everything still works. */
struct RoomView {
    bool available = false;                                                   // the room can be shown at all
    bool layer = false;                                                       // by a passthrough layer, not a blend mode
    XrEnvironmentBlendMode shown = XR_ENVIRONMENT_BLEND_MODE_OPAQUE, hidden = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
};
inline RoomView chooseRoomView(const std::vector<XrEnvironmentBlendMode>& modes, bool passthroughLayer) {
    auto has = [&](XrEnvironmentBlendMode m) { for (auto x : modes) if (x == m) return true; return false; };
    RoomView v;
    // see-through glasses may offer no opaque mode; only a mode from the list may be submitted
    if (!modes.empty() && !has(XR_ENVIRONMENT_BLEND_MODE_OPAQUE)) v.shown = v.hidden = modes[0];
    if (passthroughLayer) { v.available = v.layer = true; return v; }
    if (has(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND)) { v.available = true; v.shown = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND; }
    else if (has(XR_ENVIRONMENT_BLEND_MODE_ADDITIVE)) { v.available = true; v.shown = XR_ENVIRONMENT_BLEND_MODE_ADDITIVE; }
    return v;
}

}  // namespace oxr
