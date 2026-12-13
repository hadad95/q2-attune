# Attune: a personal sound tuner for Q2 Pod

A Q2 Pod card app that tunes the Q2's EQ to your ears and your IEMs in two steps:

1. **Calibrate**: a short listening test, inspired by AudioDore's SoundEQ Dore. You compare the loudness of sine tones across the treble against a reference, and the app turns your answers into a correction EQ for this IEM in your ears.
2. **Tuning**: perceptual sliders, inspired by HiBy's MSEB. You adjust words (bright/dark, warmth, presence, air) instead of frequencies, and hear the change live: Attune takes the sound and plays a preview song you choose through its own filters, so Pod's EQ is only written once, on Apply.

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
  - `player=1`: the page reads the player's state (the song playing, to offer as the preview song), and Tuning and Calibrate pause the player before taking the sound (below).
  - `audio=2`: its full-screen runs can take the sound, for calibration and for Tuning's preview, and give it back. Without the sound, music keeps playing in Pod's player.
  - Runs as user 1000. No `root=1`.
- **Page:** a list Pod draws, served by the app over the Q2SPOT/1 protocol on `/tmp/q2-attune.browse.sock`.
- **`screen` rows:** run the app's binary full screen, with the wheel, keys and touches as datagrams on `/tmp/q2-attune.input.sock`. `Q2_URI` and `Q2_CONTEXT` tell the run which row started it. `Q2_POPUP` gives the theme's colours. Send `screen` rows only when the caps file lists `screen`.
- **Sound in a screen run:** with `audio=2`, the run takes the output while calibrating. It receives the device (`plughw:0,0`, `plug:bluealsa`, or a USB DAC's card) and handles the volume through `/tmp/q2-attune.volume`. Read the exact take-and-give-back protocol in internals (Card games), and check the caps word for it (`audio2`).
- **EQ (`eq` caps word):** write `/tmp/q2-attune.eq` whole (temp file plus rename) with a new seq on line 1, then `get`, `on`, `off`, or an Equalizer APO preset of up to 16 KB. The answer is `/tmp/q2-attune.eq.done`, `<seq> ok` followed by the mode and the current PEQ as text, or `<seq> error <why>`.
  - Send one request at a time and wait for its answer.
  - Pod's PEQ takes up to 30 bands of `PK`, `LSC` and `HSC`, a preamp (Auto when there's no `Preamp:` line), and per-channel sections (`Channel: L`, `Channel: R`, `Channel: all`).
  - It keeps a separate PEQ for each output (EQ per Output). A preset applies to the output that's playing.
- **Player state (`player=1`, caps word `player`):** `/tmp/q2-player` gives Tuning the song to preview: its card path, title, artist, `status`, `sec` (seconds into the track) and `cuestart`/`cueend` (ms).
- **Card EQ folder:** `/mnt/mmc/EQ`, where Pod imports presets from. Saved profiles go there as `.txt`.
- **Decoding:** Tuning decodes the preview song, a file on the card, with the Q2's own FFmpeg 4.2 libraries, as q2-videos does. Calibration generates its own signals.

Check the device's `/tmp/q2-addon.caps` for `eq` and `screen`, and for the audio word, before each feature. Show a clear "needs newer Q2 Pod" page when one is missing.

## The app's pages

