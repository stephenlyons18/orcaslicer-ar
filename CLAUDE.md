# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

**OrcaSlicer AR** is OrcaSlicer as a native **OpenXR app for any capable headset**. The build plate stands in your room
(passthrough) or in a virtual one, and you grab, move, scale, cut, paint, slice and print with your **hands or the
controllers**. A standalone headset needs no PC: it slices, uploads to the printer over the LAN and monitors the print.
The **Meta Quest 3S is the test device, not the target**: it is what is plugged in here and what the user tries things on.

A print runs a real machine with a hot end. **A wrong transform, a wrong profile or an accidental "print" is
worse than a missing feature.** What the user sees on the plate must be exactly what is sliced and sent.

One developer (**stephenlyons18**), any number of agents. The board and PRs are the coordination layer.

## Docs, in precedence order

| Source                                | Authority                                                                                      |
| ------------------------------------- | ---------------------------------------------------------------------------------------------- |
| The [OrcaSlicer AR board][board] + PRs | **The work list.** One card per item; the card or PR body is its spec.                         |
| `docs/PARITY.md`                      | **Every desktop feature and its state in AR** (missing / panel / native; tested how). Create it with the first feature PR. |
| `CLAUDE.md` (this file)               | How to work: decisions, workflow, toolchain, testing bar, non-negotiables.                     |
| `README.md`                           | Public-facing. Update it when commands or features change.                                     |

[board]: https://github.com/users/stephenlyons18/projects/4

## Decisions already made (2026-12-24, by the user)

- **Foundation:** the native engine of [orcaslicer-android][engine] (`mobile/core`), not its retired Qt/wxWidgets
  build. From [orcaslicer-xr][xr] we reuse the XR core (OpenXR session, passthrough, hands, controllers).
- **Any OpenXR headset, not one device** (2026-12-24, by the user), including Valve's new hardware. See *Devices*.
- **Main target: Meta Quest** (2026-12-29, by the user), with the hand and controller input built into common headsets.
  The other headsets stay supported (the row above).
- **The bed is a solid, true-size 3D bed of the selected printer** (2026-12-29, by the user): its real model and printable
  height, changed with the printer.
- **Every action of the normal interface also works on the 3D object** (2026-12-29, by the user), by hand and by controller,
  through the same engine commands. The user can **switch between Room** (work on the plate in the room) **and Panel** (the
  normal view and toolbar in the window): one model, one selection, one undo history, so switching never loses work.
- **Every merge to `dev` builds an optimized APK** (2026-12-29, by the user).
- **Printer:** direct LAN to a **Bambu** printer in LAN Only + Developer Mode. Bambu's network plug-in has no
  Android build, so MQTT (status, commands) and FTPS (upload) are ours to write.
- **Build host:** the existing WSL Ubuntu.

[engine]: https://github.com/LucasCoraca/orcaslicer-android
[xr]: https://github.com/LucasCoraca/orcaslicer-xr

## Devices

