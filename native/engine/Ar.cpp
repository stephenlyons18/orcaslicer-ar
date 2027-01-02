// The engine's side of OrcaSlicer AR (orca_ar.h). tools/build.sh copies both files into the engine's mobile/core/src.
#include "orca_ar.h"

#include <algorithm>
#include <atomic>
#include <android/log.h>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include <GLES3/gl3.h>

#include "Core.hpp"
#include "Gizmos.hpp"
#include "LayersEditing.hpp"
#include "Painter.hpp"
#include "Plater.hpp"
#include "Preview.hpp"
#include "Viewport.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/Model.hpp"

using namespace orca;
using namespace Slic3r;

#define AR_API extern "C" __attribute__((visibility("default")))

namespace orca { int texture_disp_mouse(int action, double px, double py); }   // TextureDisp.cpp; -2: does it take the press

namespace {

// The headset draws from its first moment, while the engine loads its profiles on another thread (seconds; much longer on
// the first run). Core::init holds the engine's lock throughout, so a free lock and a preset bundle mean it is done.
bool started()
{
    static std::atomic<bool> yes{false};
    if (yes) return true;
    std::unique_lock<std::recursive_mutex> lock(Core::get().mutex, std::try_to_lock);
    if (lock.owns_lock() && Core::get().preset_bundle) yes = true;
    return yes;
}

Camera        window_camera;                                       // of the normal view, while the room is edited
bool          window_on = false, window_fresh = true;
int           window_w = 1, window_h = 1;
BoundingBoxf3 window_plate;                                        // the plate that camera was made for

std::atomic<bool> gl_new{false};   // a GL context the engine has not been told of yet

// Gizmos::inv_zoom reads distance, fov and height: give it the asked size of a pixel
void set_pixel_size(Camera &c, double distance, double mm_per_px)
{
    c.xr       = true;
    c.ortho    = false;
    c.distance = std::max(1.0, distance);
    c.fov      = 2 * std::atan(mm_per_px * c.height / (2 * c.distance)) * 180 / M_PI;
}

int copy_out(const nlohmann::json &j, char *out, int cap)
{
    const std::string s = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    if (out && cap > 0) {
        const size_t n = std::min(s.size(), size_t(cap - 1));
        std::memcpy(out, s.data(), n);
        out[n] = 0;
    }
    return int(s.size());
}

int box_out(const BoundingBoxf3 &b, double *min, double *max)
{
    if (!b.defined) return 0;
    for (int i = 0; i < 3; ++i) { min[i] = b.min[i]; max[i] = b.max[i]; }
    return 1;
}

// objects are moved by hand on Prepare, with no tool open or one that is about placing them; elsewhere a drag is the tool's
bool may_move()
{
    const int t = orca_ar_tool();
    return t == ORCA_AR_NO_TOOL || t == ORCA_AR_PLACING;
}

// strokes are computed here, not between two frames of the headset: on a large model one takes longer than a frame
struct Strokes
{
    struct Job { int action; Painter::Ray ray; bool layers{false}; float z{0}; };   // a brush stroke, or a layer height edit
    std::mutex              m;
    std::condition_variable more;
    std::deque<Job>         jobs;
    bool                    running{false};

    void add(const Job &j)
    {
        std::lock_guard<std::mutex> l(m);
        if (j.action == 1 && !jobs.empty() && jobs.back().action == 1 && jobs.back().layers == j.layers) jobs.back() = j;   // it is behind: the newest place, the way there is painted too
        else jobs.push_back(j);
        if (!running) { running = true; std::thread([this] { run(); }).detach(); }
        more.notify_one();
    }
    void run()
    {
        std::unique_lock<std::mutex> l(m);
        for (;;) {
            more.wait(l, [this] { return !jobs.empty(); });
            const Job j = jobs.front();
            jobs.pop_front();
            l.unlock();
            try {
                if (j.layers) LayersEditing::get().point(j.action, j.z);
                else Painter::get().ray_stroke(j.action, j.ray);
                if (!j.layers && j.action == 2) __android_log_print(ANDROID_LOG_INFO, "orca-ar", "painted %.1f mm2 in all", Painter::get().painted_area());
            } catch (const std::exception &e) { __android_log_print(ANDROID_LOG_ERROR, "orca-ar", "painting: %s", e.what()); }
            l.lock();
        }
    }
};
Strokes &strokes() { static Strokes *s = new Strokes; return *s; }   // never destroyed: its thread may still wait at exit

bool make_ray(const double o[3], const double d[3], double from, double to, Painter::Ray &r)
{
    r = {Vec3d(o[0], o[1], o[2]), Vec3d(d[0], d[1], d[2]).normalized(), from, to};
    return r.o.allFinite() && r.d.allFinite() && r.d.squaredNorm() > 0.5;
}

} // namespace

