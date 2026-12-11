# Attune: a personal sound tuner for Q2 Pod

A Q2 Pod card app that tunes the Q2's EQ to your ears and your IEMs in two steps:

1. **Calibrate**: a short listening test, inspired by AudioDore's SoundEQ Dore. You match the loudness of narrow noise bands against a reference, and the app turns your answers into a correction EQ for this IEM in your ears.
2. **Voice**: perceptual sliders, inspired by HiBy's MSEB. You adjust words (bright/dark, warmth, presence, air) instead of frequencies, and hear the change live: Attune takes the sound and plays the song Pod was playing through its own filters, so Pod's EQ is only written once, on Apply.

The result is one PEQ preset, applied through Pod's own EQ and saved to the card.

**Not a replica.** Attune uses its own slider set, names, filter mappings, test procedure and UI. It copies no HiBy or AudioDore text, names or visuals. "Inspired by" is credited in the README.

Repo `q2-attune`, app id `attune`, card folder `.attune/`, binary `q2-attune` (the App Store rule: the id is the repo name without `q2-`, in lower case).

## Working rules for this project

- Never open a pull request, on any repo, unless the user asks for one explicitly.
- Commit messages carry no Claude session link (no `Claude-Session:` trailer).
- Ask the user before creating a branch, and suggest a name.
- Ask before adding a script, tool or dependency that this plan doesn't name.
- Work phase by phase. At the end of each phase, stop with a short report: what works, what was tested on the Q2, and open questions.
- Keep it small. Reuse Pod's interfaces rather than building parallel ones: no helper processes, extra daemons or CI steps unless a phase needs them.
- When graphify-out/graph.json exists in a repo, run `graphify query` before grepping it.

## What Pod gives a card app

These are from Pod main (`2.0.0 beta 1`). Re-read the sources before relying on any detail: `docs/librespot.md` (the card app API) and `docs/internals.md` (sections Card apps, Q2 Shelf / Card games, EQ, EQ per Output).

- **Manifest `q2app`:**
  - `name=Attune`
  - `row=library`: listed in Library → Apps.
  - `wifi=0`: it never needs the network.
  - `player=1`: Voice reads the player's state (below).
  - `audio=2`: its full-screen runs can take the sound, for calibration and for Voice's preview, and give it back. Without the sound, music keeps playing in Pod's player.
  - Runs as user 1000. No `root=1`.
- **Page:** a list Pod draws, served by the app over the Q2SPOT/1 protocol on `/tmp/q2-attune.browse.sock`.
- **`screen` rows:** run the app's binary full screen, with the wheel, keys and touches as datagrams on `/tmp/q2-attune.input.sock`. `Q2_URI` and `Q2_CONTEXT` tell the run which row started it. `Q2_POPUP` gives the theme's colours. Send `screen` rows only when the caps file lists `screen`.
- **Sound in a screen run:** with `audio=2`, the run takes the output while calibrating. It receives the device (`plughw:0,0`, `plug:bluealsa`, or a USB DAC's card) and handles the volume through `/tmp/q2-attune.volume`. Read the exact take-and-give-back protocol in internals (Card games), and check the caps word for it (`audio2`).
- **EQ (`eq` caps word):** write `/tmp/q2-attune.eq` whole (temp file plus rename) with a new seq on line 1, then `get`, `on`, `off`, or an Equalizer APO preset of up to 16 KB. The answer is `/tmp/q2-attune.eq.done`, `<seq> ok` followed by the mode and the current PEQ as text, or `<seq> error <why>`.
  - Send one request at a time and wait for its answer.
  - Pod's PEQ takes up to 30 bands of `PK`, `LSC` and `HSC`, a preamp (Auto when there's no `Preamp:` line), and per-channel sections (`Channel: L`, `Channel: R`, `Channel: all`).
  - It keeps a separate PEQ for each output (EQ per Output). A preset applies to the output that's playing.