| Target | How it gets there | State |
| ------ | ----------------- | ----- |
| Meta Quest 2, Pro, 3, 3S | the Android arm64 APK | **test device: Quest 3S**; not run yet |
| Steam Frame (Valve's headset) | the same APK, through Lepton, SteamOS's Android layer | bindings written; untested (B15) |
| Pico, Android XR, other Android OpenXR headsets | the same APK | bindings and manifest written; untested (B15) |
| PC VR through SteamVR or another OpenXR runtime, Linux and Windows | a desktop build that does not exist yet (B16) | not started |
| Steam Machine (Valve's x86 SteamOS **PC**, not a headset) | the Linux desktop build, shown on a connected or streaming headset | not started (B16) |

- **Core OpenXR and `KHR`/`EXT` extensions first.** A vendor extension is an optional extra, found at run time, with a
  fallback that keeps every feature working.
- **Ask what the headset can do, never which one it is.** Differences are data in `native/xr/device.h` (controllers, how
  the room is shown). No device names in the logic, no code path that only Meta's runtime can reach.
- **Passthrough, hand tracking, controllers and floor-level tracking are each optional.** Without passthrough the plate
  stands in a drawn room.
- **Keep platform code at the edges** (`app/`, `native/ar/`, `#ifdef __ANDROID__` in `xr_session`), so the desktop build
  can reuse the rest.
- "Works on X" means someone ran it on X. Everything else is "expected, untested", in the README too.

## Branches and tracking

- `main`: release; only signed-off `dev` → `main` PRs. `dev`: integration, the base for normal work.
- Work branches: `<feat|fix|chore|docs|perf|test>/B<n>-<slug>`, one per board item, PR into `dev`.
- Board titles keep their ids (`B7 — …`). Columns: Backlog → Ready → In progress → In review → Done. Move the card
  when the work moves. gh needs the `project` scope (`gh auth refresh -s project`).
- `tools/board.sh` wraps the board: `list`, `show B3`, `move B3 "In review"`, `new Backlog P1 M "title" [body-file]`.
- Found more work? Add a card; don't grow the branch silently.
- A PR body separates **Verified on the headset / Verified without it / Inferred**.
- Merge your own PR into `dev` once the bar is met. **Wait for the user's sign-off** on: `dev` → `main`, anything
  that changes what is sent to a printer, and new Android permissions (each vendor's hand tracking has its own).

## Toolchain and commands

Everything heavy lives under `$ORCA_AR_HOME` (default `~/orca-ar`) **on the Linux filesystem**: building under
`/mnt/c` is far slower. A full build needs about 60 GB. Run from this checkout, inside WSL:

```bash
tools/setup-wsl.sh             # JDK 17, SDK, NDK 29, CMake, m4, CPython for Android; no sudo; safe to run again
tools/build.sh fetch           # engine sources + our patches
tools/build.sh deps arm64-v8a  # engine dependencies; long, once per ABI
tools/build.sh core arm64-v8a  # liborcacore.so; incremental
tools/build.sh apk             # everything, optimized -> dist/OrcaSlicer-AR.apk
tools/build.sh engine-push     # after "apk", when the engine or its patches changed: the dev builds need it
tests/run.sh                   # host tests of the gestures; seconds
tools/sim.sh test [scenario] [headset]   # the APK on the simulated headset (setup, build, start, install first)
```

- **One heavy build at a time** (deps, core, Gradle): two together ran a 16 GB PC out of memory.
- **Dev builds** (`.github/workflows/apk.yml`): a merge to `dev` publishes the APK as the prerelease `dev-build`. GitHub's
  machines are too small for the engine, so it is taken ready made, by `tools/build.sh engine-key`; the pull request's check
  fails while that engine is not uploaded.
- `tools/build.sh patch <name>` turns edits in the engine tree into the next file in `patches/`.
- `tools/build.sh fetch` replaces our own patches in the engine tree when they changed, and refuses if it holds other edits.
- `tools/env.sh` pins the engine commit and derives `JOBS` from RAM. Don't raise `JOBS` past it: the big
  translation units run WSL out of memory.
- The headset is on **Windows'** USB, so use Windows' `adb.exe`, not the one in WSL.
- From Git Bash, put anything with `$` in a script file: `wsl.exe -- bash -lc '…'` loses shell variables.
- Keep machine-specific paths in your memory file, not here.

## Architecture

```
 hands / controllers → OpenXR session → interaction (rays, pinch, two-hand grab) ─┐
 floating panels (the engine app's Compose screens) ──────────────────────────────┤ JSON commands, world-space rays
                                                                                   ▼
 liborcacore.so: Orca's own GUI logic + libslic3r → scene drawn once per eye → passthrough composition
                                                  → sliced 3MF → LAN printer client
```

- **Orca's logic is never rewritten.** Scaling, cutting, painting and slicing call the engine's commands
  (`Core::call`), so results match the desktop. A gesture only decides *which* command, with *what* numbers.
- **The engine is pinned and patched, not forked.** Changes to it live in `patches/` as small, single-purpose
  patches. AR code lives in this repo.
- **`native/xr/device.h` holds what differs between headsets.** A new controller is one row, checked by
  `tests/device_test.cpp` against the published paths: one wrong path makes a runtime refuse the whole controller.
- **One interaction layer for both inputs.** Hands and controllers both become the same `HandInput`. No feature may
  work with only one of them.
- **Native first, panel second.** Spatial operations (select, move, rotate, scale, cut plane, paint, layer
  scrubbing) are done on the object. Dense forms (process settings) are panels you can poke or point at.
- **Threads.** Engine commands run on the single engine thread, GL on the render thread. Never block the XR frame
  loop on the engine lock, a slice or the network.
- **Units.** Engine: millimetres, Z up. OpenXR: metres, Y up. Convert in one place only.

## Non-negotiables

1. **WYSIWYG.** Room placement and view scale never change the model. Resizing the *view* of the plate and scaling
   the *object* are different gestures with different feedback, and the object's real size (mm, %) shows while scaling.
2. **Printing is deliberate.** Starting, stopping or heating needs an explicit confirmation naming the printer,
   plate and filament. No single pinch may start a print. Never send to a real printer from a test.
3. **Everything is undoable** through Orca's own undo stack. One grab is one undo step.
4. **Tracking loss is safe.** If a hand or controller drops out mid-gesture, keep the last good pose, then end the
   gesture. Objects never jump.
5. **Comfort.** Hold the display's refresh rate, whatever it is (72 Hz or more), measured on a headset. A slow engine frame may make
   the scene stale but never stall head tracking.
6. **Printer secrets stay on the headset.** LAN access codes go in Android Keystore-backed storage, never in logs,
   screenshots, commits or exported projects. Pin the printer's certificate on first use; never just disable TLS checks.
7. **Fail visibly.** An unsupported feature says so in the headset. No dead buttons.

## Testing bar

| Layer | How | Needs the headset |
| ----- | --- | ----------------- |
| Gestures and maths | Host unit tests with recorded or synthetic `HandInput` | no |
| Headset differences | Host tests of `device.h`: every binding exists, every room mode has a fallback | no |
| Engine commands | Same model and profile sliced in AR and on the desktop; compare the G-code | no |
| Printer client | A fake printer (MQTT + FTPS) on localhost, including drops, bad certificates and wrong codes | no |
| The whole app | `tools/sim.sh test`: the APK on an emulator with a simulated OpenXR runtime (`sim/`), three kinds of headset, pictures of what the wearer sees | no |
| Rendering, passthrough, frame rate | `adb` install, screenshot, `logcat` frame statistics | yes |
| Hand feel, comfort | The user, wearing it | yes |

- Every gesture has a test that it fires and a test that it stays quiet on near misses. The original XR port switched
  hand tracking off because its grab was too eager; don't bring that back.
- **The simulated headset proves logic, not the headset.** It says nothing about speed, comfort, real tracking or Meta's
  runtime. It is stricter than real runtimes about OpenXR's rules. Never install `sim/`'s APK on a real headset: it would
  take the place of the OpenXR runtime.
- **See it, don't assume it.** Look at a headset screenshot before saying a visual change works.
- An agent can't judge how a gesture feels. Say it needs the user; never report it as verified.

## Internet and docs

The headsets' systems, the OpenXR extensions and Bambu's firmware change often. Check the docs or run a short experiment before
relying on an API, and record surprises here.

| Tech | Docs |
| ---- | ---- |
| OpenXR | https://registry.khronos.org/OpenXR/specs/1.1/html/xrspec.html |
| Steam Frame (input, Lepton, adb) | https://partner.steamgames.com/doc/steamhardware/steamframe |
| Android XR OpenXR | https://developer.android.com/develop/xr/openxr/get-started |
| Meta native OpenXR | https://developers.meta.com/horizon/documentation/native/android/mobile-intro/ |
| OrcaSlicer | https://github.com/OrcaSlicer/OrcaSlicer/wiki |

## Licence and privacy

- OrcaSlicer, the engine port and the XR port are **AGPL-3.0**, so this project is too. Keep their notices, and give
  the source to anyone who gets the APK.
- Never commit or post tokens, printer access codes or serials, keystores, local paths or usernames, or agent session
  links. Commits end with only the `Co-Authored-By:` line.

## When the road forks, ask

If two readings of a task would produce materially different work, ask one concrete question with the options. If the
user is away, do the parts that don't depend on the answer and mark the card `needs decision`.

**Done means:** the APK builds; the relevant tests pass; anything visual was seen on the headset or is listed as not
verified; `docs/PARITY.md` and `README.md` are true; the PR says what was verified and how; the card is moved.
