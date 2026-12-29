# Desktop OrcaSlicer's features in AR

Every feature runs the engine's own command, so its result is the desktop's. This list says how you reach it in the headset
and how that was tried.

You can edit in the **room** (the plate stands in front of you) or in the **window** (the normal 3D view, with its toolbar), and
switch at any time with the bar under the window: one model, one selection, one undo history. In the window everything works as
in the normal app: the ray or a fingertip is a finger, two hands are two fingers. The table below is about the room.

- **native**: done on the 3D plate, by hand and by controller. **panel**: through the normal screen on the floating panel.
  **ray**: the desktop's own handles in the 3D view, dragged or tapped with the ray. **missing**: cannot be done yet.
- **sim**: a scenario in `tests/sim_scenarios.py` does it on the simulated headsets. **seen**: tried by hand there.
  **no**: expected to work, not tried. Nothing has run on a real headset yet.

## 3D view

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Switch between room and window | the bar under the window, or the button in it; remembered | sim |
| Printer's bed, plate icons, build volume | native: solid, true size | sim |
| Turn, move and zoom the view | native: fist or grip holds the plate, two of them turn and (FIT VIEW) size it | sim |
| Select an object | native: tap it with the ray, or pinch at it | sim |
| Context menu | native: B / Y at an object or the plate, or thumb and middle finger; a press that rests on the empty plate, and on an object with controllers that have no such button; the menu opens on the panel | sim |
| Move | native: pinch or trigger at the object or with the ray; one undo step | sim |
| Scale, turn about the vertical | native: a second hand joins; size, percentage and angle are shown | sim |
| Move, Rotate, Scale tools: handles, exact numbers | ray at the handles; numbers typed on the panel | sim |
| Cut | native: hold the plane where it is, move and tilt it (it straightens near an axis), its height is shown; then panel: options, "Perform cut" | sim |
| Cut: connectors | ray: tap the cut face to add one, tap one to select it | sim |
| Cut: dovetail, choosing sides, cut by line | ray, panel | no |
| Support painting | native: the fingertips or the controller's tip are the brush, or its ray from afar; the outline shows exactly what is painted | sim |
| Seam, fuzzy skin, colour painting, texture displacement | the same brush | sim (ray) |
| Lay on face | ray: tap the face | sim |
| Mesh boolean | ray: tap the two parts; then panel | sim |
| Measure | ray: tap the features; the value stands in the room, and can be typed on the panel | sim |
| Assemble (by measuring) | ray, panel | no |
| Brim ears | ray: tap to add, drag to move | seen |
| Text | ray: slide it over the surface; the words on the panel | sim |
| SVG | ray, panel | sim |
| Variable layer height | native: hold the object at a height, or with the ray, and it gets finer there; the height is shown | sim |
| Simplify | panel, from the object's menu | seen (the panel) |
| Assembly view | native: stands in the room without the bed, objects are moved as on the plate; its explosion slider is in the window only | sim |
| Section view | panel; the cut is seen in the room, along your line of sight | sim |
| Plate names, object labels, measured values | native: they stand in the room and face you | sim |
| Navigator cube, zoom buttons | window only; in the room you walk around it | no |

## Everything else

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Setup wizard, choosing printers | panel | seen |
| Printer list, switching the printer | panel | sim |
| Add primitives | panel | sim |
| Import and save files (STL, 3MF, STEP, OBJ, SVG) | panel: a file window of our own, with the app's Models folder and the folders you allowed (allowing one opens the headset's own window, once) | sim |
| Import ZIP archives, AMF, configs | panel, the same window | no |
| Open with, share: a model from the browser or the headset's file window | native; after Orca's question about an unsaved project | sim (open with) |
| Restore an unsaved project | panel; set aside when the headset's menu opens too, as the app is often quit from there; also after an undo | sim |
| Clone, copy, paste, delete, select all | panel; seen on the plate in the room | sim |
| Plates: add, remove | panel, or the small buttons beside a plate by ray; a removed plate's objects stay beside the plates | sim |
| Undo, redo | panel | sim (undo) |
| Typing text and numbers | native: a keyboard in front of the window, by ray or with the fingertips; numbers get a number pad | sim |
| Typing in web pages (setup wizard, a printer's own page) | the same keyboard | no |
| Process, filament and printer settings | panel | no |
| Arrange, orient, split, instances; the other plate buttons (lock, settings, to the front) | panel; the plate buttons by ray | no |
| Slice, cancel, G-code export | panel; the progress stands over the plate | sim; the G-code compared with the desktop, see below |
| A slice of an older state of the plate | not shown, exported or sent; opening the preview slices again, as on the desktop | sim (preview, export); sending: no |
| An object over the edge of the plate | the plate is not sliced, and the window says why | sim |
| Several colours, a prime tower, a printer with two nozzles | panel, and the brush on the object | sim: sliced and exported on A1, X1 Carbon and H2D; the H2D's G-code was not compared with the desktop |
| Several plates: slice all, export each | panel; the plate by ray | sim, once by hand |
| An opened G-code file | shown on the plate; **missing:** exporting or sending it again | sim, once by hand |
| G-code preview, layer slider | native: the print stands on the plate; hold it to put its top layer there, by ray or by hand, layer by layer with the stick; the window's slider follows | sim |
| The headset's own models of its controllers, when no camera shows the real ones | native, where the headset offers them; else our Touch models, or a dot | sim |
| Calibration prints | panel | no |
| Send to a printer, start and watch a print | missing for Bambu over the LAN (B8, B9) | |

## The G-code against the desktop

`tests/desktop_compare.py` slices one project in the app and with the desktop's command line and compares every printed line.
Compared on 2026-12-29, our engine (2.5.0-dev) with desktop 2.5.5, Bambu Lab A1 0.4 mm, 0.20 mm Standard, PLA Basic, 15 % infill
unless noted; a cube, an irregular prism and a shape that needs supports:

| What | Result |
| ---- | ------ |
| Walls, brim, bridges, top surfaces, supports | the same lines |
| Bottom surfaces and solid infill | the same lines; on the cube they start at another corner, so the short joins along the wall lie on the other side |
| Sparse infill, concentric; and no sparse infill | the same lines |
| Sparse infill, grid, gyroid, Hilbert curve | joined differently along the wall; up to 0.13 % more filament |
| Order of solid infill and support lines, corner of the seam over an overhang, estimated time | differ |

What differs is code that changed between the two versions (`FillBase.cpp`, `ShortestPath.cpp`, `SeamPlacer.cpp`), as far as reading
it tells; it has not been compared with a desktop of the engine's own version. Not compared: other printers and filaments, several
colours, the prime tower, variable layer height.
