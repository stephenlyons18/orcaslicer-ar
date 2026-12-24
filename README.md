# OrcaSlicer AR

OrcaSlicer for XR headsets: the build plate stands in your room, and you move, scale, cut, paint, slice and print with
your hands or the controllers. On a standalone headset, no PC is needed.

> **Early development. The APK builds but has not run on a headset yet.** Unofficial; not affiliated with the OrcaSlicer team.

## Headsets

Built on OpenXR for any capable headset. Development and testing happen on a Meta Quest 3S.

| Headset | State |
| ------- | ----- |
| Meta Quest 3S | test device; first run still to come |
| Other Quests, Steam Frame, Pico, Android XR (the same APK) | expected to work; untested |
| PC VR through SteamVR, including a Steam Machine with a headset | planned; needs a desktop build |

## Status

| Part | State |
| ---- | ----- |
| Build toolchain (WSL / Linux) | works, from an empty machine to an APK |
| Engine side: per-eye drawing, hand rays, live preview (`patches/`, `native/engine/`) | compiles; never run |
| Grab, slide, scale and turn gestures (logic only) | written, host-tested; not in an app yet |
| Headset differences: 13 controller profiles, passthrough by layer or blend mode, or none | written, host-tested; not run on a headset |
| Headset app: passthrough, plate in the room, hands, controllers, floating panel | written; compiles; never run |
| Bambu LAN printing and monitoring | planned |

## Build

Linux x86_64 or WSL 2, with about 60 GB free. No sudo needed; the setup script accepts Google's Android SDK licences.

```bash
tools/setup-wsl.sh             # toolchain, into ~/orca-ar
tools/build.sh fetch           # engine sources + our patches
tools/build.sh deps arm64-v8a  # engine dependencies (long, once)
tools/build.sh core arm64-v8a  # the engine
tools/build.sh apk             # everything -> dist/OrcaSlicer-AR.apk
tests/run.sh                   # host tests; seconds
```

The engine is [orcaslicer-android](https://github.com/LucasCoraca/orcaslicer-android) at the commit pinned in
`tools/env.sh`, plus the patches in `patches/`. See [CLAUDE.md](CLAUDE.md) for the design and working rules.

## Licence

[GNU AGPL-3.0](LICENSE), as OrcaSlicer, OrcaSlicer for Android and
[OrcaSlicer XR](https://github.com/LucasCoraca/orcaslicer-xr), which this project builds on.
