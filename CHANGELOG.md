# Changelog

- **1.1.1**:
  - Calibrate: the screen is redrawn only when something on it changes, so the test works the Q2 less. The **Reference** and **Test** lights follow the sound more closely.
  - Tuning: the curve and each step of a slider take about a third of the work to compute. The sound is the same.
- **1.1.0**:
  - Calibrate: a band you can't hear, often 16 kHz, is left as it is, and the result screen names it. Before, it became a boost, which also turned the whole song down.
  - Calibrate: **Apply to Pod's EQ** is on the result screen, so you don't have to go back to Attune's page. A note there says whether the calibration is on Pod's EQ yet.
  - Tuning: with no preview song chosen, it plays the song you were listening to, from where you were, and says so. Before, it played nothing.
  - Apply: the EQ it replaces on Pod, if it isn't Attune's, is saved first as `EQ/before_attune.txt` on the card. Pod's EQ page can import it to go back. If it can't be saved, Pod's EQ stays as it was.
  - Tuning: the curve and each step of a slider are computed faster.
  - Profiles: the list opens faster when several profiles have a calibration.
  - Log: `attune.log` fills more slowly. It has Pod's whole EQ only when you apply.
- **1.0.0**: The first release, for Q2 Pod 2.0.0 or later.
  - Calibrate: a listening test of about 4 minutes. You compare the loudness of tones from 2 to 16 kHz, and Attune makes a correction for your IEMs in your ears, at the **Strength** you choose.
  - Tuning: eight sliders named for what you hear, from **Dark ↔ Bright** to **Air**, heard live on a song you choose.
  - Profiles: one per IEM, each with its own calibration and sliders. Add, rename, switch and delete them on Attune's page.
  - Apply: sends your calibration and Tuning to Pod's EQ as one preset. **Save to EQ folder** writes it to the card's `EQ` folder instead, for Pod's EQ page to import.
  - Display: Attune's screens follow your theme's colours, light or dark.