AR_API void orca_ar_gl_created(void) { gl_new = true; }

AR_API int orca_ar_draw_eye(const OrcaArEye *e, int first)
{
    if (!started()) return 0;
    if (gl_new.exchange(false)) Viewport::get().gl_created();
    Camera c;
    c.width   = std::max(1, e->width);
    c.height  = std::max(1, e->height);
    c.xr_view = Eigen::Map<const Eigen::Matrix4d>(e->view);
    c.xr_tan  = Eigen::Map<const Eigen::Vector4d>(e->tan_lrud);
    set_pixel_size(c, e->distance, e->mm_per_px);
    c.target = c.eye() + c.distance * -c.xr_view.block<1, 3>(2, 0).transpose();
    return Viewport::get().draw_eye(c, first != 0);
}

AR_API int orca_ar_preview_cost(int *lines, int *triangles, int *draws)
{
    if (!started() || !Viewport::get().preview() || !Preview::get().has_data()) return 0;
    const PrintView::Cost c = PrintView::cost();
    *lines = c.lines; *triangles = c.triangles; *draws = c.draws;
    return 1;
}
AR_API void orca_ar_preview_detail(float detail) { PrintView::set_detail(detail); }
AR_API int orca_ar_preview_busy(void) { return started() && Viewport::get().preview() && Preview::get().busy(); }

AR_API void orca_ar_show_volume(int on) { Viewport::get().show_volume(on != 0); }

static bool ray_camera(const double origin[3], const double dir[3], double distance, double mm_per_px, Camera &c)
{
    const Vec3d o(origin[0], origin[1], origin[2]), f = Vec3d(dir[0], dir[1], dir[2]).normalized();
    if (!started() || !f.allFinite() || f.squaredNorm() < 0.5 || !o.allFinite()) return false;
    const Vec3d up = std::abs(f.z()) > 0.99 ? Vec3d(0, 1, 0) : Vec3d(0, 0, 1);
    const Vec3d s = f.cross(up).normalized(), u = s.cross(f);
    c.width = c.height = int(2 * ORCA_AR_RAY_PX);   // the ray is the middle of a small square image
    c.xr_view.block<1, 3>(0, 0) = s.transpose();
    c.xr_view.block<1, 3>(1, 0) = u.transpose();
    c.xr_view.block<1, 3>(2, 0) = -f.transpose();
    c.xr_view(0, 3) = -s.dot(o); c.xr_view(1, 3) = -u.dot(o); c.xr_view(2, 3) = f.dot(o);
    set_pixel_size(c, distance, mm_per_px);
    const double t = std::tan(c.fov * M_PI / 360);
    c.xr_tan = Eigen::Vector4d(-t, t, t, -t);
    c.target = o + c.distance * f;
    return true;
}

AR_API void orca_ar_set_ray(const double origin[3], const double dir[3], double distance, double mm_per_px)
{
    Camera c;
    if (ray_camera(origin, dir, distance, mm_per_px, c)) Viewport::get().set_camera(c);   // the view's own camera is not used for drawing in AR
}

