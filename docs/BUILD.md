# Building RE:CUE

RE:CUE is built on Linux with the GNU cross toolchains. The result is a folder you copy to the MPC.

## What you need

- Python 3.
- `arm-linux-gnueabihf-gcc` / `g++` (32-bit MPCs) and `aarch64-linux-gnu-gcc` / `g++` (64-bit MPCs).
  On Debian or Ubuntu: `sudo apt install gcc-arm-linux-gnueabihf g++-arm-linux-gnueabihf gcc-aarch64-linux-gnu g++-aarch64-linux-gnu`.

Nothing else is downloaded: the third-party sources are in `third_party/`, and the models, ONNX Runtime and the
skin are in `assets/`.

## Build

```sh
python3 tools/build.py            # build/arm32/recue.so and build/arm64/recue.so
python3 tools/package.py          # builds, then assembles the folder and the zip in build/package/
```

`tools/package.py` leaves `build/package/OMEPRASOUL - VST - RECUE/` and a zip of it. Install it as the
[manual](MANUAL.md#1-install) says.

## Layout

| Path | What it is |
|---|---|
| `src/` | The plugin. `src/analisis/` is the analysis (tempo, key, waveform, chops); `src/stems/` is the stem separator. |
| `third_party/` | Third-party sources and headers, each with its licence. |
| `assets/Plugin Skins/` | The touch UI: `TUI.json`, `Q-Links.json` and the images. |
| `assets/Models/` | The Spleeter and Beat This! models, as ONNX files. |
| `assets/Runtime/` | ONNX Runtime for ARM32 and ARM64, loaded at run time. |
| `assets/Licenses/` | Licence texts of what the package bundles. |
| `tools/` | The build and packaging scripts. |

Names in `src/` (files, functions, variables) are in Spanish; comments are in English.

## Notes

- The compiler options in `tools/build.py` are deliberate: floating-point contraction is off and each group of
  units has a fixed optimisation level. Changing them changes the audio.
- The binaries link the C++ runtime statically and load `libonnxruntime.so` at run time from `Runtime/<arch>/`,
  next to the `VST/` folder.
- The MPC finds the skin by folder name, which it builds from the vendor and plugin names in the binary
  (`src/identidad.h`). If you change either, the folder name changes with it.
- Akai's MPC Plugin SDK (<https://github.com/inmusic-software/mpc-plugin-builder-sdk>) has `tools/validate.py`
  and a host simulator, which are useful to check a package before copying it to the device.

Everything that is not ours is listed, with its licence, in [THIRD_PARTY.md](../THIRD_PARTY.md).
