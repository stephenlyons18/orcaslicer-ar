# Handoff (2026-12-29)

Where the work stands, for a session on another machine. Delete this file once B3 runs on the headset.

## State

B1 to B3 are done as far as they can be without a headset. The optimized APK runs on three kinds of simulated headset:
first-run wizard, screens, menus, bare hands, controllers, grabbing the plate, lost tracking, taking the headset off, exit.
**Nothing has run on a real headset.**

## Next steps

1. When the user says adb works: `adb install -r dist/OrcaSlicer-AR.apk` with Windows' adb, then `adb logcat -s orca-ar orcacore`.
   Check passthrough, true size against a ruler, both inputs, reading the panel, and the frame rate it logs each second.
2. Outdated slices (B19, waits for the user's sign-off), then the Bambu client (B8). `docs/PARITY.md` has the state of every feature.

## Only a headset can tell

- Files: whether the headset's own file window comes back to the app after "Allow a folder" (reports say it often does not),
  and whether a computer sees `Android/media/org.orcaslicerar.app/Models`. Both work in the emulator.
- Speed. The engine's draw compiles its shaders on the first frame (0.1 s in the simulator).
- Scrolling the wizard's printer list: it is a web page, and slow in the emulator.
- Transparency and colours of the engine's drawing over real passthrough.
- Refresh rate above 72 Hz and foveated rendering are left out until there are measurements.

## Known gaps

- **After a change, the preview still shows the old print, and export and send give it away, until the plate is sliced again.** The
  engine app has always done so. Fixed in B19.
- The grab thresholds (8 mm, 5 %, 5 degrees, 12 mm reach; the cut plane 4 mm, 4 degrees; the brush 15 mm; the layers 15 mm, 3 mm) are guesses until someone wears it.
- The app's own keyboard (`native/ar/keyboard.h`) has Latin letters only, and no paste.
- Controllers without a grip button (the plain Khronos profile) cannot move the plate (B15).
- After some hours the emulator's graphics can hang; the app then starts without a picture: `tools/sim.sh stop`, then `start`.
- `ninja -k 0` carries on after a failed dependency: check the log for `FAILED:`.

## Waiting on the user

- Which Bambu printer first: A1, A1 mini or P1S (B8). It needs LAN Only + Developer Mode, not before B8.