static int aim_out(const Viewport::Aim &a, OrcaArAim *out)
{
    *out = {int(a.kind), a.obj, a.inst, a.part, a.t, {}};
    box_out(a.box, out->box, out->box + 3);
    return out->kind;
}
AR_API int orca_ar_aim(const double origin[3], const double dir[3], double distance, double mm_per_px, OrcaArAim *out)
{
    Camera c;
    *out = {};
    return ray_camera(origin, dir, distance, mm_per_px, c) ? aim_out(Viewport::get().aim(c, ORCA_AR_RAY_PX, ORCA_AR_RAY_PX), out) : 0;
}
AR_API int orca_ar_near(const double at[3], double reach, OrcaArAim *out)
{
    *out = {};
    return started() ? aim_out(Viewport::get().near(Vec3d(at[0], at[1], at[2]), reach), out) : 0;
}
AR_API void orca_ar_light(int hand, const OrcaArAim *what)
{
    if (!started()) return;
    Viewport::Aim a;
    if (what) { a.kind = Viewport::Aim::Kind(what->kind); a.obj = what->obj; a.inst = what->inst; a.part = what->part; }
    Viewport::get().light(hand, a);
}
AR_API void orca_ar_depth_range(double distance, double *near_mm, double *far_mm) { Viewport::depth_range(std::max(1.0, distance), *near_mm, *far_mm); }

AR_API int  orca_ar_pick(char *json, int cap) { return copy_out(started() ? Viewport::get().pick(ORCA_AR_RAY_PX, ORCA_AR_RAY_PX) : nlohmann::json(), json, cap); }
AR_API int  orca_ar_drag_start(void)
{
    if (!started() || Viewport::get().preview() || !Viewport::get().drag_start(ORCA_AR_RAY_PX, ORCA_AR_RAY_PX)) return 0;
    if (!Viewport::get().dragging_selection()) return 1;
    Viewport::get().drag_end();                     // not moved yet: nothing to commit
    return may_move() ? 2 : 0;
}

/** selection.rectangle {min:[x,y], max:[x,y], remove} (mm on the bed): adds the objects it touches, as the desktop's Shift + drag does, or takes them out.
 *  There the rectangle is on the screen; here it lies on the bed, so an object counts by its outline seen from above. */
static nlohmann::json select_rectangle(const nlohmann::json &a)
{
    Plater &p = Plater::get();
    const double x0 = a["min"][0], y0 = a["min"][1], x1 = a["max"][0], y1 = a["max"][1];
    const Polygons frame{Polygon({Point::new_scale(x0, y0), Point::new_scale(x1, y0), Point::new_scale(x1, y1), Point::new_scale(x0, y1)})};
    const bool remove = a.value("remove", false);
    nlohmann::json items = nlohmann::json::array();
    for (int o = 0; o < int(p.model().objects.size()); ++o) {
        const ModelObject *mo = p.model().objects[o];
        if (!remove && p.selection.count({o, -1, -1})) continue;
        for (const ModelInstance *mi : mo->instances)
            if (!intersection(Polygons{mo->convex_hull_2d(p.shown_instance_matrix(*mi))}, frame).empty()) { items.push_back({{"obj", o}, {"inst", -1}, {"vol", -1}}); break; }
    }
    return Core::get().call("selection.set", {{"items", items}, {"add", !remove}, {"remove", remove}});
}
static Commands reg({{"selection.rectangle", select_rectangle}});

AR_API int orca_ar_touch(const double at[3], double reach, char *json, int cap)
{
    return copy_out(started() && !Viewport::get().preview() ? Viewport::get().touch(Vec3d(at[0], at[1], at[2]), reach) : nlohmann::json(), json, cap);
}

AR_API int orca_ar_movable(int obj, int inst) { return started() && may_move() && Viewport::get().selected(obj, inst); }

AR_API int orca_ar_selection_size(double size[3], double *scale)
{
    if (!started()) return 0;
    std::unique_lock<std::recursive_mutex> lock(Core::get().mutex, std::try_to_lock);
    if (!lock.owns_lock()) return 0;
    try {
        const nlohmann::json i = Core::get().call("gizmo.info", {{"coords", "local"}});
        if (!i.contains("size")) return 0;
        for (int k = 0; k < 3; ++k) size[k] = i["size"][k].get<double>();
        *scale = i["scale"][0].get<double>() / 100;
        return 1;
    } catch (const std::exception &) { return 0; }
}
AR_API void orca_ar_drag_move(void) { if (started()) Viewport::get().drag_move(ORCA_AR_RAY_PX, ORCA_AR_RAY_PX); }
AR_API int  orca_ar_drag_end(char *json, int cap) { return copy_out(started() ? Viewport::get().drag_end() : nlohmann::json(), json, cap); }

