// The engine's side of OrcaSlicer AR (orca_ar.h). tools/build.sh copies both files into the engine's mobile/core/src.
#include "orca_ar.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

#include <GLES3/gl3.h>

#include "Core.hpp"
#include "Gizmos.hpp"
#include "Plater.hpp"
#include "Viewport.hpp"

using namespace orca;
using namespace Slic3r;

#define AR_API extern "C" __attribute__((visibility("default")))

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
    if (Viewport::get().preview()) return false;
    const std::string tool = Gizmos::get().active();
    return tool.empty() || tool == "move" || tool == "rotate" || tool == "scale";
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

AR_API void orca_ar_show_volume(int on) { Viewport::get().show_volume(on != 0); }

AR_API void orca_ar_set_ray(const double origin[3], const double dir[3], double distance, double mm_per_px)
{
    const Vec3d o(origin[0], origin[1], origin[2]), f = Vec3d(dir[0], dir[1], dir[2]).normalized();
    if (!started() || !f.allFinite() || f.squaredNorm() < 0.5 || !o.allFinite()) return;
    const Vec3d up = std::abs(f.z()) > 0.99 ? Vec3d(0, 1, 0) : Vec3d(0, 0, 1);
    const Vec3d s = f.cross(up).normalized(), u = s.cross(f);
    Camera c;
    c.width = c.height = int(2 * ORCA_AR_RAY_PX);   // the ray is the middle of a small square image
    c.xr_view.block<1, 3>(0, 0) = s.transpose();
    c.xr_view.block<1, 3>(1, 0) = u.transpose();
    c.xr_view.block<1, 3>(2, 0) = -f.transpose();
    c.xr_view(0, 3) = -s.dot(o); c.xr_view(1, 3) = -u.dot(o); c.xr_view(2, 3) = f.dot(o);
    set_pixel_size(c, distance, mm_per_px);
    const double t = std::tan(c.fov * M_PI / 360);
    c.xr_tan = Eigen::Vector4d(-t, t, t, -t);
    c.target = o + c.distance * f;
    Viewport::get().set_camera(c);                  // the view's own camera is not used for drawing in AR
}

AR_API int  orca_ar_pick(char *json, int cap) { return copy_out(started() ? Viewport::get().pick(ORCA_AR_RAY_PX, ORCA_AR_RAY_PX) : nlohmann::json(), json, cap); }
AR_API int  orca_ar_drag_start(void)
{
    if (!started() || Viewport::get().preview() || !Viewport::get().drag_start(ORCA_AR_RAY_PX, ORCA_AR_RAY_PX)) return 0;
    if (!Viewport::get().dragging_selection()) return 1;
    Viewport::get().drag_end();                     // not moved yet: nothing to commit
    return may_move() ? 2 : 0;
}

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
