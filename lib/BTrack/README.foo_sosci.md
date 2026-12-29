# Vendored BTrack

[BTrack](https://github.com/adamstark/BTrack) by Adam Stark, Matthew Davies and
Mark Plumbley, commit `9d6127618a5679e9caa74c594b88f1d74f0e035f` (version 1.0.7),
GPL-3.0 (`LICENSE.txt`). Kiss FFT, shipped with it, is BSD (`libs/kiss_fft130/COPYING`).

Only the sources needed to build the tracker are copied. Built with `USE_KISS_FFT`.

## Changes made for foo_sosci (all in `src/BTrack.cpp`)

- libsamplerate is no longer needed: `resampleOnsetDetectionFunction` uses linear
  interpolation (a plain copy at the hop size of 512 that foo_sosci uses).
- Variable-length arrays replaced by `std::vector`, because MSVC does not support them.
- `_USE_MATH_DEFINES` and `<cstdlib>` added for MSVC.
