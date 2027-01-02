// What the user does in XR, independent of OpenXR: hands in, model / panel poses, highlights and callbacks out. The OpenXR
// session (xr_session) and the headset-free preview both feed it HandInput every frame.
//
//   ray on the UI panel:  trigger = touch (tap, drag)   thumbstick up/down = scroll
//   bar on top of it:     trigger, grip, pinch or fist held there moves that window; nothing else does
//   ray on the model:     trigger click = pick the face / edge (into the document's selection)
//   a hand at the bed:    grip or fist closed there carries it, both hands also turn and resize it (hold.h). Closed anywhere
//                         else it does nothing, and the thumbstick and the ray never move the bed
//   menu / A / X, held:   onMenu (the app shows / recentres the panel, or switches documents)
//
// With `host` on (OrcaSlicer XR) the scene is the app's own: it draws it for each eye and says where a ray hits it.
// With `onViewport` set the space around the panel is the app's 3D view: the trigger anywhere off the panel
// is a finger on that view (tap, drag, double tap) and pointing is a hovering mouse, so every tool of the app (picking,
// the sketcher, Draft points, drag arrows) works on the model in the room;
// B / Y opens the view's context menu. The app sends back what its view draws: preselection, overlay, the sketch.
//   holding (hold.h): the bed moves only while a grip or fist that closed at it holds it; the window only by the bar on top
//   badge (under the panel): the bed's size, smaller / real size / larger
//   hands (no controllers): see hands.h; pinch = trigger, fist = grip, an index finger touches the windows directly
//   build plate: a tabletop on the model's ground plane (FreeCAD's XY plane) around its origin, with a grid and the axes;
//                the model stands on it
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "gltf_model.h"
#include "hands.h"
#include "hold.h"
#include "renderer.h"
#include "scene.h"
#include "xmath.h"

