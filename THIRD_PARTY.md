# Third-party work in RE:CUE

RE:CUE is released under the [MIT License](LICENSE). That licence covers what is ours. Everything in this
table was made by other people and keeps its own licence.

"Licence file" is where the text is in this repository. The files under `assets/Licenses/` are also copied
into the installable package.

## Source code and headers

| Piece | Version | Origin | Licence | Licence file |
|---|---|---|---|---|
| VST2 ABI description, `third_party/akai/mpc_vst2_abi.h` | MPC Plugin SDK 1.2 | inMusic Brands, Inc. (Akai Professional), <https://github.com/inmusic-software/mpc-plugin-builder-sdk>, `framework/mpc_vst2_abi.h` | MIT | `third_party/akai/LICENSE` |
| dr_mp3, `third_party/dr_mp3/dr_mp3.h` | 0.7.4 | David Reid, dr_libs | Public domain (Unlicense) or MIT-0, at your choice | `third_party/dr_mp3/LICENSE`, `assets/Licenses/dr_mp3.txt` |
| nlohmann/json, `third_party/nlohmann/json.hpp` | 3.12.0 | Niels Lohmann | MIT | `third_party/nlohmann/LICENSE.MIT`, `assets/Licenses/nlohmann-json-MIT.txt` |
| ONNX Runtime C and C++ API headers, `third_party/onnxruntime/` | API version 23 (ONNX Runtime 1.23) | Microsoft Corporation | MIT | Notice in each header; `assets/Licenses/ONNXRuntime-LICENSE` |
| Signalsmith Stretch, `third_party/signalsmith/stretch/` | Not stated in the file | Geraint Luff / Signalsmith Audio Ltd. | MIT | `third_party/signalsmith/stretch/LICENSE.txt`, `assets/Licenses/Signalsmith-Stretch-MIT.txt` |
| Signalsmith Linear, `third_party/signalsmith/linear/` | Not stated in the file | Signalsmith Audio | MIT | `third_party/signalsmith/linear/LICENSE.txt`, `assets/Licenses/Signalsmith-Linear-MIT.txt` |
| zlib (only inflate, gzread and CRC), `third_party/zlib/` | 1.4, as stated in `zlib.h` | Jean-loup Gailly and Mark Adler | zlib | `third_party/zlib/LICENSE`, `assets/Licenses/zlib.txt` |
| Eigen, `third_party/eigen/` | 3.4.0 | The Eigen authors | MPL-2.0; some files BSD (see `COPYING.README`) | `third_party/eigen/COPYING.*`, `assets/Licenses/EIGEN_MPL2.txt`, `assets/Licenses/EIGEN_BSD.txt` |

## Binaries and models in `assets/`

| Piece | Version | Origin | Licence | Licence file |
|---|---|---|---|---|
| ONNX Runtime, `assets/Runtime/arm32/libonnxruntime.so` and `assets/Runtime/arm64/libonnxruntime.so` | 1.23.2 | Microsoft Corporation. **These are not Microsoft's official binaries.** | MIT | `assets/Licenses/ONNXRuntime-LICENSE`, `assets/Licenses/ONNXRuntime-ThirdPartyNotices.txt` |
| Spleeter 4-stems models, `assets/Models/vocals.fp16.onnx`, `other.fp16.onnx`, `bass.fp16.onnx`, `drums.fp16.onnx` | Spleeter 4stems, converted to ONNX | Deezer SA, <https://github.com/deezer/spleeter>. **The ONNX conversion was not made by the authors of Spleeter**; its own licence and notice are included. | MIT (models); Apache-2.0 (conversion) | `assets/Licenses/Spleeter-MIT.txt`, `assets/Licenses/Spleeter-export-LICENSE.txt`, `assets/Licenses/Spleeter-export-NOTICE.txt` |
| Beat This! model, `assets/Models/beat_this_small0.onnx`, and its front end, `assets/Models/logmel.onnx` | `small0` checkpoint, converted to ONNX | Francesco Foscarin, Jan Schlüter and Gerhard Widmer, Institute of Computational Perception, Johannes Kepler University Linz (CPJKU), <https://github.com/CPJKU/beat_this>. **The ONNX conversion was not made by the authors of Beat This!**; the README that came with the converted files is included. | MIT | `assets/Licenses/Beat-This-LICENSE`, `assets/Licenses/Beat-This-README.md` |
| GNU C++ runtime (libstdc++ and libgcc), linked statically into `recue-arm32.so` and `recue-arm64.so` | That of the GCC used to build | Free Software Foundation | GPL-3.0 with the GCC Runtime Library Exception | `assets/Licenses/GCC-Runtime-COPYRIGHT.txt` |

## Skin (`assets/Plugin Skins/`)

| Piece | Version | Origin | Licence | Licence file |
|---|---|---|---|---|
| Images and icons (PNG) | – | Ours | MIT | `LICENSE` |
| Logo | – | Ours: a drawing, loaded as a PNG. It uses no typeface. | MIT | `LICENSE` |
| Typeface of the text the MPC draws | – | Roboto, referenced by name in `TUI.json`. It comes with the MPC. **No font file is distributed.** | – | – |
| Typeface of the fixed labels inside the PNG images | – | DejaVu Sans: confirmed for the + and − buttons, identified by its appearance for the rest. Only the rendered images are here. **No font file is distributed.** | Free licence (DejaVu Fonts) | – |
| `TUI.json` and `Q-Links.json` | – | Ours, in the UI format of the MPC | MIT | `LICENSE` |

## Other

| Piece | Version | Origin | Licence | Licence file |
|---|---|---|---|---|
| Drum program template, `src/exporta_bateria.inc` | – | The default settings of an MPC Drum program | – | – |

## Notices kept as a precaution

Earlier versions of the stem engine carried these notices. They are kept as a precaution.

| Piece | Version | Origin | Licence | Licence file |
|---|---|---|---|---|
| Open-Unmix | – | Inria (Fabian-Robert Stöter, Antoine Liutkus) | MIT | `assets/Licenses/OPEN_UNMIX_MIT.txt` |
| umx.cpp | – | Sevag H | MIT | `assets/Licenses/UMX_CPP_MIT.txt` |

## Trademarks

Not affiliated with or endorsed by inMusic or Akai Professional. "MPC" and "Akai Professional" are trademarks
of inMusic Brands, Inc. "VST" is a trademark of Steinberg Media Technologies GmbH. `mpc_vst2_abi.h` states that
it contains no code from Steinberg's VST SDK.
