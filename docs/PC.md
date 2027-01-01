# The PC build (B16)

OrcaSlicer AR for a headset on a PC, through its OpenXR runtime. State: the room works on Linux (bed, objects, hands, controllers); there
is no window (panel) yet. **Run with Monado and made-up controllers only. SteamVR, WiVRn and real headsets: expected, untested.**

```bash
tools/pc.sh deps | core       # the engine for Linux; long, once
tools/pc.sh app [model]       # the room in the headset; lines of the console (command {json}) do what has no panel yet
tools/pc.sh test [scenario]   # the same in Monado, without a headset: tests/pc_room.py
```

`ORCA_PC_GRAPHICS=egl|glx` takes one way of drawing only. `room.picture {"path":"x.png"}` on the console is what both eyes see. A first start has a
Bambu Lab A1; `presets.select` takes another printer. The end of the input (Ctrl+D) ends the program.

## Parts

- `native/ar/ar_room.h`: what hands do in the room, shared. `native/ar/ar_app.cpp` is Android around it, `pc/ar_pc.cpp` the PC.
- `pc/gl_context.h`: the OpenGL context. `pc/java/.../ar/Room.java`: starts the engine, turns what hands did into its commands (as `ArActivity.onRoom`).
  It is a Java program because the engine is asked through JNI and the window will be Compose for Desktop, in the same process.

## Graphics

The engine and our renderer use OpenGL ES 3 shaders. What a runtime takes, from the Khronos inventory of runtimes (read on 2026-12-31):

| Runtime | `XR_MNDX_egl_enable` | `XR_KHR_opengl_enable` | `XR_KHR_opengl_es_enable` |
| ------- | --- | --- | --- |
| SteamVR on Linux, Steam Frame | yes | yes | yes |
| Monado on Linux | yes | yes | yes |
| SteamVR on Windows | no | yes | no |

WiVRn's server is built around Monado, so the same is likely; its own packages were not checked.

1. **EGL with OpenGL ES 3** is tried first: the same drawing as in a headset, and no X server needed. ES for a PC is only defined together with
   EGL: `XR_KHR_opengl_es_enable` alone has a binding for Android and none for Linux.
2. **GLX with a desktop context** (4.5, compatibility profile: it has `GL_ARB_ES3_1_compatibility`) follows when the runtime does not offer the
   first or refuses the session. The engine's shaders work in it unchanged. Windows will need this kind (WGL).

Both pass every scenario in Monado. What differs in a desktop context (`desktopGl()`): encoding sRGB and the size of points must be switched on.

## Input

A PC's runtime may also report a hand for a held controller, made up from its buttons (Monado does; expected of SteamVR). Here a hand replaces the controller's input, so a PC asks for hands that
are really seen only (`XR_EXT_hand_tracking_data_source`, which SteamVR lists). Without that extension a made-up hand would still win: untested.

## Found on the way

- **The preview of a sliced print is not drawn on Mesa.** `Segments_Fragment_Shader_ES` in the engine's `libvgcode/src/ShadersES.hpp` declares
  `uniform lowp sampler2D position_tex`, its vertex shader `highp`; OpenGL ES forbids that, and Mesa refuses to link it ("mismatching precision
  qualifiers"). Without `lowp` it should link: a patch of one word, not made or tried yet. Slicing and the G-code are not concerned.
- Monado's remote devices listen on every network address: the test runs in a network of its own (`unshare -rUn`).
- Monado's null compositor asks for 20 pictures a second and shows none. Drawing by the processor says nothing about speed.

## Next

1. The window: Compose for Desktop drawn into a picture, uploaded as an ordinary texture (`Panel::external` false). `ArRoom::panelPointer`,
   `panelSecond` and `key` have to feed it; `nativeTools`, `nativeStatus`, `nativeMulti`, `nativeKeyboard` and the switch to edit in the window have to
   be joined to the PC's side. Until then a long press says that there is no menu.
2. The patch above; then a headset with SteamVR; then Windows (WGL, and the engine's own build).
