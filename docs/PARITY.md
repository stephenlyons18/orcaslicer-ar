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
| Restore an unsaved project | panel; set aside when the headset's menu opens too, as the app is often quit from there | sim |
| Clone, copy, paste, delete, select all | panel; seen on the plate in the room | sim |
| Plates: add, remove | panel, or the small buttons beside a plate by ray; a removed plate's objects stay beside the plates | sim |
| Undo, redo | panel | sim (undo) |
| Typing text and numbers | native: a keyboard in front of the window, by ray or with the fingertips; numbers get a number pad | sim |
| Typing in web pages (setup wizard, a printer's own page) | the same keyboard | no |
| Process, filament and printer settings | panel | no |
| Arrange, orient, split, instances; the other plate buttons (lock, settings, to the front) | panel; the plate buttons by ray | no |
| Slice, G-code preview, layer slider, export | panel; the preview is drawn on the plate | no |
| Calibration prints | panel | no |
| Send to a printer, start and watch a print | missing for Bambu over the LAN (B8, B9) | |
