/* What the AR app asks of the engine (exported by liborcacore.so, implemented in Ar.cpp). Lengths are millimetres in the
 * bed's frame, Z up; matrices are column-major. Call everything here from the render thread, except where noted.
 * All of it is safe before the engine has started: nothing is drawn, hit or boxed until then. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

typedef struct OrcaArEye {
    double view[16];        /* rigid: camera from bed */
    double tan_lrud[4];     /* tangents of the frustum's left, right, up, down (left and down negative) */
    int    width, height;   /* pixels; the framebuffer to draw into is bound by the caller */
    double distance;        /* eye to the plate's centre: sets the depth range */
    double mm_per_px;       /* size of a gizmo "pixel"; the same value for the ray, or handles are hit where they are not drawn */
} OrcaArEye;

/* A GL context is current for the first time (or a new one replaced it). */
void orca_ar_gl_created(void);
/* Draws the scene over what the framebuffer holds: the caller clears its colour (transparent where the room should show,
 * a background where the headset cannot show it). first: the frame's first eye. Changes GL state freely.
 * Returns 1 while something is animating. */
int  orca_ar_draw_eye(const OrcaArEye *eye, int first);
/* The depth range it drew with (mm), for what is drawn into the same depth buffer afterwards. */
void orca_ar_depth_range(double distance, double *near_mm, double *far_mm);
// The sliced print: what the last frame drew of it (both eyes), 0: none. detail: 1 as fine as the headset's pixels, less is coarser
int  orca_ar_preview_cost(int *lines, int *triangles, int *draws);
void orca_ar_preview_detail(float detail);
int  orca_ar_preview_busy(void);      // a sliced print is being made ready to be shown

/* The outline of the build volume over the current plate, up to the printable height (at the start: shown). */
void orca_ar_show_volume(int on);

/* The hand's or controller's ray becomes the mouse: every engine command and call that takes x, y then uses
 * ORCA_AR_RAY_PX for both. */
#define ORCA_AR_RAY_PX 500.0
void orca_ar_set_ray(const double origin[3], const double dir[3], double distance, double mm_per_px);
/* What the ray hits, as Viewport::pick's JSON. Returns its length; at most cap - 1 characters are written, and a
 * result of cap or more means it was cut short. */
int  orca_ar_pick(char *json, int cap);
/* The object at this place (a hand on it), as orca_ar_pick; reach: mm around it that still count. */
int  orca_ar_touch(const double at[3], double reach, char *json, int cap);
/* What this ray would take if it were pressed now, and how far along it that is (mm); what a hand at this place would take (reach: mm
 * around it). Exact, and cheap enough for every frame and both hands. Nothing changes. box: around an object or a prime tower. */
enum { ORCA_AR_AT_NOTHING, ORCA_AR_AT_OBJECT, ORCA_AR_AT_HANDLE /* of the open tool; part: which */, ORCA_AR_AT_FACE /* to lie on */, ORCA_AR_AT_TOWER };
enum { ORCA_AR_CUT_PLANE = 100 };     /* as the part of a handle: the cut plane itself */
typedef struct OrcaArAim { int kind, obj, inst, part; double distance, box[6]; } OrcaArAim;
int  orca_ar_aim(const double origin[3], const double dir[3], double distance, double mm_per_px, OrcaArAim *out);
int  orca_ar_near(const double at[3], double reach, OrcaArAim *out);
/* Draws that as what this hand (0, 1) would take; NULL: nothing. */
void orca_ar_light(int hand, const OrcaArAim *what);
/* 1 when the ray started dragging something of the engine's: a gizmo handle, a brush stroke, the prime tower, ...
 * 2 when it is on the selection and the open tool lets objects be moved: nothing was started, move it with
 * orca_ar_preview_selection. 0: nothing there to drag. */
int  orca_ar_drag_start(void);
/* 1 when this object is selected and the open tool lets objects be moved (as 2 above, without a ray). */
int  orca_ar_movable(int obj, int inst);
void orca_ar_drag_move(void);
/* The change to commit, as Viewport::drag_end's JSON ("null": nothing). Length as in orca_ar_pick. */
int  orca_ar_drag_end(char *json, int cap);

/* The box around the selection and around the current plate; 0 when there is none. */
int  orca_ar_selection_box(double min[3], double max[3]);
int  orca_ar_plate_box(double min[3], double max[3]);
/* The selection's own size (mm) and scale (1 = as made); 0 when there is none or the engine is busy: ask again. */
int  orca_ar_selection_size(double size[3], double *scale);
/* Shows the selection moved by this world transform until the model changes (the commit arrives) or it is cleared with
 * NULL. Nothing in the model changes: commit with the command selection.transform_world. */
