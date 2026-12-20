# Attune

A personal sound tuner for the Shanling Q2, as a Q2 Pod card app. It tunes the Q2's EQ to your ears and the IEMs you're wearing, in two steps:

1. **Calibrate**: a short listening test. You compare the loudness of tones across the treble, and Attune turns your answers into a correction EQ for those IEMs in your ears.
2. **Tuning**: eight sliders named for what you hear (Dark ↔ Bright, Body, Clarity ↔ Warmth, Presence, Air…) instead of frequencies. You hear each change live on a song you choose.

The result is one PEQ preset, sent to Pod's own EQ when you choose Apply.

Calibrate is inspired by AudioDore's SoundEQ Dore, and Tuning by HiBy's MSEB. Attune is its own work: its sliders, filter mappings, test procedure and screens are not copied from either.

## Requirements

- A Shanling Q2 running Q2 Pod 2.0.0 or later. Attune uses Pod's `audio2`, `player`, `eq` and `screen` features.
- A microSD card in the Q2.
- Wired or Bluetooth IEMs or headphones.

## Install

**From the App Store:** with the Q2 on Wi-Fi, open **Library → App Store** and choose Attune. Updates come from there too.

**By hand:**

1. Download `attune.zip` from the [latest release](https://github.com/hadad95/q2-attune/releases/latest), or build it (below).
2. Copy the `.attune` folder to the root of the Q2's card, through a card reader or the Q2's USB storage mode. On the card it's `/mnt/mmc/.attune/`. Q2 Pod 2.0.6 and later then moves it, with everything in it, to `/mnt/mmc/.q2/apps/attune/`.

Then, on the Q2, open **Library → Apps → Attune**.

To update by hand, copy what's in the new `.attune` folder over what's in the old one, without deleting the old one first: your profiles and calibrations are in it. If the card has `.q2/apps/attune/`, that's the old one: Q2 Pod ignores a new `.attune` folder beside it.

Updating from the App Store keeps them too. **Removing Attune there deletes them**, with the rest of the folder: to keep them, copy the `profiles` folder off the card first, from `.q2/apps/attune/` or `.attune/`.

## Using it

![Attune's page in Q2 Pod: the Calibrate, Preview song, Tuning, Apply and Save to EQ folder rows](docs/screenshots/page.png)

The page lists, from top to bottom:

| Row | What it does |
|---|---|
| **Pod's EQ** | Shows what Pod's EQ is set to now. |
| **Profile** | The profile in use: one per IEM, each with its own calibration and sliders. Opens the list to switch, add (named with the T9 box), rename or delete (press twice). |
| **Calibrate** | Opens the listening test for the profile in use. Shows the date and strength of its calibration. |
| **Reset calibration** | Stops using your calibration (it's kept as the one before). Shown only when you have one. |
| **Preview song** | Picks the song Tuning plays: browse the card, or use the song playing now. |
| **Tuning** | Opens the sliders. |
| **Apply** | Sends your calibration and Tuning to Pod's EQ. The EQ it replaces, if it isn't Attune's, is saved first as `/mnt/mmc/EQ/before_attune.txt`, which Pod's EQ page can import to undo it. |
| **Save to EQ folder** | Writes the preset to `/mnt/mmc/EQ/Attune - <profile>.txt`, for Pod's EQ page to import. |
| **About** | The version and credits. |

Nothing changes Pod's EQ until you choose **Apply**. Attune's screens follow your theme's colours, light or dark.

### Calibrate

About 5 minutes. Sit somewhere quiet, with your IEMs seated as usual.

![Calibrate comparing 12.5 kHz against 10 kHz, 23% done, with the Quieter, Same and Louder answers](docs/screenshots/calibrate-test.png)

1. **First screen:** choose *Play the reference* and set a comfortable volume with `<` and `>`. When you leave Calibrate, the volume goes back to what it was.
2. **The test:** each comparison plays a sound and then a test tone, once by itself. Answer how the test tone sounded:

   | Key | Answer |
   |---|---|
   | `<` | Quieter |
   | Centre | Same |
   | `>` | Louder |
   | Play/Pause | Play the pair again |
   | Return | Menu: resume, start over, or leave without saving |

   Judge only loudness, not pitch or sharpness. Each comparison starts with a clear difference, then closes in from both sides, so *Same* is a useful answer: it shows where you stop hearing one. If you never hear a difference, Attune leaves that band as it is.
3. **Result:** a curve of the correction (a band you couldn't hear or judge is left as it is and named at the top), and its **Strength** (0–100%, 50% to start). The calibration is saved, but isn't on Pod's EQ until you apply it: **Apply to Pod's EQ** there, or Apply on Attune's page, puts it on with your Tuning sliders. *Discard this calibration* brings back the one before.

How it works: 9 bands from 2 to 12.5 kHz, compared in 12 pairs. It stops there because many people can barely hear 16 kHz, and a tone that faint always seems quieter. Most pairs are neighbouring bands, which are easy to judge; 2, 4, 8 and 10 kHz are also compared with a 1 kHz reference, so errors can't add up along the chain. Each pair runs its own adaptive staircase, and all 12 results are solved together by least squares, so one misjudged pair is outvoted. The tones are sines with a gentle warble and a trace of narrow-band noise: steady and easy to judge, yet no single narrow dip in your IEMs decides a band. The correction is fitted with at most 8 peaking filters, boosts halved and capped at ±6 dB.

### Tuning

![Tuning with Tilt at −3 dB and Body at +3 dB: the curve, and the sliders from Tilt to Edge](docs/screenshots/tuning.png)

Tuning pauses your music and plays the song chosen in the **Preview song** row on Attune's page, from its start, looping, through Attune's own filters with your calibration. With none chosen, it plays the song you were listening to, from where you were, and says so.

- The wheel moves between sliders. Centre takes one, the wheel steps it by 0.5 dB, and Centre or Return lets go.
- Play/Pause pauses the preview. `<` and `>` set the volume.
- When you leave, your music waits, paused where it was.

| Slider | Filter | Range |
|---|---|---|
| Calibration | Your calibration's strength | 0–100%, shown when you have one |
| Dark ↔ Bright | Low and high shelves at 1 kHz, opposite gains | ±3 dB |
| Rumble | Low shelf, 60 Hz | ±6 dB |
| Body | Peak, 120 Hz | ±6 dB |
| Clarity ↔ Warmth | Peak, 300 Hz | ±4 dB |
| Presence | Peak, 2 kHz | ±4 dB |
| Edge | Peak, 4 kHz | ±4 dB |
| Sibilance | Peak, 7 kHz | 0 to −9 dB |
| Air | High shelf, 10 kHz | ±4 dB |

## Files on the card

In `/mnt/mmc/.q2/apps/attune/`, or `/mnt/mmc/.attune/` before Q2 Pod 2.0.6:

| File | Holds |
|---|---|
| `profiles/<name>/tuning.txt` | A profile's Tuning slider values; its folder is named after it |
| `profiles/<name>/calib.txt` | Its calibration: date, strength, each band's result and any band not heard |
| `profiles/<name>/calib.txt.1` | The calibration before it |
| `profile.txt` | Which profile is in use |
| `preview.txt` | The path of your preview song (shared by all profiles) |
| `applied.txt` | The EQs Attune's Applies left on Pod, newest first (up to 64 KB), so a later Apply doesn't overwrite `before_attune.txt` with one of Attune's own |
| `attune.log` | A log of what Attune did, capped in size. The Q2 has no shell, so this is how to debug on the device: include it in bug reports. |

## Changelog

What changed in each version: [CHANGELOG.md](CHANGELOG.md).

## Building

Attune is C, cross-compiled for the Q2's MIPS CPU with clang and ld.lld, and linked against the Q2's own glibc, ALSA and FFmpeg 4.2 libraries.

You need clang, lld, make, zip and a host C compiler, plus curl, tar, dpkg-deb and unsquashfs for the sysroot. On Debian or Ubuntu (including WSL):

```sh
sudo apt install clang lld make zip curl dpkg squashfs-tools
tools/sysroot.sh    # once: the Q2's libraries from Q2 Pod 2.0.0, in ~/.cache/q2/sysroot
make                # builds dist/.attune/ and dist/attune.zip
```

`make` fetches FFmpeg 4.2's headers the first time (`tools/ffmpeg.sh`). Every download is pinned by its sha256.

### Tests

```sh
make check      # host checks under ASan and UBSan
make check-q2   # the Q2 build under qemu-mipsel, against Q2 Pod's own libraries
```

- `make check` covers the biquad maths against the RBJ cookbook, the preset text Pod's parser accepts, the slider mapping, the test signals, the staircases and solve (with a simulated listener), the calibration fit, the files on the card, the page protocol, and the hand-over with Pod (with a fake Pod).
- `make check-q2` needs `qemu-user` and `ffmpeg`. It previews test songs (FLAC, MP3, WavPack, 96 kHz FLAC, and MP3s that change channels or sample rate partway) through the Q2 build, checks the output's level against the EQ, its pitch, and that memory stays under 8 MB, then checks Calibrate's tones.

## Credits

- Calibrate is inspired by AudioDore's SoundEQ Dore; Tuning by HiBy's MSEB.
- `tools/sysroot.sh` is adapted from q2-ambient's, and `tools/ffmpeg.sh` from q2-videos'.
- Text is drawn with [stb_truetype](https://github.com/nothings/stb) (public domain) and the Q2's own font.

## License

GPL-3.0. See [LICENSE](LICENSE).
