# Handoff (2026-12-31)

Where the work stands, for a session on another machine. Delete this file once B3 runs on the headset.

## State

B1 to B12, B14, B17 to B19 are in `dev`; B9 waits for its first real print. Tried on three kinds of simulated headset and with a
simulated Bambu printer. **First use on a Quest 3S on 2026-12-31:** the bed and
the window jumped, and the hand closed too early; reworked in B23 to B26, not tried on the headset again yet.
B21, B27 and B28 (no dead controls, the Device tab with camera and controls, the toolbar at the bed) followed the same day.
Then B29 (an object can be picked up off the bed) and B22 (the plate's menu, arrange options, renaming, search, statistics of all
plates, comparing presets, filaments from the AMS, filament grouping), B31 (slicing errors), B13 (profiles and settings tested) and B33
(the printer's warnings in words, transferring compared settings, selecting with a frame) and B34 (spools matched to the
project's filaments, Create Filament, frames that take out), B30 and B36
(skipping an object of a running print; the camera video of X1, P2S and H2) and B37 (your own
filaments listed, edited and deleted).
The feedback of 2027-01-02 followed: B39 to B45 (hands with a line around them, the bed tilts, the sliced view and the tools faster,
hints, no accidental presses, what a hand is at lit). No print was started from the
app on a real printer. Every merge to `dev` publishes the APK as `dev-build`.

## Next steps

1. When the user says adb works: `adb install -r dist/OrcaSlicer-AR.apk` with Windows' adb, then `adb logcat -s orca-ar orcacore`.
   Check passthrough, true size against a ruler, both inputs, reading the panel, and the frame rate it logs each second.
2. The first real print, **only with the user at the printer**: LAN Only and Developer Mode on; connect, compare the serial number,
   "Send" first, then "Print" with a small object. The open questions are on card B9 (`ams_mapping`, the 5 s after the upload).
3. The printer's controls and camera (B27), **only with the user at the printer**: light first, then a fan, then homing.
4. Also only with the user at the printer: skipping an object (B30), with a small print of two. The video of X1, P2S and H2 (B36) needs such a printer.
   Waiting for the user's word: AMS slot settings and the printer's options (B35), two nozzles (B32), and whether to port the engine to OrcaSlicer 2.5.5
   ourselves or wait for orcaslicer-android (B20: it changes the G-code; what is left to do is on the card).
5. Other headsets (B15): what remains needs the headsets, or new permissions. The PC build (B16) is begun on its own branch: the engine slices on Linux and the room works in Monado without a headset; the window is next (`docs/PC.md`). Two nozzles (B32) needs
   someone with such a printer.
   `docs/PARITY.md` has the state of every feature.

## Only a headset can tell

- Files: whether the headset's own file window comes back to the app after "Allow a folder" (reports say it often does not),
  and whether a computer sees `Android/media/org.orcaslicerar.app/Models`. Both work in the emulator.
- Speed, above all of a large sliced print: `adb logcat -s orca-ar` says each second how many frames were missed, and how many lines, triangles and draws
  the sliced view took; it gets coarser by itself while frames are missed.
- Whether the line around the hands sits on the real hands, and is neither too thin nor in the way.
- The engine's draw compiles its shaders on the first frame (0.1 s in the simulator).
- Scrolling the wizard's printer list: it is a web page, and slow in the emulator.
- Transparency and colours of the engine's drawing over real passthrough.
- Refresh rate above 72 Hz and foveated rendering are left out until there are measurements.

## Known gaps

- The grab thresholds (objects 8 mm, 5 %, 5 degrees, 12 mm reach; the bed 6 cm reach, turned 15 degrees, tilted 20 degrees, level within 8, resized 8 %; a touch from 12 mm in front to 6 mm; a ray 0.05 s on a button; a fist 0.2 s; the cut plane 4 mm, 4 degrees; the brush 15 mm; the layers 15 mm, 3 mm) are guesses until someone wears it.
- The app's own keyboard (`native/ar/keyboard.h`) has Latin letters only, and no paste.
- Controllers without a grip button hold the bed with the trigger, only by its edge.
- After one and a half to 2.5 hours the emulator's graphics or Android's own services can stall (scenarios then fail with "does not answer"):
  `tools/sim.sh stop`, then `start`; best before each headset of a full run.
- `ninja -k 0` carries on after a failed dependency: check the log for `FAILED:`.

## Waiting on the user

- Which Bambu printer first: A1, A1 mini or P1S (B9). It needs LAN Only + Developer Mode.
