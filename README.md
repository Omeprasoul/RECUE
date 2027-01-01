![RE:CUE](docs/images/recue-logo.svg)

# RE:CUE

**A sampler for the Akai MPC. It runs on the MPC.**

Load a song, chop it across 16 pads, pull it apart into vocals, melody, bass and drums, play it, and turn the result into regular MPC drum tracks. No computer involved.

**Chop in RE:CUE, Bounce, finish on the MPC.**

[**Download**](../../releases/latest) · [**Manual**](docs/MANUAL.md) · [**Manifesto**](MANIFESTO.md)

## What it does

- **Loads WAV and MP3**, and finds the tempo and the key.
- **Finds the chops for you.** Star the ones you like and ask for more. Or place them by hand while the song plays.
- **Separates stems on the device**: vocals, melody, bass, drums. Mute, solo and mix them, and every pad follows.
- **Syncs to your project.** Speed and key are independent, per pad.
- **EQ, filter and envelope** on every pad.
- **Exports to the MPC**: a drum program, a track with its notes, or a copy of your whole project with every RE:CUE track converted.
- **Plays nicely with others.** It's just another plugin track. Use several, and put MPC effects on them.

## Install

You need MPC OS 3.10.1 or later.

1. Download the zip from [Releases](../../releases/latest) and unzip it.
2. Coming from an older RE:CUE? **Delete its folder first.** Projects saved with 0.5.1 won't open in this version.
3. Copy the folder `OMEPRASOUL - VST - RECUE` into `VST2 Plugins`, at the root of your SD card or USB drive. Don't rename it.
4. On the MPC: **Preferences → Enhancements (Beta)** → turn on **Enable Enhancements** and **External Plugin Support**.
5. Create a plugin track. RE:CUE is under **External Plugins**.

**Back up your projects before you try it.** This is free software with no warranty, and third-party plugins are a beta feature of the MPC.

## Tested on

| | |
|---|---|
| **MPC Live II**, MPC OS 3.11 | Yes. This is where it was made and used. |
| Other 32-bit MPCs: X, X SE, Live, One, One+, Key 37, Key 61, Force | Same build. Not tested. |
| 64-bit MPCs: Live III, XL | Included in the download. Tested in emulation only, never on the real thing. |

## Real numbers

Measured on an MPC Live II:

| | |
|---|---|
| Separating a song of 2 min 34 s into four stems | 4 min 22 s |
| The same, while playing pads | 5 min 14 s |
| Bouncing a project with two RE:CUE tracks and six sequences | About 10 min |
| Saved stems | About 85 MB per minute of music, next to your song |

## Known issues

They're known, and they're staying.

1. The MPC's undo doesn't properly undo changes in RE:CUE.
2. Automation of RE:CUE's knobs isn't exported.
3. Bounce doesn't accept Arrange mode clips.
4. With two instances, separating stems while playing and scrolling the waveform can cause dropouts.
5. A second instance opens on the same tab as the first.
6. Notes recorded after the last save aren't exported.
7. The MPC's audio mixdown sometimes comes out silent. Do it again. This is the MPC, not RE:CUE.

## Support

There isn't any. RE:CUE is finished, and it's yours now. The source is here: fork it, fix it, make it better.

## Build

See [docs/BUILD.md](docs/BUILD.md).

## License

RE:CUE is released under the [MIT License](LICENSE). It includes work by other people, under their own licenses: Spleeter, Beat This!, ONNX Runtime, Signalsmith Stretch, Eigen, dr_mp3 and others. The full list is in [THIRD_PARTY.md](THIRD_PARTY.md).

Not affiliated with or endorsed by inMusic or Akai Professional. "MPC" and "Akai Professional" are trademarks of inMusic Brands, Inc. "VST" is a trademark of Steinberg Media Technologies GmbH.

---

**RE:CUE IS FOR THE CHILDREN.** 👐

No subscriptions.<br>
No activation servers.<br>
No artificial limitations.<br>
No exclusive early access.<br>
No snake oil.

Just a sampler.

Free download. Source code included.<br>
Because apparently, it was possible all along.

*OMEPRASOFT™ — Madrid, 2027.*
