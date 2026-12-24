# Handoff (2026-12-24)

Where the work stands, for a session on another machine. Delete this file once B3 runs on the headset.

## State

| Item | Branch / PR | State |
| ---- | ----------- | ----- |
| B1 toolchain, rules, engine camera patch | `feat/B1-bootstrap`, PR #1 (draft) | Toolchain installs. 18 dependencies built for arm64, no errors; build then stopped for lack of memory. |
| B2 grab gestures | `feat/B2-grab`, PR #2 (draft, on B1) | 220 host checks pass (`tests/run.sh`). Not connected to the app: that is B5. |
| Portability | same branch | Any OpenXR headset is the target (see *Devices* in `CLAUDE.md`); the Quest 3S is the test device. `native/xr/device.h`, 525 host checks. |
| B3 headset app | `feat/B3-headset-shell`, no PR yet (on B2) | Native library and `app/ArActivity.kt` compile. **Never compiled:** the patched engine, `native/engine/Ar.cpp`. **Nothing has run on a headset.** |

Build output is not in the repo: a new machine starts from zero.

## Next steps

1. In WSL, one at a time: `tools/setup-wsl.sh`, `tools/build.sh fetch`, `tools/build.sh deps`, `tools/build.sh apk`.
   Setup and `fetch` work from zero; `apk` has never been run end to end.
2. Install with Windows' adb: `adb install -r dist/OrcaSlicer-AR.apk`, then `adb logcat -s orca-ar orcaxr orcacore`.
   The headset needs Developer Mode and "Allow USB debugging" for each PC. If adb lists nothing, that is why.
3. Check on the headset: passthrough, plate at real size, hands and controllers, panel, frame rate (logged each second).
4. Open the B3 PR, then B5 (connect `ObjectGrab` through `orca_ar_preview_selection` and `selection.transform_world`).

## Known gaps and risks

- Two hands scale the *view* of the plate, not the object, until B5.
- Text entry on the panel is untested and may not work (B4).
- Panel labels that follow the 3D camera (plate numbers, object names) are not placed for AR.
- Transparency and colours of the engine's drawing over passthrough are unchecked.
- `ninja -k 0` carries on after a failed dependency: check the log for `FAILED:`.
- Two heavy builds at once ran a 16 GB PC out of memory. Run one at a time.

## Waiting on the user

- Which Bambu printer first: A1, A1 mini or P1S (B8).
- Printing needs LAN Only + Developer Mode on that printer. Not needed before B8.
