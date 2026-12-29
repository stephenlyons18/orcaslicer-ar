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
| Context menu | native: rest the ray on the empty plate, B / Y, or thumb and middle finger; the menu opens on the panel | sim (empty plate) |
| Move | native: pinch or trigger at the object or with the ray; one undo step | sim |
| Scale, turn about the vertical | native: a second hand joins; size, percentage and angle are shown | sim |
| Move, Rotate, Scale tools: handles, exact numbers | ray, panel | no |
| Cut | native: hold the plane where it is, move and tilt it (it straightens near an axis), its height is shown; then panel: options, "Perform cut" | sim |
| Cut: connectors, dovetail, choosing sides, cut by line | ray, panel | no |
| Support painting | native: the fingertips or the controller's tip are the brush, or its ray from afar; the outline shows exactly what is painted | sim |
| Seam, fuzzy skin and colour painting | the same brush | no |
| Lay on face, Mesh boolean, Measure, Assemble, Brim ears | ray, panel | no |
| Text, SVG, texture displacement, variable layer height, simplify | ray, panel | no |
| Assembly view | panel, ray | no |
| Plate and object labels, measured values | window only | no |
| Navigator cube, zoom buttons | window only; in the room you walk around it | no |
| Section view | panel | no |

## Everything else

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Setup wizard, choosing printers | panel | seen |
| Printer list, switching the printer | panel | sim |
| Add primitives | panel | sim |
| Import and save files (STL, 3MF, STEP, OBJ, SVG) | panel; opens the headset's own file window | no |
| Undo, redo | panel | sim (undo) |
| Process, filament and printer settings; typing text and numbers | panel | no |
| Arrange, orient, split, instances, plates | panel | no |
| Slice, G-code preview, layer slider, export | panel; the preview is drawn on the plate | no |
| Calibration prints | panel | no |
| Send to a printer, start and watch a print | missing for Bambu over the LAN (B8, B9) | |