namespace oxr {

/** One part of the UI image shown as its own flat surface: the pixel rectangle (x y w h) at a pose relative to the panel,
 *  `pxPerM` pixels per metre. */
struct Sheet { float x = 0, y = 0, w = 0, h = 0; Pose local, home; float pxPerM = 1600; };   // home: where placePanel puts it

/** The app's interface in the world. Without `sheets` it is one flat surface: local +Z faces the user, X right, Y up, size
 *  in metres. With `sheets` (OrcaSlicer XR) the image is cut into surfaces arranged around the user, see-through where the
 *  UI draws nothing (`seeThrough`: the image's alpha, read back into `mask`, decides what the ray hits). */
struct Panel {
    bool visible = false;
    Pose pose;                  // centre (with sheets: the place the user stands, facing the UI)
    float width = 1.0f, height = 0.625f;
    int pxW = 1600, pxH = 1000; // texture / touch coordinate space
    GLuint tex = 0; bool external = false;
    GLuint sharp = 0;           // with sheets: a mipmapped copy of the image, what the sheets show (sharper, no shimmer)
    std::vector<Sheet> sheets; bool seeThrough = false; int badgeSheet = -1;   // the scale badge hangs under this sheet
    /** Windows over the UI (menus, popups, dialogs: x y w h px, bottom to top). Each is shown whole, on the plane of the
     *  sheet it mostly covers and a little in front of it, and is left out of the other sheets: a menu dropping from the
     *  bars into the view area is not cut in two. */
    std::vector<float> popups;
    Sheet popupSheet(size_t i) const;
    std::vector<uint8_t> mask; int maskW = 0, maskH = 0;     // alpha at 1/maskScale of the image
    static constexpr int maskScale = 8;
    bool solid(float px, float py) const;                    // something drawn at (or right next to) this pixel
};

enum PanelAction { PanelDown = 0, PanelMove = 1, PanelUp = 2, PanelHover = 3, PanelLeave = 4, PanelScroll = 5, PanelRightClick = 6 };

/** A scene the app draws and picks itself (OrcaSlicer's 3D view), instead of `Interaction::scene`. */
struct HostScene {
    bool on = false;
    std::function<bool(V3* min, V3* max)> bounds;                                   // model mm
    /** mm along a model ray, < 0: nothing. `thing`: it is at something to take or work on, not only over the bed. */
    std::function<float(int hand, V3 o, V3 d, bool* thing)> hit;
    /** The depth range (mm) of what `draw` left in the depth buffer: hands are drawn into the same one, so what is nearer hides them. */
    std::function<void(float* nearMm, float* farMm)> depthRange;
    /** Draw it into the eye's image (EyeView::color / depth): view (rigid: eye from model, mm) and projection, near / far
     *  in mm. Afterwards our framebuffer is bound again, with the scene's depth in it. */
    std::function<void(const M4& view, const M4& proj, const struct EyeView& eye, float nearMm, float farMm)> draw;
};

/** The eye being drawn (set before Interaction::render): its pose, field of view (OpenXR angles), image size, and the
 *  image itself: colour texture and depth-stencil renderbuffer (multisampled through GL_EXT_multisampled_render_to_texture
 *  when samples > 1), the framebuffer our drawing uses. */
struct EyeView {
    Pose pose; float left = -0.8f, right = 0.8f, up = 0.6f, down = -0.6f; int w = 1, h = 1; float nearM = 0.02f, farM = 50.f;
    GLuint color = 0, depth = 0, fbo = 0; int samples = 1; int index = 0;   // (0 left, 1 right)
};

/** An extra surface floating in front of the user, its image drawn by the app (an on-screen keyboard): local pose
 *  relative to the panel, size (m); a ray or a fingertip on it reports where (0..1 from the top left). */
struct Floater { bool visible = false; GLuint tex = 0; Pose local; float w = 0.5f, h = 0.2f; };

class Interaction {
public:
    Scene scene;
    HostScene host;
    EyeView eye;
    Floater keyboard;
    std::function<void(int hand, int action, float u, float v)> onKeyboard;   // 0 pressed 1 held 2 let go 3 over it 4 away
    Pose model{};               // scene (mm) -> world (m)
    Panel panel;
    ElemRef hover[2];
    /** The document's selection. With `hostSelection` the app owns it (onPick reports clicks and the app sends the
     *  selection back); otherwise clicks toggle it here. */
    std::vector<ElemRef> selected; bool hostSelection = false;
    std::function<void(const ElemRef& ref, V3 modelPoint)> onPick;          // invalid ref = click on empty space
    std::function<void(int action, float x, float y)> onPanelPointer;      // x, y in panel pixels (scroll: y = amount)
    /** The other hand on the panel while the first one presses it, a second finger: PanelDown, PanelMove, PanelUp. */
    std::function<void(int action, float x, float y)> onPanelSecond;
    std::function<void()> onMenu;
    /** A short vibration of a held controller: something was pressed, taken or let go (strength 0..1). Never for bare hands. */
    std::function<void(int hand, float strength, float seconds)> onHaptic;
    /** The bed at its real size, 1 mm = 1 mm. */
    bool realSize() const { return std::fabs(model.scale / 0.001f - 1) < 0.005f; }
    /** The view of the bed resized about its middle, where it stands: a step smaller (-1) or larger (1), or real size (0). */
    void resize(int step);
    /** The model moves so that its point `to` is where `from` was. */
    void recentre(V3 from, V3 to) { model.pos = model.pos + apply(model, from) - apply(model, to); }
    bool grabbing() const { return bedHold.holding(); }
    bool grabs(int hand) const { return bedHold.holding(hand); }
    /** May a grip at one of the app's objects take hold of it, as a pinch does? (Not while a tool would use the press.) */
    std::function<bool()> gripTakes;
    float floorY = 0;            // world height of the floor (0 in stage space)
    /** Passthrough (the headset's cameras: your room behind the model and the UI). `passthroughAvailable` is set by the
     *  session; the badge's PASSTHROUGH button switches `passthrough`. */
    bool passthroughAvailable = false, passthrough = true;
    /** The controller in this hand is the one our models show; any other is drawn as its ray and a dot. */
    bool touchModel[2] = {false, false};
    /** Draws the headset's own model of what this hand holds; false: it has none now. */
    std::function<bool(Renderer&, int hand, const M4& vp, V3 eye)> deviceModel; std::function<bool(int hand)> hasDeviceModel; std::function<void(Renderer&, int hand, const M4& vp, V3 eye)> deviceShell;
    /** "1:1", or the size of the bed in the room in percent of the real one. */
    std::string scaleText() const;
    /** Shows how high the printer can print, as an outline over its bed; the badge's VOLUME button. */
    bool volume = true;
    /** The bed stands level. levelBed brings it back there, smoothly; the button for it is on the badge and, where `levelAt` says, at the bed. */
    bool level() const { return tiltOf(model.rot) < 0.01f; }
    void levelBed() { levelling = !level(); }
    Pose levelAt; bool levelShown = false; static constexpr float kLevelW = 0.10f, kLevelH = 0.032f;
    /** Short hints beside the hands (native/ar/hints.h says which); the badge's HINTS button asks with onHints. */
    bool hintsOn = true; std::function<void(bool)> onHints; std::string handHint[2];
    /** The app's view is edited in its window, as on a screen, instead of in the room: nothing stands there meanwhile. The
     *  badge asks with onEditInWindow; the app sets this. */
    bool inWindow = false; std::function<void(bool)> onEditInWindow;
    /** Centre of a badge button (world), for scripted tests: 0 REAL SIZE, 1 PASSTHROUGH, 2 VOLUME, 3 EDIT IN WINDOW / ROOM,
     *  4 smaller, 5 larger, 6 FLAT (while the bed is tilted), 7 HINTS. */
    V3 badgeButton(int b = 0) const;
    // ---- the app's 3D view (see the top)
    std::function<void(int action, V3 o, V3 d, float depthMm)> onViewport;   // 0 press 1 drag 2 release 3 hover 4 leave 5 cancel; model mm
    std::function<void(V3 o, V3 d)> onContextMenu;            // B / Y off the windows: the ray (model mm)
    ElemRef hostHover;                       // the app's preselection
    /** Hands on the app's objects (host scenes). `near`: the hand is at one (onNear said so), which then goes before
     *  whatever its ray points at behind it. `pinch`: trigger or pinch, pressed off the windows. */
    struct FreeHand { bool tracked = false, bare = false, pinch = false, near = false, noContext = false, noGrip = false; float stick = 0, stickX = 0; Pose aim, grip; V3 at; } freeHands[2];
    std::function<bool(int hand, V3 at)> onNear;              // world: is something of the app's there to take hold of?
    bool thingHeld[2] = {false, false};                       // set by the app: this hand holds or works on one of its things
    std::function<void(float dt)> onHands;                    // every frame, after onViewport
    int viewportHand() const { return viewHand; }             // the hand whose press onViewport reports
    bool objectHeld = false;                                  // set by the app: pinching and the stick are then the object's
    float fade = 1;                          // < 1: the model drawn see-through (the app dims it while a sketch is edited)
    /** What the app's view draws over the model, in model coordinates (mm): lines (x y z x y z r g b), dots (x y z r g b
     *  sizeDp), text labels. */
    struct Overlay { std::vector<float> lines, dots; std::vector<std::pair<V3, std::string>> labels, names, hints; } overlay;   // labels: what a hand does; names: what stands there; hints: what a hand points at
    /** The sketch being edited, drawn by the app into a texture lying on the sketch plane: corners TL TR BR BL (model mm). */
    GLuint sketchTex = 0; bool sketchVisible = false; V3 sketchCorners[4];
    /** Its text labels (constraint glyphs, dimensions, sizes while drawing, snap hints), facing the viewer at a constant
     *  angular size: point (model mm), box centre offset and size (dp, y down), cell in sketchLabelTex (premultiplied). */
    struct SketchLabel { V3 at; float cx, cy, w, h; float uv[4]; };
    std::vector<SketchLabel> sketchLabels; GLuint sketchLabelTex = 0;
    /** The build plate (see the top). Its radius (model mm) covers the model and is at least 15 cm in the room. */
    bool plate = true;
    float plateRadius() const;
    float plateGrid() const;                                 // grid spacing (mm): 1, 2, 5 x 10^n, ~8 cells to the rim
    // optional info card above the left hand
    GLuint cardTex = 0; int cardW = 0, cardH = 0;

