# Handoff (2026-12-29)

Where the work stands, for a session on another machine. Delete this file once B3 runs on the headset.

## State

B1 to B3 are done as far as they can be without a headset. The optimized APK runs on three kinds of simulated headset:
first-run wizard, screens, menus, bare hands, controllers, grabbing the plate, lost tracking, taking the headset off, exit.
**Nothing has run on a real headset.**

## Next steps

1. When the user says adb works: `adb install -r dist/OrcaSlicer-AR.apk` with Windows' adb, then `adb logcat -s orca-ar orcacore`.
   Check passthrough, true size against a ruler, both inputs, reading the panel, and the frame rate it logs each second.
2. B18 (switch between Room and Panel), then the tools: B10 (cut), B11 (paint), B12 (the rest). The engine takes the ray as its
   mouse, so their handles may already work: try each one first. `docs/PARITY.md` has the state of every feature.

## Only a headset can tell

- Speed. The engine's draw compiles its shaders on the first frame (0.1 s in the simulator).
- Scrolling the wizard's printer list: it is a web page, and slow in the emulator.
- Transparency and colours of the engine's drawing over real passthrough.
- Refresh rate above 72 Hz and foveated rendering are left out until there are measurements.

## Known gaps

- The grab thresholds (8 mm, 5 %, 5 degrees, 12 mm reach) are guesses until someone wears it.
- Text entry on the panel is untested and may not work (B4).
- Panel labels that follow the 3D camera (plate numbers, object names) are not placed for AR.
- Controllers without a grip button (the plain Khronos profile) cannot move the plate (B15).
- `ninja -k 0` carries on after a failed dependency: check the log for `FAILED:`.

## Waiting on the user

- Which Bambu printer first: A1, A1 mini or P1S (B8). It needs LAN Only + Developer Mode, not before B8.