void orca_ar_preview_selection(const double matrix[16]);

/* The selection held in the hands, off the plate. The model always has whole objects standing on the bed, right below where
 * they are held (beside the plates: at the place they had); a see-through copy shows that. matrix: what the hands did to what
 * is seen. straighten: near upright it stands upright. Shows it, and says what to commit with selection.transform_world.
 * 0: nothing is selected. A part of an object, or anything in the Assembly view, is not whole: it may be anywhere, `commit` is
 * then the matrix itself and the height 0. */
typedef struct OrcaArLift {
    double commit[16];
    double height;      /* mm of its lowest point over the bed */
    int    changed;     /* 0: nothing to commit */
    int    whole, over; /* over: there is a plate below it */
} OrcaArLift;
int  orca_ar_lift(const double matrix[16], int straighten, OrcaArLift *out);
/* It was let go. on: it stays in the air as last shown, else it stands on the bed. now: at once; else when what
 * orca_ar_lift said to commit has arrived. It also ends when the selection changes. */
void orca_ar_float(int on, int now);
int  orca_ar_floats(int obj, int inst);

/* The open tool, for how a hand works it. */
enum { ORCA_AR_NO_TOOL, ORCA_AR_PLACING /* Move, Rotate, Scale */, ORCA_AR_BRUSH, ORCA_AR_CUT, ORCA_AR_LAYERS, ORCA_AR_OTHER_TOOL, ORCA_AR_PREVIEW /* a sliced print */, ORCA_AR_LOCKED /* nothing to edit */ };
int  orca_ar_tool(void);
/* The brush paints where its ray meets the open object between two distances (around a fingertip, or all along a ray).
 * action: 0 begin (it may start beside the object), 1 move, 2 end: one undo step. Computed in a thread of its own. */
void orca_ar_brush_stroke(int action, const double origin[3], const double dir[3], double from, double to);
/* 0 when a mode of the painting tool takes the press itself (texture displacement: marking seams, placing). */
int  orca_ar_brush_paints(void);
/* Where that ray would paint: point, surface direction, radius (0: a tool without a size). 0 nowhere, 1 there, 2 busy: as before. */
int  orca_ar_brush_at(const double origin[3], const double dir[3], double from, double to, double at[3], double normal[3], double *radius);
/* 1 when a hand at this place is at the cut plane. Then hold it: 0 take, 1 move, 2 let go, with the hand's rigid pose. */
int  orca_ar_cut_near(const double at[3], double reach);
void orca_ar_cut_hold(int action, const double hand[16]);
/* The cut plane's middle and direction, mm on the bed. 0 when the tool is not open. */
int  orca_ar_cut_plane(double at[3], double normal[3]);
int  orca_ar_cut_connectors(void);   /* how many there are while they are edited */
/* Variable layer height, on the object: 0 press, 1 move, 2 release (one undo step), 3 only show the band; z: mm above the plate, < 0 none. */
void orca_ar_layers(int action, double z);
double orca_ar_layer_height(double z);   /* mm; 0: not known now */

/* The preview: the box of the whole print, whatever is shown of it (0: nothing sliced), and its top shown layer. */
int  orca_ar_preview_box(double min[3], double max[3]);
enum { ORCA_AR_TOP_READ, ORCA_AR_TOP_PUT /* at the height *z */, ORCA_AR_TOP_STEP /* layers up or down */, ORCA_AR_TOP_TELL /* the window's slider follows */ };
/* Returns how many layers there are; layer (from 0) and z (mm over the bed): the top one after it. */
int  orca_ar_preview_top(int action, int step, int *layer, double *z);
/* What the window writes beside its 3D view, to stand in the room. Update: how many there are, -1: as before (the engine is busy). */
enum { ORCA_AR_PLATE_NAME, ORCA_AR_OBJECT_NAME, ORCA_AR_MEASURE };
int  orca_ar_labels(void);
int  orca_ar_label(int i, double at[3], char *text, int cap);   /* its kind */

/* The normal view in the app's window. on: the engine's own camera (orbit, touches in pixels) is in use again and gets this
 * size; off: it is kept, and rays take its place. Then draw it into framebuffer 0 of a surface that size, opaque.
 * draw returns 1 while something is animating. */
void orca_ar_window(int on, int width, int height);
int  orca_ar_draw_window(void);

#ifdef __cplusplus
}
#endif