The main page is a list:
- **Profile**: the profile in use, one per IEM; it opens the Profiles list: each profile ("In use", and its calibration date), pressed to use it; **New profile** (named in Q2 Pod's T9 box, a `field` row; "Profile N" without the `field` word); **Rename** and **Delete** (pressed twice) for the one in use. Calibrate, Tuning, Reset, Apply and Save act on the profile in use.
- **Calibrate**: a `screen` row that starts the test for the profile in use.
- **Reset calibration** (only with one): Tuning and Apply go on without it; it's kept as `calib.txt.1`, the calibration before.
- **Preview song**: a list of the card's folders and songs, to pick the song Tuning plays.
- **Tuning**: a `screen` row that opens the slider editor.
- **Apply** (writes the preset to Pod's EQ, once), **Save to EQ folder**. No Revert: nothing reaches Pod's EQ before Apply. Apply keeps what it replaces: it asks Pod's EQ first, and when that PEQ isn't one Attune's Applies left (`.attune/applied.txt` lists them, as Pod can keep an EQ per output) and has a filter, saves it to the card's `EQ/before_attune.txt`, which Pod's EQ page can import to go back. Only then is the preset sent; if it can't be saved, Pod's EQ is left as it was. One file, whichever output it came from: the latest PEQ that wasn't Attune's.
- **About**: credits AudioDore and HiBy MSEB as inspiration.

The page shows Pod's current EQ, read with `get`.

## Tuning: the sliders

Named Voice at first, then briefly Tone; renamed Tuning throughout (`src/tuning.c`, the screen row's uri `tuning`, the slider file `tuning.txt`).

These eight sliders are starting values. They will be tuned by ear on the Q2, so treat every number as provisional and keep them in one table in the code. Widened so far: Body from ±4 to ±6 dB (fuller mid-bass), Sibilance from −6 to −9 dB (an IEM's sibilance peak is often 6 to 10 dB); boosts cost volume, as the Auto preamp lowers the whole preset by the largest one, so the rest stay narrow.

| Slider | Filter | Range |
|---|---|---|
| Tilt (Dark ↔ Bright) | LSC 1 kHz and HSC 1 kHz pair, opposite gains, Q 0.5 | ±3 dB at the ends |
| Rumble | LSC 60 Hz, Q 0.7 | ±6 dB |
| Body | PK 120 Hz, Q 1.0 | ±6 dB |
| Clarity ↔ Warmth | PK 300 Hz, Q 1.0 | ±4 dB (cut is clearer, boost warmer) |
| Presence | PK 2 kHz, Q 1.0 | ±4 dB |
| Edge | PK 4 kHz, Q 1.4 | ±4 dB |
| Sibilance | PK 7 kHz, Q 3.0 | 0 to −9 dB (cut only) |
| Air | HSC 10 kHz, Q 0.7 | ±4 dB |

- The wheel moves between sliders. Centre takes one, the wheel then steps it 0.5 dB, and Centre or Return releases it.
- The **Preview song** row on the page picks the song Tuning plays: the card's folders and songs, with "Use the song playing now" at the top when a card song is playing. Without one, Tuning plays the card song that was playing or paused, from where it was and within its track (a CUE track's bounds from `/tmp/q2-player`'s `sec`, `cuestart` and `cueend`), and a pop-up says so ("Tuning with the song that was playing"). With neither, Tuning asks you to choose one there; it still takes the sound (pausing the music), so Play/Pause can't start Pod's music unfiltered.
- Tuning pauses Pod's music (a `pause` through `player=1`), takes the sound (`audio=2`) and plays the preview song from its start (the song that was playing: from its place), round again at its end, through Attune's own biquads (calibration plus Tuning's sliders). It starts by itself, and Play/Pause pauses only it. Every change updates the filters on the next audio buffer.
- Leaving Tuning: Apply writes the preset to Pod's EQ (one `.eq` request) and Save writes the `.txt`; then the sound goes back and Pod's music waits, paused where it was (it was paused before the take, and Pod gives back a paused queue paused). A crash or Return held changes nothing: Pod gives the sound back itself.
- Why not live Pod EQ writes: each `.eq` request is a full Apply, read every 500 ms and fsynced to `/mnt/data`, and a crash mid-edit would leave it changed.
- A small curve preview of the combined response is drawn from the same biquad math the tests check.
- Out of scope: MSEB's dynamics and spatial controls. Pod's EQ is filters only.

## Calibrate: the listening test

Before the test:
- Ask for a quiet room, a fixed comfortable volume and the IEM seated as usual.
- Take the sound (`audio=2`) and keep the level modest. Cap every test signal's peak, and never exceed the user's Maximum volume.

Signals, generated in the app:
- Tones: a sine at each band's centre with a gentle warble (±1.5%, five times a second) and a trace of noise in a narrow band about it (Q 10, −30 dB; −14 dB muffled the tone), the same each time. Steady and clear to judge, yet no single narrow dip decides a band. Tried before: third-octave pink noise (too hard to compare), a ±5% warble (wavered through the IEM's peaks and dips), a pure sine. AudioDore's test, read for comparison, uses a similar gentle warble with narrow noise, and much louder tones.
- 500 ms bursts with 10 ms raised-cosine ramps and 150 ms gaps.
- The reference plays at −18 dBFS RMS, loud enough to judge at a normal listening volume (−30 dBFS first proved too quiet). The test band ranges from −12 to +12 dB around it, and every sample stays within −0.5 dBFS (the tone's peak is at most 1.85 times its RMS).

Bands:
- Phase 1 covers the treble: 2, 2.5, 3.15, 4, 5, 6.3, 8, 10 and 12.5 kHz, where fit and insertion depth vary most. 16 kHz was dropped: the user could barely hear it, so it was judged quieter however well the IEM played it, and became a boost. A `calib.txt` from before still loads, its 16 kHz left out.
- The reference is a 1 kHz band at a fixed level.
- Bass and mids can come later as an option.

Comparisons (12), so that no judgement spans more than an octave except a few anchors:
- Each band against its neighbour below (2.5 kHz against 2 kHz, … 12.5 kHz against 10 kHz), and 2 kHz against the 1 kHz reference: easy judgements, a third of an octave apart.
- 4, 8 and 10 kHz against 1 kHz as well, so the chain of neighbours can't drift (10 rather than 12.5 kHz: as close in simulation, and easier to hear). These count half in the solve, being harder judgements.
- Each band's match against 1 kHz is solved from all 12 results together by weighted least squares, so one misjudged comparison is outvoted rather than carried up the chain.
- A band the listener can't hear (with age, or with IEMs that roll off) is answered "quieter" every time: its comparison climbs to +9 dB or more without any other answer. It's marked **not heard**, its comparisons are left out of the solve, and it stays at 0 dB, uncorrected. Otherwise it would become a boost of up to +6 dB, and the Auto preamp would turn the whole song down by as much. The result screen names it ("12.5 kHz couldn't be judged: left as it is"), and `calib.txt` keeps it (`unheard=12699`). A real dip of 9 dB or more at a band looks the same, and is left uncorrected too.

Each trial:
- Each comparison plays once by itself, half a second after the test starts or the last answer: what it's against at the reference level, a 150 ms gap, then the test band. Play/Pause replays it. Lights show which is sounding. Nothing plays on the first screen until asked.
- `<` says the test was quieter, Centre the same, `>` louder. An answer counts only after the pair has been heard.
- Each comparison looks for two edges: where the test stops sounding louder, and where it stops sounding quieter. The match is their middle. It starts about 6 dB out (5 to 7) on a random side and moves in by 3 dB while the answer stays clear, or out by 3 dB until it is; the edge is halfway between the two levels where the answer changed. Then the same from the other side. When one move goes straight from louder to quieter, both edges are in it, and one more answer halfway settles it. No level is shown.
- Why not end on "Same", as before (and as AudioDore's "Equal" does): differences of a few dB can be too small to hear, so the first "Same" came at whatever level the comparison happened to start at, and "Same" to everything gave a random EQ. The middle of the edges doesn't depend on how wide "Same" is.
- A comparison with no difference heard even 12 dB either way is left out, and a band with no other comparison stays at 0 dB, like one not heard.
- The comparisons are interleaved at random, never the same one twice running while others remain. About 55 to 60 answers in all, about 5 minutes.
- How close it gets, in simulation (`make check`), with a listener whose every answer is off by a random amount (a normal spread, 1.5 dB standard deviation): about 57 answers, 1.2 dB typical error a band, the session's worst band about 2 dB off. With steadier answers (1 dB), about 0.9 dB a band whether "Same" covers 0.75 dB or 4 dB; ending on "Same" went from 0.9 to 2.5 dB over that range. The listener, not the rules, sets the limit.
- On the first screen, Play/Pause (or the row) plays the reference alone, and `<` and `>` set the Q2's volume (with a volume box on screen); the volume stays as it is during the test, and is put back to what it was when Calibrate opened before the sound goes back, so the music doesn't return at the tones' level.

Turning answers into EQ:
- Each band's match is an offset. A band that sounds too loud gets cut.
- Smooth across neighbouring bands (1-2-1), halve boosts (prefer cuts), and cap the correction at ±6 dB.
- Fit at most 8 PK filters to the smoothed curve from 1 to 12.5 kHz, greedily, to within 0.5 dB, verified by computing the filters' combined response.
- Stored as `calib.txt` in `.attune/` (the answers and the strength; the filters are fitted again when it's read). The calibration before it stays as `calib.txt.1`, for the result's comparison and for Discard.
- Preamp stays Auto.

Strength:
- The calibration applies at a **Strength** from 0 to 100%, defaulting to 50%, in 10% steps. It scales the fitted filters' gains, and is set on the result screen and in Tuning's Calibration row (heard on the song). The result screen also has **Apply to Pod's EQ**, which sends the same preset as the page's Apply (the calibration at its strength, then the profile's Tuning sliders), so the user needn't go back to the page.
- Equal-loudness matching of noise bands is not a proven target, so it stays adjustable.
- Don't present it as a hearing test or anything medical.

Later, as an option: calibrate each ear separately, using Pod's `Channel: L` and `Channel: R` sections.

## Profiles and storage

- One profile per IEM, up to 20: a folder `/mnt/mmc/.attune/profiles/<name>/`, named as the profile is (so the card reads plainly in a reader), holding `tuning.txt` (the sliders), `calib.txt` (the calibration's matches and strength; the filters are fitted again when read) and `calib.txt.1` (the one before). `profile.txt` names the one in use. With none, "Default" is made, taking any files an earlier version left in `.attune/`. Rename moves the folder (a change of case alone through a temporary name, as FAT takes the two for one); Delete removes Attune's files and the folder, and leaves a folder holding anything else.
- Names: at most 40 bytes, cut on a character, without FAT's forbidden characters or `%` (`/ \ : * ? " < > | %` become `-`), control characters or a leading dot, and unique, case aside (" 2" added). A name from the page is used only when it is exactly a clean profile name, so no request can reach outside `profiles/`.
- Exported as Equalizer APO text to `/mnt/mmc/EQ/Attune - <name>.txt`, one file per profile.
- A full card (under 256 KB free): Calibrate won't start a test, a new calibration is written whole before the one before is moved aside (so a failed write keeps the one in use), and every failed write says the card is full.
- The full-screen runs take their colours from the theme's pop-ups (`Q2_POPUP`: background, the title's ink as text, the pick as accent), in dark and light alike, and keep them readable whatever they are: greys are mixed from the background toward the text until they reach WCAG contrast (hints 7:1, the dimmest text 4.5:1, on the background, a selected row and a box), the accent is deepened until it shows (3:1), and the text on it is the theme's, black or white, whichever reads (4.5:1). `make check` runs every theme in both modes, built as Pod's `popup_env` and Light Mode flip make them.
- The combined preset stays within 20 bands.
- A log goes to `/mnt/mmc/.attune/attune.log`, covering start, caps, EQ requests and answers (Pod's whole PEQ only for an Apply's answer; a page's read is one line), and errors, capped in size. The Q2 has no shell on release firmware, so this log is the only way to debug on the device.

## Stack and testing

- **Language (decided in phase 0):** C, built as q2-videos and q2-groovebox are: clang for mipsel hard-float (`-mfp64 -mnan=2008`), ld.lld, linked dynamically against the Q2's glibc 2.28, libasound and (Tuning) FFmpeg 4.2, from a sysroot made by `tools/sysroot.sh` out of Q2 Pod 2.0.0's rootfs. Go is out: a static Go binary can't open `plug:bluealsa`. Text is drawn with stb_truetype and the font from the Q2's rootfs. License GPL-3.0, reusing q2-videos' and q2-groovebox's code.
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
2. **Tuning.** The full-screen slider editor, the preview (taking the sound, decoding the card song, Attune's own filters), the curve preview, Apply and Save to EQ folder. Done when sliders change the sound live on the preview song, Pod's music waits paused afterwards, and the saved `.txt` imports in Pod's EQ page.
3. **Calibrate.** Signal generation, taking and giving back the sound, the matching UI, the fit and strength. Done when a full session produces a sensible, repeatable correction (two sessions on the same IEM agreeing within about 2 dB per band), and Pod's music waits paused afterwards, as after Tuning.
4. **Profiles and polish.** Per-IEM profiles, theme colours from `Q2_POPUP`, the About page, handling for missing caps and full cards. No icon: Library → Apps rows show none.
5. **Release.** A GitHub release zip that packs `.attune/q2-attune` and its files, with a version tag on every release (never `latest`), plus a README with credits. Listing it in Pod's `sources.list` and `docs/apps.md` is a pull request the user opens themselves.

## Open questions

- Should Strength default to 50% or 100%? Decide after phase 3 testing.
- Equal loudness against 1 kHz is used as the target as is: an IEM that sounds neutral can still match several dB away from 0 in the treble, as the ear's own equal-loudness curves differ by frequency. If results come out consistently bright or dark, consider a target curve (or a different reference) before tuning Strength.
- Does Tilt pivot at 1 kHz, or at 500 Hz to 2 kHz? Decide by ear.
- Calibrating each ear separately: decided later than phase 3 (both ears together first).