    /** Puts the model ~0.7 m in front of the viewer, a little below eye height, about 40 cm across. */
    void placeModel(const Pose& head);
    /** A new document: the build plate stays where it is, sized for the new contents. */
    void fitScale();
    bool placed = false;                     // placeModel ran (the user has a table to keep)
    /** Puts the UI panel to the left-front of the viewer, turned towards them (with sheets: each back to its home). */
    void placePanel(const Pose& head);
    void update(const HandInput hands[2], float dt);
    void render(Renderer& r, const M4& viewProj, V3 eye);
    /** The hands, controllers and their rays. Drawn by render() unless `pointersSeparate` (the headset then draws them in a
     *  layer of their own over the UI's windows, so a finger touching a window is seen in front of it). */
    void renderPointers(Renderer& r, const M4& viewProj, V3 eye);
    /** What a hand is doing, for the line around it and for the hints: nothing near, at something it could take or press, holding or pressing it. */
    enum class Doing { Free, At, Holding };
    Doing doing(int hand) const { return hand_[hand].doing; }
    /** What it is at, the nearest first. */
    enum class At { Nothing, Window, Bar, Badge, Keys, Bed, Thing };
    At at(int hand) const { return hand_[hand].at; }
    /** The button or field of the window a hand points at or touches (its rectangle, px on the panel; w 0: none), lit by a frame. */
    struct Control { float x = 0, y = 0, w = 0, h = 0; } control[2];
    bool pointersSeparate = false;
    bool showControllers = true;
    /** The controller models (assets/models: touch-plus-left, touch-plus-right .glb). Hands are drawn from their joints (hand_shape.h). */
    bool setModel(const std::string& name, const std::vector<uint8_t>& glb);             // false in the phone preview: its "controller" is your finger at the eye
    Pose headPose{V3{0, 1.6f, 0}, Q{}, 1};   // the viewer's head (set by the session each frame): for hand rays
    /** Reads the panel image's alpha for hit testing (call when the image changed, at most a few times a second). */
    void updateMask(Renderer& r);
    /** The panel image changed: refresh its mipmapped copy (with sheets), or mark it for the compositor layers. */
    void panelChanged(Renderer& r);
    /** The headset shows the UI's sheets and popups as compositor quad layers (sharper: sampled once, at display
     *  resolution) instead of drawing them into the eye images; `uiDirty`: the image changed since the layers got it. */
    bool uiLayers = false, uiDirty = true;
    struct UiQuad { Pose pose; float w, h; float x, y, pw, ph; bool popup; };    // world centre / size (m), image rect (px)
    std::vector<UiQuad> uiQuads() const;
    /** Where the rays meet the UI (world), for cursors drawn over the layers. */
    std::vector<V3> uiCursors() const;
    /** Where a hand points at (or is about to touch) the window: which of the panel's sheets, and the pixel. */
    bool pointsAt(int hand, int* sheet, float* px, float* py) const { const Target& t = target[hand]; *sheet = t.sheet; *px = t.px; *py = t.py; return t.panel; }
    int pointerSheetIndex() const { return pointerHand >= 0 ? pointerSheet : -1; }     // the sheet a touch is held on
    Pose sheetPose(const Sheet& s) const { return compose(Pose{panel.pose.pos, panel.pose.rot, 1}, s.local); }
    Pose keyboardPose() const { return compose(Pose{panel.pose.pos, panel.pose.rot, 1}, keyboard.local); }
    /** The scene's bounds (model mm): the host's or `scene`'s. */
    bool hasScene() const;
    V3 sceneMin() const; V3 sceneMax() const;
    V3 sceneCenter() const { return (sceneMin() + sceneMax()) * 0.5f; }
    float sceneRadius() const { return len(sceneMax() - sceneMin()) * 0.5f; }

private:
    struct HandState { Doing doing = Doing::Free; At at = At::Nothing; float still = 0; int where = 0; } hand_[2];     // still: how long it has been at the same surface (where)
    void whatHandsDo(const HandInput hands[2], const bool trig[2], const bool squeeze[2], float dt);
    /** The hands and controllers with a line around them: in the scene (its depth decides what hides them), or over the windows. */
    void drawHands(Renderer& r, const M4& vp, V3 eye, bool windows); void drawRays(Renderer& r, const M4& vp, bool windows);
    void windowsDepth(Renderer& r, const M4& vp);
    GpuMesh handMesh[2]; std::vector<float> handTris[2]; unsigned handVersion[2] = {0, 0}; GLuint plainTex = 0;
    // hands: gestures, touching windows with the index finger, pinching with both hands to zoom; their meshes
    HandGestures gest[2];
    Poke poke[2]; bool levelling = false;
    bool pokeAt(V3 tip, float* depth, Pose* aim) const;
    void handInput(HandInput hands[2], float dt);
    void feel(const HandInput hands[2], int hand, float strength) { if (onHaptic && !hands[hand].hand) onHaptic(hand, strength, 0.012f); }
    GltfModel ctrlModel[2];
    BedHold bedHold; WindowHold windowHold; SteadyAim steadyAim[2]; Button gripButton[2]; V3 pinchAt[2];
    bool atBed(V3 p, bool edgeOnly = false) const;      // world. edgeOnly: not over or under its middle (controllers whose trigger also works on the objects there)
    bool bedHot = false, barHot = false;      // a hand could take it now
    bool gripPress[2] = {false, false};       // this grip is an object's press
    float menuT[2] = {0, 0}; bool menuDone[2] = {false, false};
    /** The bar over the window's top edge. */
    Pose barPose() const; float barWidth() const; bool barRay(const Pose& aim, float* t) const; bool atBar(V3 p) const;
    void drawBar(Renderer& r, const M4& vp); GLuint barTex[2] = {0, 0};
    bool offWindows[2] = {false, false};      // where the trigger was pressed
    bool seen[2] = {false, false}, stale[2] = {false, false};   // stale: it came (back) into view already pressed: no new press
    bool prevTrig[2] = {false, false}, prevSqueeze[2] = {false, false}, prevMenu[2] = {false, false};
    int pointerHand = -1, secondHand = -1;    // hands holding a touch on the panel
    float secondX = 0, secondY = 0; int secondSheet = -1;
    int hoverHand = -1; float hoverX = 0, hoverY = 0;
    float triggerT[2] = {0, 0}; V3 triggerStart[2]; bool triggerOnModel[2] = {false, false};
    bool placedEmpty = false; Pose placeHead;  // placed before the document had a shape: size it again when it gets one      // the pose to return to when true size is switched off
    V3 viewer{0, 1.6f, 0};
    bool triggerOnBadge[2] = {false, false}; int badgeHot = -1;    // the badge button pointed at, as badgeButton
    int badgeButtonAt(float u) const, badgeLeft(int b) const;
    int viewHand = -1; bool viewHover = false; bool prevStick[2] = {false, false};
    std::map<std::string, std::pair<GLuint, std::pair<int, int>>> labelTex;
    void modelRay(const Pose& aim, V3* o, V3* d) const;
    float depthMm(int hand, const Pose& aim) const;
    GLuint badgeTex = 0, levelTex[2] = {0, 0}; std::string badgeDrawn; std::map<std::string, std::pair<GLuint, std::pair<int, int>>> hintTex; void drawHints(Renderer& r, const M4& vp, V3 eye);
    Pose badgePose() const;
    struct Target { bool panel = false, badge = false, bar = false, keys = false; float ku = 0, kv = 0; float t = 1e30f; float px = 0, py = 0; int sheet = -1; bool thing = false; ElemRef elem; V3 point; };
    bool inView(const Target& t, const Pose& aim) const; static int surfaceOf(const Target& t) { return t.panel ? 1 + t.sheet : t.badge ? 100 : t.keys ? 101 : t.bar ? 102 : 0; }
    std::map<int, GLuint> plateTexs;         // plate textures by cell count
    Pose platePose() const;
    Target target[2];
    HandInput last[2];
    Target aimAt(const Pose& aim, int hand = 0) const;
    bool panelRay(const Pose& aim, float* t, float* px, float* py, bool clamp, int* sheet = nullptr) const;
    bool keysDown[2] = {}, keysOver[2] = {}; float keysU[2] = {}, keysV[2] = {};
    int pointerSheet = -1;                    // the sheet a touch started on (drags stay on its plane)
    bool badgeRay(const Pose& aim, float* t, float* u) const;
};

}  // namespace oxr
