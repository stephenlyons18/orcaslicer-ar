# OrcaSlicer AR

OrcaSlicer in augmented reality for the Meta Quest 3S: the build plate stands in your room, and you move, scale, cut,
paint, slice and print with your hands or the controllers, without a PC.

> **Early development. There is no working APK yet.** Unofficial; not affiliated with the OrcaSlicer team.

## Status

| Part | State |
| ---- | ----- |
| Build toolchain (WSL / Linux) | toolchain installs; engine dependencies building |
| Engine side: per-eye drawing, hand rays, live preview (`patches/`, `native/engine/`) | written, not compiled yet |
| Grab, slide, scale and turn gestures (logic only) | written, host-tested; not in an app yet |
| Headset app: passthrough, plate in the room, hands, controllers, floating panel | written; native part compiles; never run |
| Bambu LAN printing and monitoring | planned |

## Build

Linux x86_64 or WSL 2, with about 60 GB free. No sudo needed; the setup script accepts Google's Android SDK licences.

```bash
tools/setup-wsl.sh             # toolchain, into ~/orca-ar
tools/build.sh fetch           # engine sources + our patches
tools/build.sh deps arm64-v8a  # engine dependencies (long, once)
tools/build.sh core arm64-v8a  # the engine
```

The engine is [orcaslicer-android](https://github.com/LucasCoraca/orcaslicer-android) at the commit pinned in
`tools/env.sh`, plus the patches in `patches/`. See [CLAUDE.md](CLAUDE.md) for the design and working rules.

## Licence

[GNU AGPL-3.0](LICENSE), as OrcaSlicer, OrcaSlicer for Android and
[OrcaSlicer XR](https://github.com/LucasCoraca/orcaslicer-xr), which this project builds on.
