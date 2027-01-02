# OrcaSlicer AR

OrcaSlicer for XR headsets: the build plate stands in your room, and you move, scale, cut, paint, slice and print with
your hands or the controllers. On a standalone headset, no PC is needed.

> **Early development. It is tested on simulated headsets. A first try on a real one (Quest 3S) led to a rework, which has not been tried on a headset yet.** Unofficial; not affiliated with the OrcaSlicer team.

## Headsets

Meta Quest comes first; the app is built on OpenXR for any capable headset. The test device is a Quest 3S.

| Headset | State |
| ------- | ----- |
| Meta Quest 3S | test device; first tried on 2026-12-31, changes since then only on the simulated headset |
| Other Quests, Steam Frame, Pico, Android XR (the same APK) | expected to work; untested |
| PC VR through SteamVR, including a Steam Machine with a headset | begun: the room works on Linux in a simulated headset, no window yet ([docs/PC.md](docs/PC.md)); SteamVR expected, untested |

## Status

| Part | State |
| ---- | ----- |
| Build toolchain (WSL / Linux) | works, from an empty machine to an APK |
| Engine side: per-eye drawing, hand rays, live preview (`patches/`, `native/engine/`) | works on the simulated headset |
| Holding the bed and the window: the bed moves only while a hand or controller holds it at the bed, the window only by the bar on top of it; real size (1:1) and larger or smaller with one press | works on the simulated headset; reworked after the first use on a Quest 3S |
| Objects in your hands: pinch one to move it, a second hand scales and turns it, by hand, controller or ray | works on the simulated headset |
| Headset differences: 15 controller profiles, bare hands, passthrough by layer or blend mode, or none | host-tested; three kinds of headset simulated |
| Headset app: passthrough, plate in the room, hands, controllers, floating panel, first-run wizard | works on the simulated headset |
| The selected printer's bed: its own model as a solid body, true size, with the build volume outlined | works on the simulated headset |
| Picking an object up off the bed, by hand or controller, near or from afar: hold it in the air, turn it, make it larger or smaller with two hands, put it down | works on the simulated headset |
| Cutting and painting in your hands: hold the cut plane, paint with a fingertip, the controller's tip or its ray | works on the simulated headset |
| Edit in the room or in the normal view in the window, switched at any time | works on the simulated headset |
| The whole 3D toolbar at the front edge of the bed, by fingertip or ray, with undo and the open tool's options | works on the simulated headset |
| The rest of the object toolbar on the 3D plate: handles, layer heights, measuring, text, mesh boolean and more ([all features](docs/PARITY.md)) | works on the simulated headset, except as listed there |
| Files: import STL, OBJ, STEP, SVG and 3MF, save projects, open a model from another app; several plates | works on the simulated headset |
| Slicing and the preview: the print on the plate, its layers shown by holding it, G-code export ([compared with the desktop](docs/PARITY.md#the-g-code-against-the-desktop)) | works on the simulated headset |
| Typing: a keyboard and a number pad in front of the window, by ray or fingertip | works on the simulated headset |
| Bambu printers in the local network (LAN Only + Developer Mode): connect, watch, send the sliced plate, start, pause and stop it, each start after a confirmation naming printer, plate and filament | works on the simulated headset with a simulated printer; **never tried with a real printer** |
| The Device tab like the desktop's: the camera (pictures of the P1 and A1 series; the video of X1, P2S and H2), light, fans, temperatures, speed, axes, extruder, AMS load and unload, skipping an object of a running print; what heats, moves or is left out asks first | works on the simulated headset with a simulated printer; **never tried with a real printer** |

## Holding things

| What | With hands | With controllers |
| ---- | ---------- | ---------------- |
| Move the bed | make a fist at the bed, carry it, open the hand | hold the grip at the bed (without a grip button: the trigger at its edge) |
| Turn and tilt the bed | the same fist: turn the wrist, or nod it by more than 20 degrees | the same with the grip; the thumbstick turns it on the spot |
| Lay it flat again | **LAY FLAT** beside the tilted bed, or **FLAT** under the window; nearly level it is level by itself | the same |
| Resize the bed | a fist of each hand at the bed, apart or together; or **-**, **REAL SIZE**, **+** under the window | both grips at the bed; or the same buttons, or the thumbstick |
| Press something in the window | point and pinch, or touch it with the index finger | point and pull the trigger, or touch it with the controller's front |
| Move the window | pinch or fist at the bar on top of it, or pinch while pointing at the bar | trigger or grip at the bar, near or pointing at it |
| Slide an object over the bed | pinch it | trigger or grip at the object |
| Pick it up | pinch it and raise it 3 cm: it follows the hand and turns with the wrist | the same with trigger or grip |
| Make it larger or smaller, turn it freely | hold it with the other hand too: apart, together, around | the same; or the thumbstick of the hand that holds it |
| Put it down | carry it to the bed and let go; let go in the air, it stays there | the same |
| Pick it up from afar | pinch while pointing at it, raise the hand 10 cm | the same with the trigger; the thumbstick brings it nearer |
| Everything back in front of you | turn the left palm towards you and hold a pinch | hold A, X or the menu button |

Resizing, turning or tilting the bed changes only how you see it, never the model.

**What you are about to take is shown, the same for hands and controllers.** Your hands and controllers have a line around them: white
when they are free, blue at something they could take or press, green while they hold it. What they are at lights up too: the object
with the corners of its box, a tool's handle, the face to lie on, the button in the window. Short hints beside the hand say what it can
do there; each goes away by itself, and for good once you have done it a few times. **HINTS** under the window switches them off and on.

An object in the air still has its place on the bed: a see-through copy shows where, and that is what is sliced. Opening a tool or
slicing puts it back there. Beside the bed it keeps the place it had. Near upright it stands up straight by itself.

## Get it

Every merge to `dev` builds an optimized APK: the prerelease **Newest dev build** on the Releases page. Install it with
`adb install -r OrcaSlicer-AR.apk` or SideQuest; the headset must be in developer mode.

**Your models:** connect the headset to a computer and copy them into `Android/media/org.orcaslicerar.app/Models`. In the
app, File > Import lists them. For downloads, make a folder inside Download and allow it once, with "+ Allow a folder".

## Build

Linux x86_64 or WSL 2, with about 60 GB free. No sudo needed; the setup script accepts Google's Android SDK licences.

```bash
tools/setup-wsl.sh             # toolchain, into ~/orca-ar
tools/build.sh fetch           # engine sources + our patches
tools/build.sh deps arm64-v8a  # engine dependencies (long, once)
tools/build.sh core arm64-v8a  # the engine
tools/build.sh apk             # everything, optimized -> dist/OrcaSlicer-AR.apk
tests/run.sh                   # host tests; seconds
tools/sim.sh setup             # a simulated headset on the Windows side of WSL (7 GB, once)
tools/sim.sh build; tools/sim.sh start; tools/sim.sh install
tools/sim.sh test              # uses the APK as a person would; about ten minutes a headset
```

The engine is [orcaslicer-android](https://github.com/LucasCoraca/orcaslicer-android) at the commit pinned in
`tools/env.sh`, plus the patches in `patches/`. See [CLAUDE.md](CLAUDE.md) for the design and working rules.

## Licence

[GNU AGPL-3.0](LICENSE), as OrcaSlicer, OrcaSlicer for Android and
[OrcaSlicer XR](https://github.com/LucasCoraca/orcaslicer-xr), which this project builds on.
