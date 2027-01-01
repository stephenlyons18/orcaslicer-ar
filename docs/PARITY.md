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
| Turn, move and zoom the view | native: a fist or grip closed at the bed carries it, two of them also turn and size it; real size, smaller and larger with buttons under the window | sim |
| Select an object | native: tap it with the ray, or pinch at it | sim |
| Context menu | native: B / Y at an object or the plate, or thumb and middle finger; a press that rests on the empty plate, and on an object with controllers that have no such button; the menu opens on the panel | sim |
| The 3D toolbar: every button of it, undo, redo and the open tool's options | native: stands at the bed's front edge, by fingertip or ray; the same buttons as in the window | sim |
| Move | native: pinch or trigger at the object or with the ray; one undo step | sim |
| Scale, turn about the vertical | native: a second hand joins, or the thumbstick of the hand that holds it; size, percentage and angle are shown | sim (thumbstick: host tests) |
| Rotate in every direction | native: pick the object up and turn the wrist, or both hands; near upright it straightens; it stands on the bed again as after the desktop's Rotate | sim |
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
| Import ZIP archives, AMF, configs | panel, the same window | sim: a process preset; ZIP and AMF no |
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
| An opened G-code file | shown on the plate, exported again as it is; **missing:** sending it to a printer | sim |
| G-code preview, layer slider | native: the print stands on the plate; hold it to put its top layer there, by ray or by hand, layer by layer with the stick; the window's slider follows | sim |
| The headset's own models of its controllers, when no camera shows the real ones | native, where the headset offers them; else our Touch models, or a dot | sim |
| Calibration prints | panel | sim: the temperature tower, up to the temperatures in the G-code; the others no |
| Bambu printer in the local network: find it, connect, watch it (state, stage, layer, time left, temperatures, fans, humidity, spools) | panel, the Device tab, laid out as on the desktop | sim, with a simulated printer |
| Its camera: pictures (P1 and A1 series) | panel | sim, with a simulated printer |
| Its camera: video (X1, P2S and H2 series), with "LAN Only Liveview" on at the printer | panel: H.264 over the encrypted RTSP stream; the printer's report says which kind it has, and the tab says why there is no picture | sim, with a simulated printer |
| Its controls: light, fans, nozzle and bed temperature, print speed, axes and homing, extruder, AMS load and unload | panel; what heats or moves asks first, and is refused while it prints or is paused; **missing:** nozzle, axes and filament of printers with two nozzles | sim, with a simulated printer |
| What lies in a slot of the AMS or on the spool holder: filament and colour | panel: "Edit" beside the slots, with Orca's list and its warnings; the nozzle temperatures come from the filament, as on the desktop; a spool with a tag is the printer's own to read; **missing:** the choice of a flow dynamics profile | host tests of every message against a simulated printer; the screen not run yet; **never sent to a real printer** |
| Printer parts | panel, shown only: the desktop does not set the nozzle either; "Refresh" on the H2D | the same |
| Print and safety options | panel: those the desktop shows for this model and firmware; safety options need a P2S or X2D, whose serial numbers the app does not recognize yet | the same |
| Storage | panel: only whether it is there and works; **not possible:** listing, playing and deleting its files, time-lapses included, which the desktop does through Bambu's closed network plug-in | the same |
| Firmware | panel: the versions, and a newer one if the printer names it; updates are made on the printer | the same |
| The printer's warnings (HMS) and its error, in words | panel: OrcaSlicer's own texts; for the P1, A1 and X1 series, which it has no file for, only what all other series agree on; a button opens Bambu's page for the code. The app asks no server by itself | sim, with a simulated printer |
| Send the sliced plate to it | panel: "Send" in the menu of the export button | sim, with a simulated printer |
| Start it, with the spool for each filament; pause, go on, stop | panel: "Print" in the same menu; a start needs a confirmation naming printer, plate and filaments; on an H2D or H2D Pro each filament comes from what leads to its nozzle; **refused, start it on their screen:** printers with a nozzle rack (H2C) or a Filament Track Switch, two kinds of flow in one nozzle | sim, with a simulated printer; two nozzles: host tests only, **never sent to a real printer**. The desktop's final message is written by Bambu's closed plug-in: the two lists are built as Orca builds them, but the name `ams_mapping2` in the message comes from other public clients, and Orca's `ams_mapping_info` and `nozzles_info` are left out because no source shows them there |
| Skip objects during a print | panel: "Skip objects" on the Device tab, chosen in the plate's picture or the list, read from the printed file on the printer; asks with the printer's and the objects' names; the last object cannot be skipped | sim, with a simulated printer |
| Other printers (OctoPrint, Klipper and so on) | panel | no |

## Smaller features, from the desktop's menus and screens

Found by reading the desktop's and the app's source side by side (2026-12-29, B14). **no** here means: the app has the button and the
engine's command, nobody has pressed it. A real keyboard's shortcuts work as on the desktop (sim: Delete, Ctrl+Z, Esc).

