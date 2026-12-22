# foo_sosci

An XY oscilloscope visualiser for the foobar2000 **Default UI** (x86, tested target:
foobar2000 2.24.1 32-bit). It is a port of **sosci**, the visualiser-only app of
[osci-render](https://github.com/jameshball/osci-render): the audio's left/right channels
drive a simulated electron beam, so oscilloscope music and Lissajous figures look the way
they do in sosci.

## What is ported

The renderer follows `osci_gui/visualiser` step by step:

| sosci stage | foo_sosci |
| --- | --- |
| Beam segments (`LineFragmentShader`): Gaussian beam integrated analytically along each segment, brightness fading across the frame | `SosciCore.cpp` `Renderer::rasterize` |
| 6x Lanczos upsampling | `LanczosUpsampler` |
| Persistence and afterglow fade (`AfterglowFragmentShader`) | `Renderer::fade` |
| Tight and wide glow blurs | `Renderer::finish` |
| Output pass: tone map, overexposure, line saturation, ambient light, noise | `Renderer::finish` |
| Sweep mode with trigger, goniometer, flips, left/right swap (with the flips: 90° rotations), scale and offset | `Renderer::prepare_samples` |
| XY, XYZ (brightness) and XYRGB (colour) channel modes | `Settings::mode` |
| Screen overlays: empty, graticule, smudged (sosci's own `noise.jpg`) | `Renderer::rebuild_screen` |

Everything runs on the CPU (no OpenGL needed): the renderer is plain portable C++ in
`src/SosciCore.*`, drawn on a worker thread and blitted by the panel.

### Differences from sosci

* The beam is prefiltered by the pixel footprint so thin beams do not shimmer at the lower
  internal resolution (default 512 px on the long side; selectable up to 1024).
* Graticule: as in sosci, the grid lines slightly darken the ambient light, so they are only
  visible when Ambient is above 0.
* Smoothing and Stereo are ported from osci_render_core (`SmoothEffect`, `StereoEffect`) and run
  first, before scale, offset and flips: Smoothing is a low-pass on X, Y and Z; Stereo delays Y
  against X by up to 10 ms, which turns a mono signal into a visible shape.
* Not ported: the "Real" and "Vector display" hardware overlays, the other effects (rotate, wobble, ...), the 3D/object/Lua/audio-file features of the full osci-render app, and the
  transparent window mode.
* `foobar2000` delivers the audio that was *played*; channels beyond stereo are used for the
  Z / RGB modes in the stream's channel order.

## Using it

1. Install `foo_sosci.fb2k-component` (double-click it, or File > Preferences > Components).
2. Add the element: Default UI layout edit mode > *Visualisation* > **sosci Oscilloscope**.
3. Right-click the panel for quick toggles or **Configure...**; every setting applies live and
   is stored per panel.

## Beat-synced sweep

Right-click the panel > **Beat-synced sweep** (or tick **Beat sync** under *Sweep* in
Configure). One left-to-right pass then lasts one beat and restarts on it, using
[BTrack](https://github.com/adamstark/BTrack) (vendored in `lib/BTrack`). The manual sweep
time and the trigger settings are not used while it is on, and the dialog shows the
detected BPM and sweep time.

- It needs a few seconds of music to lock on, and again after a tempo change.
- BTrack reports tempi between 80 and 160 BPM. Outside that it picks double or half the
  speed, so a pass covers half a beat or two beats.
- At the default persistence only the part just drawn is visible. Raise **Persistence**
  to about 3 to see the whole beat.

## Building

CI builds on every push (`.github/workflows/build.yml`, same builder as
`foo_dotmatrix_display`): it downloads the foobar2000 SDK 2025-03-07, WTL and the ATL headers,
builds `Release | Win32` and uploads `foo_sosci.dll` and `foo_sosci.fb2k-component` as the
`foo_sosci-win32` artifact.

Locally: extract the SDK into `lib/foobar2000_sdk` (see the placeholder file there), then
`msbuild foo_sosci.vcxproj /p:Configuration=Release /p:Platform=Win32`.

## Tests

`tests/run_core_test.sh` builds the renderer core with any C++17 compiler (no Windows needed),
checks settings serialisation, the upsampler, brightness, fading and robustness against
garbage input, and writes sample frames to `/tmp/sosci_*.ppm`.

## Licence

GPL-3.0 (see `LICENSE`), as osci-render and BTrack. Kiss FFT is BSD
(`lib/BTrack/libs/kiss_fft130/COPYING`). The smudge texture `src/smudge_256.bin` is a
downsampled copy of osci-render's `noise.jpg`.
