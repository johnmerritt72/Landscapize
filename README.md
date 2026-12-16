# Landscapize: blurred-sides OFX plugin for VEGAS Pro

Turns a portrait (vertical) video into a landscape frame. The sharp portrait
picture sits in front, and a Gaussian-blurred copy of the same video fills the
whole frame behind it. You can zoom into the portrait (for example to keep the
speaker's head in frame), move it, resize it, and keyframe any of these.

## Build

Requires Visual Studio 2022 (C++ workload) and CMake ≥ 3.16. The OpenFX
headers are in `third_party/openfx/include`.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output: `build/Landscapize.ofx.bundle/Contents/Win64/Landscapize.ofx`

## Installer for other PCs

To make a single setup file you can give to anyone:

```powershell
winget install JRSoftware.InnoSetup   # once
.\build-installer.ps1                 # builds Release, then packages it
```

Output: `dist\LandscapizeSetup-<version>.exe` (version from `LZ_VERSION_MAJOR/MINOR`
in `src/Landscapize.cpp`; bump it before each release so upgrades replace the
old version cleanly). On the other PC, close VEGAS and run the setup. It installs
the effect, the extension and the script into every VEGAS Pro version it finds,
and adds an uninstaller to *Settings › Apps*. Use `-SkipBuild` to package the
existing build without rebuilding.

The extension is compiled against the oldest VEGAS on the build PC (see the
`VEGAS_SCRIPT_DLL` CMake cache entry), and works with that version and newer.
The setup exe is unsigned, so Windows SmartScreen shows "Windows protected your
PC" when it's downloaded; click *More info › Run anyway*.

## Install (on the build PC)

Close VEGAS Pro, then run (it asks for admin rights):

```powershell
.\install.ps1
```

This copies the bundle to `C:\Program Files\Common Files\OFX\Plugins\`. Start
VEGAS. The effect is listed in **Video FX** as **Landscapize**. If it doesn't
show up, hold **Ctrl+Shift** while starting VEGAS and choose *Delete all cached
application data* so VEGAS rescans its plugins.

## Using it

1. Use a **landscape project** (e.g. 1920×1080) and put the portrait clip on
   the timeline. VEGAS fits it to the frame with **transparent** areas left and
   right. Leave *Stretch to fill frame* off.
2. Drop **Landscapize** onto the clip as an Event FX. The **Landscapize
   extension** (installed with the plugin) notices within about a second and
   widens the clip's Pan/Crop box to 16:9 around the clip. The picture doesn't
   move, but the clip now covers the whole frame and the blurred background
   fills it.
   - Each automatic fit is one undo step, *Landscapize: fit Pan/Crop*. If you
     undo it, the extension leaves that clip alone.
   - Turn the automatic fit on or off with **Tools › Extensions › Landscapize:
     Auto-fit Pan/Crop**. The setting is remembered.
   - You can also do it by hand for a batch: select the clips and run **Tools ›
     Scripting › Landscapize Selected Events**. It widens Pan/Crop and adds the
     effect.
   - Or use **Track FX** instead: add Landscapize to the track. No Pan/Crop
     change is needed, and gaps in the track stay transparent.

Why the Pan/Crop step: VEGAS (verified in 23.0) gives an Event FX only the area
the event covers, and it ignores a plugin's request for a larger output. A
default portrait event covers only a 608×1080 strip of a 1920×1080 frame, so
there's no room for the blurred sides. To do the same by hand, open Pan/Crop,
turn off *Lock aspect ratio*, and set **Width = Height × 16/9**, keeping the
centre.

### Diagnostic log

Each time VEGAS loads the plugin, it writes `%TEMP%\Landscapize_log.txt`: what
the host passes in (image bounds, project size, render scale, detected picture
area). It is capped at a few hundred lines. If the output looks wrong, this
file shows what VEGAS sent.

### Parameters

All numeric parameters can be keyframed (click the animate/keyframe button in
the Video FX window).

| Group | Parameter | Meaning |
|---|---|---|
| Foreground | Foreground Zoom | Scales the whole clip over the background (1 = original, 2 = twice as big, 0.5 = half). The clip is never cropped, except where it runs off the frame edges. |
| | Focus X / Focus Y | The point of the clip that stays in place while zooming, in % (Focus Y 0 = top). Focus Y ≈ 25 zooms in on a face. Has no effect at zoom 1. |
| | Position X / Position Y | Where the panel's centre sits in the frame, in % (0 = left/top, 100 = right/bottom). Values outside 0–100 move it off-screen for slide-in animations. |
| | Foreground Size | Clip height as % of frame height (100 = full height). It scales about the clip's centre, whereas Zoom scales about the Focus point. |
| Background | Blur X / Blur Y | Gaussian blur strength per direction. 100 = sigma of 10% of the frame height, so it looks the same at any resolution and in preview. |
| | Background Zoom | Extra zoom on the blurred fill (1 = just covers the frame). |
| | Background Brightness | % brightness of the fill (e.g. 60–80 to make the foreground stand out). |
| Source | Picture Detection | **Auto**: finds the picture from the transparent sides. If the frame is fully opaque (baked-in black bars), it uses Source Aspect instead. **Source aspect ratio**: always assumes a centred, full-height picture of the given aspect. **Whole frame**: uses the whole frame as the picture. |
| | Source Aspect | 9:16, 4:5, 3:4, 2:3 or 1:1. Used by the aspect-ratio rule. |

Typical "focus on the face" setup: Foreground Zoom 1.5–2.5, Focus Y ≈ 25. The
face stays where it is while the rest of the clip spreads over the blurred
background.

## Supported formats

8-bit, 16-bit and 32-bit float projects. HDR values pass through unclamped in
float. Rendering is multithreaded and takes ~20 ms per 1080p frame and ~60 ms
per 4K frame on a typical desktop CPU. The background blur is computed at
reduced resolution, with the remaining Gaussian applied at that scale, so large
blur amounts cost no more than small ones.

## Tests

`build/Release/host_test.exe` is a small mock OFX host. It loads the plugin,
checks the description, and renders synthetic test frames to BMPs:

```powershell
.\build\Release\host_test.exe build\Landscapize.ofx.bundle\Contents\Win64\Landscapize.ofx <output-folder>
```

## Files

- `src/LandscapizeCore.h`: host-independent image processing (detection, blur, compositing)
- `src/Landscapize.cpp`: OFX entry points, parameter definitions, render glue
- `tests/host_test.cpp`: mock host and test renders
- `extension/LandscapizeAutoFit.cs`: VEGAS application extension that auto-fits Pan/Crop for clips using the effect. It is installed to `C:\ProgramData\VEGAS Pro\Application Extensions` and logs to `%TEMP%\Landscapize_ext_log.txt`
- `scripts/Landscapize Selected Events.cs`: VEGAS script that widens Pan/Crop and adds the effect
- `install.ps1`: copies the bundle into the system OFX folder and the script into each VEGAS Script Menu
- `installer/Landscapize.iss`: Inno Setup script for the setup exe
- `build-installer.ps1`: builds the plugin and compiles the setup exe into `dist\`
