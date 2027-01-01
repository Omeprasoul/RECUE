# RE:CUE · User manual

**Version 1.1.0 · tested on an MPC Live II running MPC OS 3.11**

RE:CUE turns a song into a 16-pad instrument. Play different passages of the same recording, decide where each one starts and ends, change its speed or its key, and choose which parts of the mix you hear. Your original audio is never modified.

**The short version: chop in RE:CUE, Bounce, finish on the MPC.**

[Install](#install) · [First session](#first-session) · [BROWSER](#browser) · [Waveform and transport](#waveform) · [LIVE](#live) · [EDIT](#edit) · [STEMS](#stems) · [Extras](#extras) · [Saving](#saving) · [Recipes](#recipes) · [Troubleshooting](#troubleshooting) · [Known issues](#known-issues)

<a id="install"></a>
## 1. Install

You need MPC OS 3.10.1 or later.

1. Unzip the download. You get one folder: `OMEPRASOUL - VST - RECUE`.
2. **If you have an older RE:CUE, delete its folder first.** Don't copy the new one on top. Projects saved with 0.5.1 won't open in this version.
3. Copy the whole folder into a folder named exactly `VST2 Plugins` at the root of your SD card or USB drive. Don't rename it.
4. On the MPC, go to **Preferences → Enhancements (Beta)** and turn on **Enable Enhancements** and **External Plugin Support**.
5. Create a plugin track and open the plugin browser. RE:CUE is under **External Plugins**.

To match the physical pads with the ones on screen, use **bank A** and set **Pad Perform → NOTES**, scale **C Major**, root **C0**.

<a id="first-session"></a>
## 2. First session: from a song to four pads

1. In **BROWSER**, find a WAV or MP3. Tap it once and press **PREVIEW**. If you like it, press **OPEN / LOAD AUDIO**.
2. Wait for it to load. If **Prepare stems?** appears, choose **No** for now. You can separate the song later.
3. Go to **EDIT** and tap the coloured pads. Each one starts at a point RE:CUE picked for you.
4. Found a good one? Turn on **FAV** to protect it. Press **AUTODETECT** to get new ideas for all the others. Repeat until you have four you like.
5. Press **CLEAR ALL** to keep only your favourites. They stay on their pads.
6. Select one, zoom in with **+** and press **+1s** under **END** until the phrase fits. Fine-tune with the small buttons. Tap the pad again to hear it.
7. In **LIVE**, try **TRIGGER** and **GATE**, **MONO** and **POLY**.
8. Record your performance on the MPC and **save the project**.

### What each control affects

| You change… | Where | It affects |
|---|---|---|
| The song | BROWSER → OPEN / LOAD AUDIO | The whole instrument |
| Start, end, level, speed, key, EQ, filter, envelope | The pad shown next to PLAY | That pad only |
| How notes stop and overlap | TRIGGER / GATE, MONO / POLY | All 16 pads |
| Song tempo, following the MPC | TEMPO, SYNC / HOST | The song and all pads |
| Vocals, melody, bass, drums | STEMS | The whole instrument |
| Zoom and position | − / +, TRACK | The view in LIVE, EDIT and STEMS |

<a id="browser"></a>
## 3. BROWSER: find, listen, load

The top bar (**SAMPLE / BPM / KEY**) shows the loaded song. **SELECTED** shows what you are pointing at in the list. They can be different.

RE:CUE always opens in **MEDIA**, where your drives are.

| Do this | To |
|---|---|
| Tap a row | Select it. A slash before the name means it is a folder. |
| Swipe up or down | Scroll the list. |
| Double-tap a row | Open the folder or load the song. |
| **< PREVIOUS**, **NEXT >** or the data wheel | Move one entry at a time. |
| **FOLDER UP** | Go up one folder. |
| **OPEN / LOAD AUDIO** | Open the selected folder or load the selected song. |
| **PREVIEW** / **STOP** | Hear up to the first 12 seconds without loading it. |
| **ROOT, MEDIA, MOUNTS** | Jump to those places. |
| **PROJECT** | Jump to the MPC's temporary recordings, for takes you have just recorded. |

**Loading a song replaces your pads, favourites and settings.** Save the project first if you want to keep them. Loading the same song again can give you different chops.

### What you can load

| | |
|---|---|
| WAV | 16, 24 or 32-bit, or 32-bit float. Mono or stereo. |
| MP3 | Yes. |
| FLAC | Not supported. Convert it to WAV first. If you really need to sample FLACs, buy a ficus and put it next to the sampler. |
| Length | Up to 16 million samples: about 6 minutes at 44.1 kHz, 5 and a half at 48 kHz. |
| File size | Up to 128 MB. |
| Folders | The list shows up to 192 entries. **LIST LIMIT 192** means there are more: use subfolders. |

### Stem messages

| Message | Meaning |
|---|---|
| **NO SAVED STEMS** | This song hasn't been separated, or its stems weren't saved. |
| **STEMS FILE FOUND** | There are saved stems. They load with the song. |
| **CHECK STEMS ON LOAD** | It will check when you load it. |
| **STEMS READY** | The loaded song already has its stems. |

<a id="waveform"></a>
## 4. Waveform and transport

LIVE, EDIT and STEMS share the same waveform. In colour: what you hear. In grey, behind: the original song.

| Control | What it does |
|---|---|
| **− / +** | Zoom out and in. |
| **\|◀** | Back to the start of the song. |
| **PLAY / PAUSE** | Plays the loaded song. |
| **A01…A16** | The selected pad. Check it before you edit or clear. |
| **FAV** | Protects the selected pad from AUTODETECT and CLEAR ALL. |
| **TRIGGER / GATE** | What happens when you release a pad. |
| **TRACK** | The view follows what is playing. |

**PREVIEW, PLAY and the pads are three different things.** PREVIEW auditions files in BROWSER. PLAY plays the loaded song, with your stem mix. A pad plays its own chop with its own settings. To hear a change on a pad, tap the pad again.

### Touching the waveform

| Where | Gesture | Result |
|---|---|---|
| Centre | Drag sideways | Scrolls through the song. |
| Top strip, on the start marker | Drag | Moves START. |
| Bottom strip, on the end marker | Drag | Moves END. If there is no end yet, start below START and drag right. |
| Thin strip above the waveform | Tap it, then turn the data wheel | Moves through the song. The closer you zoom, the finer it gets. |

If the whole waveform moves when you wanted a marker, let go, check the selected pad, zoom in and grab right on the marker.

### TRACK

With **TRACK on** and zoomed in, tapping a pad centres the view on its start. With PLAY, the view follows the song. With **TRACK off**, the view stays where you leave it.

<a id="live"></a>
## 5. LIVE: play it

### How pads behave

| | Tap two pads |
|---|---|
| **MONO + TRIGGER** | The first plays on until the second cuts it. |
| **MONO + GATE** | Only the last pad sounds, and only while you hold it. |
| **POLY + TRIGGER** | They overlap, each to its own end. |
| **POLY + GATE** | They overlap while you hold them. |

Tapping the same pad always restarts it. In MONO, pads and PLAY cut each other. New songs start in MONO and TRIGGER.

### Tempo

Tap the **TEMPO** box to open it:

- **− / +** move the song's BPM in steps of 0.5, from 20 to 300. Changes apply straight away.
- **Re-detect BPM** listens again with a neural model. It takes longer and handles slow or loose songs better. Pads don't sound while it works. If it finds **No pulse**, the previous value stays.
- **Close** closes the box.

Always trust your ears over the number.

### SYNC / HOST

Turn it on and the song and all pads follow the MPC's tempo. A song at 80 BPM in a project at 100 plays at 125 %, which you can read under **TUNE**.

SYNC changes the speed. Hitting the pad on time is still up to you. It works from 50 % to 200 %. If the percentage looks wild, the song's BPM is probably being read as half or double.

| Message | Meaning |
|---|---|
| **HOST** before the BPM | No tempo found in the song. You are seeing the project's. |
| **WAIT HOST**, **WAIT BPM** | There is no valid tempo from the MPC yet. |

### Speed, key and envelope, per pad

| Control | What it does |
|---|---|
| **TUNE** | Speed, from 50 to 200 %, without changing the key. With SYNC on, the speed follows the MPC instead. |
| **KEY SHIFT** | Key, in semitones, two octaves up or down, without changing the speed. In EDIT it's called **KEY**. |
| **KEY** | The detected key. **No Key** means none was found. |
| **ENVELOPE** | Turns ATTACK and RELEASE on or off. |
| **ATTACK**, **RELEASE** | Fade in and fade out, 0 to 2,000 ms. Drag sideways. |

RELEASE fades before the chop's own end. In GATE, letting go cuts the sound straight away.

After changing speed or key, RE:CUE may need a moment to prepare the pad. Tap it once before you record.

<a id="edit"></a>
## 6. EDIT: build your kit

A01 is bottom left, A16 top right, like the real pads. Physical pads respond to velocity. On-screen pads always play at full velocity.

### Adding a chop by hand

Tap an **empty pad**. The first tap sets the start point; the next one plays it.

- **If something is playing**, the chop lands on the white cursor, exactly where you hit.
- **If nothing is playing**, it lands on your edit point, or where the song is paused.

The quick way: press PLAY and tap empty pads as the song goes by.

### START and END

| Button | Moves |
|---|---|
| **−1s / +1s** | One second. |
| **− / +** | One millisecond, or finer when zoomed in. |

**If END shows the same time as START, the end is open**: the pad plays to the end of the song. Press **+1s** under END to set one.

### Shaping a pad

Drag the dials up or down.

| Dial | Range |
|---|---|
| **LEVEL** | 0 to 100 %. New pads start at 100 %, the original level. There is no limiter: several pads at once in POLY can go over 0 dB. |
| **HIGH**, **MID**, **LOW** | ±12 dB each. |
| **FILTER** | Left, low-pass. Right, high-pass. Centre, off. |
| **ON / OFF**, next to TUNE | Compares the pad with and without your TUNE and KEY changes. |

### Protecting and clearing

| Button | What it does |
|---|---|
| **FAV** | Protects the pad. You can still edit it. |
| **AUTODETECT** | Finds new chops for every pad without a star and resets their settings. |
| **CLEAR PAD** | Clears the selected pad, **even if it's a favourite**. |
| **CLEAR ALL** | Clears every pad without a star. |

They act as soon as you press them. The MPC's undo doesn't reliably bring things back, so save first.

<a id="stems"></a>
## 7. STEMS: take the song apart

RE:CUE splits the song into **VOCALS, MELODY, BASS and DRUMS**, on the MPC itself. No computer, no internet.

**It takes a while.** On an MPC Live II, a song of 2 min 34 s took 4 min 22 s, and 5 min 14 s while playing pads. You can keep working meanwhile.

### Separating

| Message | Answer |
|---|---|
| **Prepare stems?** | **Yes** starts. **No** leaves it for later. |
| **Stems processing** | You touched the stem mix before separating. Accept to separate the song and apply your change, or **No** to discard it. |
| **Stems loaded** | The stems are ready. Press **OK**. |

In a reopened project without stems, touching the mix separates the song with a waiting screen. Pads that already have a chop keep playing.

**READY GLOBAL** means it's done.

### Mixing

| Control | What it does |
|---|---|
| **ON / OFF** | Mutes or unmutes the part. An asterisk means on. |
| **SOLO** | Only soloed parts sound. You can solo several. |
| **LEVEL** | Drag sideways. |

The mix applies to PLAY and to every pad.

- **No vocals:** turn VOCALS off.
- **Just the rhythm:** SOLO on BASS and DRUMS.
- **Back to the original:** everything on, no solos, all levels at maximum.

Expect some bleed between parts. It's a small model running on an MPC.

### Saved stems

When the project is saved, the stems are written **next to your song**, as `yoursong.wav.recue-r-stems`. Next time they load without separating again.

- **They're big:** about 85 MB per minute of music.
- **The save waits** until the file is written. Don't switch the MPC off.
- The file can appear without you pressing SAVE, because the MPC sometimes asks plugins for their state on its own.
- You can delete it whenever you want. RE:CUE will simply separate the song again.

<a id="extras"></a>
## 8. Extras: other chops, and taking your work out

### Autodetect Mode

Choose what AUTODETECT looks for, then press **AUTODETECT** in EDIT.

| Mode | Looks for |
|---|---|
| **Mix** | A bit of everything. |
| **Attacks** | Clear starts: hits, notes, syllables. |
| **Lows** | Kicks and bass. |
| **Highs** | Hats, cymbals, consonants. |
| **Texture** | Changes of sound or mood. |

### Exporting

| Button | You get |
|---|---|
| **Export Program** | Your chops as an MPC drum program. |
| **Export Track** | The program and the notes of this track, in the current sequence. |
| **Bounce Project** | A copy of the whole project, with every RE:CUE track turned into a drum track. |

Exports include everything you hear in each pad: key, speed, EQ, filter, envelope and stem mix. **Your original project is never changed.**

Program and Track go into the project's `[ProjectData]` folder. Bounce creates a new project next to the original, with **Bounce** in its name.

### Do I need to save first?

- **Program** exports what you hear now. The project must have been saved once with this track in it.
- **Track** and **Bounce** use the notes in **your last SAVE**. Notes recorded after it are not exported, and RE:CUE can't warn you about them. **When in doubt, save.**

If RE:CUE hasn't changed since the last save, Track asks **Export "…" from last SAVE?** and Bounce starts right away. If it has changed, they ask you to save: go to the MPC menu, save, and come back to Extras. **Pressing OK on that message cancels the export.**

### What is exported

- All the notes, and the track mutes recorded in the sequence.
- **Not exported:** automation of RE:CUE's knobs, and Arrange mode clips.

A big project takes time. One with two RE:CUE tracks and six sequences took about 10 minutes.

<a id="saving"></a>
## 9. Saving and reopening

Saving the MPC project keeps your pads, favourites, settings, tempo correction, SYNC and stem mix. It doesn't keep the play position, the zoom or TRACK.

- **Keep the song where it was.** If it's missing, you'll see **MISSING: SELECT FILE + OPEN**. Find the same song in BROWSER and press OPEN: your chops are kept.
- **PROJECT COPY FAIL** means RE:CUE couldn't keep a copy of a temporary recording. Save the take somewhere permanent and load it again.

<a id="recipes"></a>
## 10. Recipes

**Chop by ear.** Clear a few pads, press PLAY and tap an empty pad on the first beat of each phrase. Pause, tap them back and tidy up END.

**Make two syllables talk.** Star two chops, use MONO and GATE, and raise the KEY of the second by two semitones. Alternate short and long presses.

**Fit a slow song.** If you count 60 and it says 90, use Re-detect BPM. Then turn on SYNC. In a 90 BPM project, TUNE should read 150 %.

**Make room for a new bassline.** Turn BASS off in STEMS. If a pad is still too heavy, lower its LOW in EDIT.

**Two songs at once.** Add a second RE:CUE track, load another song and turn on SYNC in both. Separate one song at a time.

<a id="troubleshooting"></a>
## 11. Troubleshooting

| What happens | Check |
|---|---|
| RE:CUE isn't in the plugin list | Both switches in Preferences → Enhancements (Beta), and that the folder is inside `VST2 Plugins`. |
| The physical pads play other chops, or nothing | Bank A, Pad Perform → NOTES, C Major, C0. |
| I hear the preview but the pads play the old song | PREVIEW doesn't load. Press OPEN / LOAD AUDIO. |
| A pad makes no sound | It may be empty: the first tap only sets the start. Then check LEVEL, END and STEMS. |
| A pad never stops | Its end is open. Set END or use GATE. |
| One pad cuts all the others | You're in MONO. |
| TUNE does nothing | SYNC is on, or the ON / OFF switch in EDIT is off. |
| AUTODETECT changes nothing | All the pads are favourites. |
| Everything went silent in STEMS | A solo on a part that is off or at zero. |
| **STEMS DISK ERROR** | The drive is full or write-protected. |
| **RAM LIMIT** | The song is too long. Try a shorter one. |
| **ENGINE BUSY** | Another task is running. Wait for it. |
| **No chops to export** | There are no pads with a chop. |
| **No hits on this track** | There are no saved notes in that track and sequence. Save and try again. |

### Q-Links

| Page | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| BROWSER | List | | | | | | | |
| LIVE | START | END | TUNE | KEY | ATTACK | RELEASE | | |
| EDIT | START | END | TUNE | KEY | HIGH | MID | LOW | FILTER |
| STEMS | VOCALS | MELODY | BASS | DRUMS | | | | |

This is with the Q-Links set to follow the screen. If yours control something else, for example LEVEL instead of TUNE on the third knob, change the Q-Link mode on the MPC.

<a id="known-issues"></a>
## 12. Known issues

They're known, and they're staying.

1. The MPC's undo doesn't properly undo changes in RE:CUE.
2. Automation of RE:CUE's knobs isn't exported.
3. Bounce doesn't accept Arrange mode clips.
4. With two instances, separating stems while playing and scrolling the waveform can cause dropouts.
5. A second instance opens on the same tab as the first. The MPC decides that.
6. Notes recorded after the last save aren't exported.
7. The MPC's audio mixdown sometimes comes out silent. Do it again. This is the MPC, not RE:CUE.
