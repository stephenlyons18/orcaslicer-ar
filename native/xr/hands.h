// Tracked hands (XR_EXT_hand_tracking) turned into the same input a controller gives. (Their models: gltf_model.)
//
//   pinch (thumb + index) ......... trigger: touch the UI / the app's 3D view, tap = click, pinch + move = drag
//   pinch (thumb + middle) ........ B / Y: the view's context menu (a right click)
//   fist (every finger closed) .... grip: at the bed it holds the bed (two fists: turn + resize), at an object the object
//   left palm towards you + pinch . held 0.7 s: everything back in front of you
//   index finger on a window ...... touches it directly (poke), as on a touch screen
#pragma once
#include "xmath.h"

namespace oxr {

// XR_EXT_hand_tracking's joint set
enum HandJoint {
    JPalm = 0, JWrist = 1,
    JThumbMeta = 2, JThumbProx = 3, JThumbDist = 4, JThumbTip = 5,
    JIndexMeta = 6, JIndexProx = 7, JIndexInter = 8, JIndexDist = 9, JIndexTip = 10,
    JMiddleMeta = 11, JMiddleProx = 12, JMiddleInter = 13, JMiddleDist = 14, JMiddleTip = 15,
    JRingMeta = 16, JRingProx = 17, JRingInter = 18, JRingDist = 19, JRingTip = 20,
    JLittleMeta = 21, JLittleProx = 22, JLittleInter = 23, JLittleDist = 24, JLittleTip = 25,
    kHandJoints = 26
};

struct HandInput {
    bool active = false;        // pose tracked this frame
    Pose aim, grip;             // world (stage) space, scale 1; aim points down -Z
    float select = 0;           // trigger value 0..1
    float squeeze = 0;          // grip value 0..1 (0 on controllers without one)
    float stickX = 0, stickY = 0;
    bool menu = false;          // menu / A / X button
    bool menuHeld = false;      // it has been held long enough already (the hand gesture times itself)
    bool context = false;       // B / Y button: the view's context menu
    bool noContext = false;     // this controller has no such button
    bool noGrip = false;        // nor a grip: at the bed its trigger holds the bed
    // a tracked hand (no controller in it): its joints (world; radius in m), the rest read from them (handGestures)
    bool hand = false;
    Pose joints[kHandJoints]; float radii[kHandJoints] = {};
    bool runtimeAim = false;    // aim and pinch strengths from the runtime (XR_FB_hand_tracking_aim)
    float pinchIndex = 0, pinchMiddle = 0; bool menuGesture = false, systemGesture = false;
    /** The system's own pinch and grasp for this hand (XR_EXT_hand_interaction: what the headset's own UI uses). */
    bool sysGestures = false; float sysPinch = 0, sysGrasp = 0;
    bool noRay = false;         // no ray shown or used (the palm turned to the eyes: the menu gesture)
    bool steady = true;         // the hand is seen, not guessed (no gesture starts on a guess)
    float closing = 0;          // how near thumb and index are to a pinch, 0..1
    bool poke = false;          // the index finger is at a window, touching it directly (set by Interaction; no ray shown)
};

/** Gesture state of one hand between frames (hysteresis, the smoothed ray). */
struct HandGestures {
    bool pinch = false, middle = false, fist = false, palmUp = false, init = false;
    float fistT = 0, pinchT = 0, middleT = 0, menuT = 0;   // how long each has been about to change; the menu gesture: held
    V3 dir{0, 0, -1};
};

/** Where the ray of a hand starts its line from (an estimated shoulder): the ray runs from there through the hand. */
V3 shoulderPoint(const Pose& head, bool left);
/** Fills a tracked hand's controller input (aim, grip, select, squeeze, menu, context) from its joints, or from the
 *  runtime's own aim and pinch strengths when it gives them (`runtimeAim`). */
void handGestures(HandInput& h, const Pose& head, bool left, HandGestures& g, float dt);

/** A hand's joints posed from its palm (palm frame: -Z towards the fingers, +Y the back of the hand): open, or curled
 *  into a pinch (thumb to index / middle) or a fist; `rest`: how far the middle, ring and little fingers curl anyway
 *  (a relaxed hand pinching). For tests and the simulator, where there are no hand trackers. */
void syntheticHand(HandInput& h, const Pose& palm, bool left, float pinch, float fist, float middlePinch = 0, float rest = 0);
/** The palm pose that puts this synthetic hand's ray (handGestures, without the runtime's aim) along `dir` from the shoulder. */
Pose palmForRay(const Pose& head, bool left, V3 dir, float reach = 0.42f);
/** The palm pose that puts the open synthetic hand's index fingertip at `tip`, the finger pointing along `dir`. */
Pose palmForTip(bool left, V3 tip, V3 dir);

/** The WebXR name of a joint (the hand models' bone names): "wrist", "index-finger-phalanx-proximal", ...; "" for the palm. */
const char* jointName(int joint);

}  // namespace oxr