### Objects and plates

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Handy models (Benchy, Orca Cube, ...) | panel, from the plate's menu | no |
| Add a part, negative part, modifier, support blocker or enforcer, precise seam; change a part's type | panel, from the object's menu | no |
| Height range modifier | panel | no |
| Mirror, centre, drop, auto drop, align and distribute, printable or not | panel, from the object's menu | no |
| Assemble objects into one, split off an instance, fill the bed with instances | panel, from the object's menu | no |
| Fix model, subdivide the mesh, convert inches and metres, invalidate cut info | panel, from the object's menu | no |
| Reload from disk, replace the 3D file, replace all from a folder | panel | no |
| Scale to the build volume | panel, only in Open Speed Dial | no |
| Settings of one object, part or height range; copy and paste them; the parameter table | panel | no |
| Object list: parts, instances, filament, printable | panel | no |
| Select several objects | panel: "Select multiple objects" in the toolbar, then tap them; "Deselect" beside it takes them out | no |
| Cut to the clipboard, delete all, deselect all | panel | no |
| Duplicate a plate; its name, bed type, print order, spiral vase and filament order | panel | no |
| Tools of the brushes: circle, sphere, triangle, height range, fill, gap fill, on overhangs only, erase all | panel; the scenarios use only the tool that is set at the start | no |
| Rename an object or a part | panel, from its menu | sim (an object) |
| Options of arrange (distance, rotation, several materials, Y axis) | panel: the arrange button opens them, at the bed too. Orient has none on the desktop either | sim |
| Select the objects of a plate, or of all plates | panel, from the plate's menu | no |
| Rectangle selection | native: "Select multiple objects" on, then a pull over the empty bed or, in the window's 3D view, a drag beside the objects draws a frame, by hand or controller; "Deselect" there: it takes out. With a real keyboard Shift + drag in the window, as on the desktop | sim |
| Search in the object list: plates, objects, parts | panel | sim |
| The plate's menu: delete, fix, reload, arrange or orient everything on it, delete the plate | panel; at the bed: a press that rests on the empty plate | sim: select, arrange and delete all; the other entries no |

### View and preview

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Overhangs, outline, wireframe, X-ray, realistic view, axes, grid lines, labels, centre of mass, focus mode | panel, the view's menu; which of them show in the room is not known | no |
| Perspective or orthogonal, auto perspective | panel, for the window only; the room is always seen as it is | no |
| Size, volume, triangles and errors of the selected object | panel | no |
| Colours of the preview: line type, filament, speed, acceleration, jerk, height, width, flow, layer time, fan, temperature, pressure advance | panel | no |
| Legend: times, filament used, hide a line type, travel, seams; normal or silent mode | panel | no |
| Moves within a layer, one layer only, go to a layer, G-code window, tool position | panel | no |
| Pause, filament change or own G-code at a layer | panel: a press that rests on the layer slider; the plate is sliced again | no |
| Export the toolpaths as OBJ | panel | no |
| Statistics of all plates | panel: a button in the legend once two plates are sliced | sim |

### Settings and filaments

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Save, delete and reset presets, search in them, simple / advanced / expert | panel | sim: a process preset changed, taken back, saved, chosen, deleted; search and the modes no |
| G-code editor with placeholders, own bed shape, IDEX / IQEX modes | panel | no |
| Create a printer | panel | no |
| Filaments of the project: add, remove, merge, colour, split a colour | panel | sim: add, choose, remove; merge and colours no |
| Mixed filaments | panel | no |
| Flushing volumes, purge mode | panel | no |
| Colours of a textured model when it is imported | panel | no |
| Preferences, language | panel; what belongs to a mouse, a window or the desktop's system is left out | no |
| Create a filament of your own | panel: the wizard's "Create New" opens the desktop's dialog: vendor, type, serial, from another filament or from a preset for each printer | sim |
| Your own filaments: list, edit, delete | panel: the wizard's "Custom Filaments"; the pen of one opens the desktop's dialog: its presets by printer, add one for another printer, edit one (the filament settings open, and the dialog comes back), delete one or the whole filament after the desktop's question | sim |
| Compare presets | panel: ticked differences go from the left preset into the right one; a value for several nozzles goes as a whole | sim (a process preset) |
| Which nozzle prints which filament (filament grouping) | panel, on Bambu printers with two nozzles: the slicer chooses, or by hand | sim |
| Take over the filaments of the printer's AMS | panel: matched one by one to the spools of their type, or the list replaced; with their type or only the colours; unused spools join, same ones are merged. No undo, as on the desktop | sim, with a simulated printer |

### Files, accounts and help

| Feature | In AR | Tested |
| ------- | ----- | ------ |
| Recent projects (the Home screen) | panel | no |
| Export: STL and DRC, one file or several, generic 3MF, sliced file, preset bundle | panel | no |
| Project page: description, pictures, attachments | panel | no |
| Publish a 3MF | panel | no |
| OrcaCloud login, preset sync, preset bundles | panel | no |
| Plug-ins | panel | no |
| Print hosts (OctoPrint, Klipper and the like): connection, test, upload, the printer's own page | panel | no |
| Speed Dial, tip of the day, network test, troubleshooting, 3D benchmark, configuration folder, about | panel | no |
| Keyboard shortcuts with a real keyboard | as on the desktop | sim: Delete, Ctrl+Z, Esc |
| Check for updates | panel, by hand only: it looks for the phone app this one is built from | no |
| Design tab (the experimental CAD) | **missing**; its switch is not shown in the Preferences | |
| Bambu Cloud, the model mall, the Multi-device and Calibration tabs | **missing:** they need Bambu's network plug-in, which Android does not have | |
| 3D mouse, several windows | **missing**; the hands and the room take their place | |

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