AR_API int orca_ar_selection_box(double min[3], double max[3]) { return started() ? box_out(Viewport::get().selection_box(), min, max) : 0; }

AR_API int orca_ar_plate_box(double min[3], double max[3])
{
    if (!started()) return 0;
    std::unique_lock<std::recursive_mutex> lock(Core::get().mutex, std::try_to_lock);   // never wait for a slice here
    if (!lock.owns_lock()) return 0;
    Plater &p = Plater::get();
    if (p.current_plate < 0 || size_t(p.current_plate) >= p.plates.size()) return 0;
    return box_out(p.plate_box(p.current_plate), min, max);
}

AR_API int orca_ar_tool(void)
{
    if (!started()) return ORCA_AR_LOCKED;
    if (Viewport::get().preview()) return Preview::get().has_data() ? ORCA_AR_PREVIEW : ORCA_AR_LOCKED;
    if (Painter::get().active()) return ORCA_AR_BRUSH;
    const std::string t = Gizmos::get().tool();
    if (t.empty()) return ORCA_AR_NO_TOOL;
    if (t == "Move" || t == "Rotate" || t == "Scale") return ORCA_AR_PLACING;
    return t == "Cut" ? ORCA_AR_CUT : t == "Variable layer height" ? ORCA_AR_LAYERS : ORCA_AR_OTHER_TOOL;
}

AR_API int orca_ar_brush_paints(void)
{
    return started() && !(Painter::get().kind() == "texture" && texture_disp_mouse(-2, ORCA_AR_RAY_PX, ORCA_AR_RAY_PX) >= 0);
}

AR_API void orca_ar_brush_stroke(int action, const double origin[3], const double dir[3], double from, double to)
{
    Painter::Ray r;
    if (!started()) return;
    if (action == 2) strokes().add({2, {}});
    else if (make_ray(origin, dir, from, to, r)) strokes().add({action, r});
}

AR_API int orca_ar_brush_at(const double origin[3], const double dir[3], double from, double to, double at[3], double normal[3], double *radius)
{
    Painter::Ray r;
    Vec3d p, n;
    if (!started() || !make_ray(origin, dir, from, to, r)) return 0;
    const int found = Painter::get().ray_brush(r, p, n, *radius);
    if (found == 1) for (int i = 0; i < 3; ++i) { at[i] = p[i]; normal[i] = n[i]; }
    return found;
}

AR_API void orca_ar_layers(int action, double z)
{
    if (!started() || !std::isfinite(z)) return;
    if (action == 3) LayersEditing::get().point(3, float(z));   // only a number and a redraw
    else strokes().add({action, {}, true, float(z)});
}
AR_API int orca_ar_preview_box(double min[3], double max[3])
{
    BoundingBoxf3 b;
    return started() && Viewport::get().preview() && Preview::get().print_box(b) ? box_out(b, min, max) : 0;
}
AR_API int orca_ar_preview_top(int action, int step, int *layer, double *z)
{
    if (!started() || !Viewport::get().preview()) return 0;
    Preview &p = Preview::get();
    if (action == ORCA_AR_TOP_PUT && std::isfinite(*z)) p.put_top(*z);
    else if (action == ORCA_AR_TOP_STEP) p.step_top(step);
    else if (action == ORCA_AR_TOP_TELL) p.notify_room();
    const Preview::Top t = p.top();
    *layer = t.layer; *z = t.z;
    return t.count;
}

AR_API double orca_ar_layer_height(double z) { return started() ? LayersEditing::get().height_at(float(z)) : 0; }

struct Label { int kind; double at[3]; std::string text; };
std::vector<Label> &labels() { static std::vector<Label> l; return l; }   // the render thread's

