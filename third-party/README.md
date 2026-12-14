# Third-party code

Header-only, vendored as published (no changes), so the build needs no network.

| Folder | Project | Version | License |
|---|---|---|---|
| `signalsmith-stretch/` | [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) | 1.3.2 (commit 88061fd) | MIT, © 2022 Geraint Luff / Signalsmith Audio Ltd. |
| `signalsmith-linear/` | [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear) | 0.6.6 (commit 7bb1c8f): `fft.h`, `stft.h` only | MIT, © 2025 Signalsmith Audio |

Only the portable FFT path is used (no Accelerate, IPP, PFFFT or xsimd defines), so nothing else is needed. Used by the Creative pitch mode (`src/audio/stretch-shifter.*`).