- **Player state (`player=1`, caps word `player`):** `/tmp/q2-player` gives Voice the song to preview: its card path, title, artist, `status`, `sec` (seconds into the track) and `cuestart`/`cueend` (ms).
- **Card EQ folder:** `/mnt/mmc/EQ`, where Pod imports presets from. Saved profiles go there as `.txt`.
- **Decoding:** Voice decodes the card song that was playing (`/tmp/q2-playing`, caps word `playing`) with the Q2's own FFmpeg 4.2 libraries, as q2-videos does. Calibration generates its own signals.

Check the device's `/tmp/q2-addon.caps` for `eq` and `screen`, and for the audio word, before each feature. Show a clear "needs newer Q2 Pod" page when one is missing.

## The app's pages

The main page is a list:
- **Profiles**: one per IEM. Each lists its calibration date and strength, and its voicing.
- **Calibrate**: a `screen` row that starts the test for the selected profile.
- **Voice**: a `screen` row that opens the slider editor.
- **Apply** (writes the preset to Pod's EQ, once), **Save to EQ folder**. No Revert: nothing reaches Pod's EQ before Apply.
- **About**: credits AudioDore and HiBy MSEB as inspiration.

The page shows Pod's current EQ, read with `get`.

## Voice: the sliders

These eight sliders are starting values. They will be tuned by ear on the Q2, so treat every number as provisional and keep them in one table in the code.

| Slider | Filter | Range |
|---|---|---|
| Tilt (Dark ↔ Bright) | LSC 1 kHz and HSC 1 kHz pair, opposite gains, Q 0.5 | ±3 dB at the ends |
| Rumble | LSC 60 Hz, Q 0.7 | ±6 dB |
| Body | PK 120 Hz, Q 1.0 | ±4 dB |
| Warmth ↔ Clarity | PK 300 Hz, Q 1.0 | ±4 dB (cut is clearer) |
| Presence | PK 2 kHz, Q 1.0 | ±4 dB |
| Edge | PK 4 kHz, Q 1.4 | ±4 dB |
| Sibilance | PK 7 kHz, Q 3.0 | 0 to −6 dB (cut only) |
| Air | HSC 10 kHz, Q 0.7 | ±4 dB |

- The wheel moves between sliders. Centre takes one, the wheel then steps it 0.5 dB, and Centre or Return releases it.
- Voice takes the sound (`audio=2`) and plays the song Pod was playing, from where it was, through Attune's own biquads (calibration plus voicing). Every change updates the filters on the next audio buffer. A song not on the card (Spotify, a stream) is previewed with a built-in sample instead.
- Leaving Voice: Apply writes the preset to Pod's EQ (one `.eq` request) and Save writes the `.txt`; then the sound goes back and the music resumes. A crash or Return held changes nothing: Pod gives the sound back itself.
- Why not live Pod EQ writes: each `.eq` request is a full Apply, read every 500 ms and fsynced to `/mnt/data`, and a crash mid-edit would leave it changed.
- A small curve preview of the combined response is drawn from the same biquad math the tests check.
- Out of scope: MSEB's dynamics and spatial controls. Pod's EQ is filters only.

## Calibrate: the listening test

Before the test:
- Ask for a quiet room, a fixed comfortable volume and the IEM seated as usual.
- Take the sound (`audio=2`) and keep the level modest. Cap every test signal's peak, and never exceed the user's Maximum volume.

Signals, generated in the app:
- Third-octave bands of pink noise.
- 500 ms bursts with 10 ms raised-cosine ramps and 150 ms gaps.

Bands:
- Phase 1 covers the treble: 2, 2.5, 3.15, 4, 5, 6.3, 8, 10, 12.5 and 16 kHz, where fit and insertion depth vary most.
- The reference is a 1 kHz band at a fixed level.
- Bass and mids can come later as an option.

Each trial:
- The app alternates reference and test bursts.
- The wheel changes the test band's level in 0.5 dB steps, and Centre accepts when the two sound equally loud.
- Each band starts at a random offset of ±6 dB, to avoid anchoring.
- Every band is matched twice, in shuffled order. If the two answers differ by more than 3 dB, that band is asked a third time and the median is used.
- A session should take under 10 minutes and can be paused.

Turning answers into EQ:
- Each band's match is an offset. A band that sounds too loud gets cut.
- Smooth across neighbouring bands, cap the correction at ±6 dB and prefer cuts.
- Fit at most 8 PK filters to the smoothed curve, greedily, verified by computing the filters' combined response.
- Preamp stays Auto.

Strength:
- The calibration applies at a **Strength** from 0 to 100%, defaulting to 50%.
- Equal-loudness matching of noise bands is not a proven target, so it stays adjustable.
- Don't present it as a hearing test or anything medical.

Later, as an option: calibrate each ear separately, using Pod's `Channel: L` and `Channel: R` sections.

## Profiles and storage

- One profile per IEM: the name, the calibration's answers and fitted filters, the strength and the slider values.
- Stored as JSON (or similar) in `/mnt/mmc/.attune/profiles/`, and exported as Equalizer APO text to `/mnt/mmc/EQ/Attune - <name>.txt`.
- The combined preset stays within 20 bands.
- A log goes to `/mnt/mmc/.attune/attune.log`, covering start, caps, EQ requests and answers, and errors, capped in size. The Q2 has no shell on release firmware, so this log is the only way to debug on the device.

## Stack and testing

- **Language (decided in phase 0):** C, built as q2-videos and q2-groovebox are: clang for mipsel hard-float (`-mfp64 -mnan=2008`), ld.lld, linked dynamically against the Q2's glibc 2.28, libasound and (Voice) FFmpeg 4.2, from a sysroot made by `tools/sysroot.sh` out of Q2 Pod 2.0.0's rootfs. Go is out: a static Go binary can't open `plug:bluealsa`. Text is drawn with stb_truetype and the font from the Q2's rootfs. License GPL-3.0, reusing q2-videos' and q2-groovebox's code.
- **Host tests:**
  - biquad coefficients and responses, against the RBJ cookbook formulas;
  - preset text that Pod's parser rules accept: `Filter N: ON PK Fc <Hz> Hz Gain <dB> dB Q <q>`, at most 30 bands, 16 KB;
  - the slider-to-filter mapping;
  - the calibration fit, on synthetic answers;
  - the preview filters matching the preset text Apply sends (same bands, same response).
- **On the device:** the new Q2 runs release Q2 Pod firmware, and must not get dev firmware builds. A card app isn't one. Develop in WSL with the repos in the Linux filesystem, not `/mnt/c`. Install by copying `.attune/` to the card through a reader or USB storage mode, which appears at `/mnt/<drive>` in WSL. Read `attune.log` from the card.

## Phases

0. **Investigate (no code).** Read the Pod docs above and one full-screen card app's source. Confirm the screen-row and `audio=2` take/give-back protocols, how `run` launchers are written (copy the app to `/tmp`, restart loop, pid file `/tmp/q2-attune`), and the caps file on the Q2, which the user reads off the device. Report back: the chosen stack, any protocol surprises, anything this plan gets wrong.
1. **Skeleton.** `q2app`, `run`, the main page over Q2SPOT/1 with placeholder rows, the log, and EQ `get` shown on the page. Done when it shows in Library → Apps on the Q2 and the page shows Pod's current EQ.
2. **Voice.** The full-screen slider editor, the preview (taking the sound, decoding the card song, Attune's own filters), the curve preview, Apply and Save to EQ folder. Done when sliders change the sound live on the song that was playing, the music resumes afterwards, and the saved `.txt` imports in Pod's EQ page.
3. **Calibrate.** Signal generation, taking and giving back the sound, the matching UI, the fit and strength. Done when a full session produces a sensible, repeatable correction (two sessions on the same IEM agreeing within about 2 dB per band), and the music resumes afterwards.
4. **Profiles and polish.** Per-IEM profiles, theme colours from `Q2_POPUP`, an icon, the About page, handling for missing caps and full cards.
5. **Release.** A GitHub release zip that packs `.attune/q2-attune` and its files, with a version tag on every release (never `latest`), plus a README with credits. Listing it in Pod's `sources.list` and `docs/apps.md` is a pull request the user opens themselves.

## Open questions

- Should Strength default to 50% or 100%? Decide after phase 3 testing.
- Does Tilt pivot at 1 kHz, or at 500 Hz to 2 kHz? Decide by ear.
- Calibrating each ear separately: decided later than phase 3 (both ears together first).