AR_API int orca_ar_labels(void)
{
    if (!started()) return -1;
    const nlohmann::json o = Viewport::get().overlay();
    if (!o.is_object()) return -1;
    std::vector<Label> &all = labels();
    all.clear();
    auto add = [&](int kind, const nlohmann::json &j, const char *text) {
        const auto p = j.find("pos");
        if (p == j.end() || p->size() != 3 || j.value(text, std::string()).empty()) return;
        all.push_back({kind, {(*p)[0].get<double>(), (*p)[1].get<double>(), (*p)[2].get<double>()}, j.value(text, std::string())});
    };
    for (const auto &j : o["plates"]) add(ORCA_AR_PLATE_NAME, j, "name_text");
    if (!Viewport::get().preview()) for (const auto &j : o["labels"]) add(ORCA_AR_OBJECT_NAME, j, "text");
    for (const auto &j : o["measure"]) add(ORCA_AR_MEASURE, j, "text");
    return int(all.size());
}
AR_API int orca_ar_label(int i, double at[3], char *text, int cap)
{
    if (i < 0 || i >= int(labels().size()) || cap <= 0) return -1;
    const Label &l = labels()[i];
    for (int k = 0; k < 3; ++k) at[k] = l.at[k];
    std::snprintf(text, size_t(cap), "%s", l.text.c_str());
    return l.kind;
}

AR_API int orca_ar_cut_near(const double at[3], double reach) { return started() && !Viewport::get().preview() && Gizmos::get().cut_near(Vec3d(at[0], at[1], at[2]), reach); }

AR_API int orca_ar_cut_plane(double at[3], double normal[3])
{
    if (!started()) return 0;
    const Gizmos::CutPlane c = Gizmos::get().cut_plane();
    if (!c.valid || Gizmos::get().active() != "cut") return 0;
    const Vec3d n = c.rotation.linear().col(2);
    for (int i = 0; i < 3; ++i) { at[i] = c.center[i]; normal[i] = n[i]; }
    return 1;
}

AR_API int orca_ar_cut_connectors(void)
{
    if (!started()) return 0;
    const Gizmos::CutEdit e = Gizmos::get().cut_edit();
    return e.editing ? int(e.connectors.size()) : 0;
}

AR_API void orca_ar_cut_hold(int action, const double hand[16])
{
    Transform3d t = Transform3d::Identity();
    if (hand) t.matrix() = Eigen::Map<const Eigen::Matrix4d>(hand);
    if (started() && t.matrix().allFinite()) Gizmos::get().cut_hold(action, t);
}

AR_API void orca_ar_window(int on, int width, int height)
{
    if (!started()) return;
    Viewport &v = Viewport::get();
    if (!on) {
        if (window_on) window_camera = v.camera();
        window_on = false;
        return;
    }
    if (!window_on) v.set_camera(window_camera);
    window_on = true;
    v.resize(window_w = std::max(1, width), window_h = std::max(1, height));
    double a[3], b[3];
    if (!orca_ar_plate_box(a, b)) return;
    const BoundingBoxf3 plate(Vec3d(a[0], a[1], a[2]), Vec3d(b[0], b[1], b[2]));
    if (window_fresh || (plate.min - window_plate.min).norm() + (plate.max - window_plate.max).norm() > 1.) v.zoom_to("plate");
    window_fresh = false;
    window_plate = plate;
}

AR_API int orca_ar_draw_window(void)
{
    if (!started() || !window_on) return 0;
    if (gl_new.exchange(false)) Viewport::get().gl_created();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, window_w, window_h);
    return Viewport::get().draw();
}

AR_API void orca_ar_preview_selection(const double matrix[16])
{
    if (!started()) return;
    if (!matrix) { Viewport::get().preview_selection(nullptr); return; }
    Transform3d t;
    t.matrix() = Eigen::Map<const Eigen::Matrix4d>(matrix);
    if (t.matrix().allFinite()) Viewport::get().preview_selection(&t);
}

AR_API int orca_ar_lift(const double matrix[16], int straighten, OrcaArLift *out)
{
    if (!started() || !matrix) return 0;
    Transform3d t;
    t.matrix() = Eigen::Map<const Eigen::Matrix4d>(matrix);
    Viewport::Lift l;
    if (!t.matrix().allFinite() || !Viewport::get().lift_selection(t, straighten != 0, l)) return 0;
    Eigen::Map<Eigen::Matrix4d>(out->commit) = l.commit.matrix();
    out->height = l.height; out->changed = l.changed; out->whole = l.whole; out->over = l.over;
    return 1;
}
AR_API void orca_ar_float(int on, int now) { if (started()) Viewport::get().float_selection(on != 0, now != 0); }
AR_API int  orca_ar_floats(int obj, int inst) { return started() && Viewport::get().floats(obj, inst); }
