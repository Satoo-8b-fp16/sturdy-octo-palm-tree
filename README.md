# foo_sosci

A foobar2000 2.24.1 x86 Default UI visualisation panel targeting the visualiser-only experience of [osci-render-free / SOSCI](https://github.com/Satoo-8b-fp16/osci-render-free).

## Current port milestone

This branch establishes a native Win32/WTL host panel and foobar2000's real-time visualisation stream. The first renderer is a lightweight oscilloscope foundation with stereo waveform and XY/Lissajous modes. It is **not yet the original SOSCI renderer**: SOSCI currently depends on JUCE, OpenGL, and the separate `osci_gui` / `osci_render_core` submodules, so its rendering pipeline still needs to be isolated and ported.

Target: foobar2000 **2.24.1 32-bit**, Default UI. The build workflow is adapted from `foo_dotmatrix_display`.

## Build

GitHub Actions builds the Win32 component and packages `foo_sosci.fb2k-component`. Download it from a successful workflow run's Artifacts.

## Controls

Right-click the panel to switch between Stereo waveform and XY / Lissajous.

## Licensing

The SOSCI reference project is GPL-3.0. The port's implementation is separately authored; see `LICENSE`.
