The XR core (OpenXR session, interaction, renderer, hands, controller models) from
https://github.com/LucasCoraca/orcaslicer-xr at 9d6877d, AGPL-3.0 (see /LICENSE). third_party/ keeps its own licences.

Our changes: hand tracking on; a fist must be held 0.3 s to grab; controllers and passthrough by capability (device.h),
so no headset is assumed.
