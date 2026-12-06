# pitchcore

Pitch analysis, intonation assessment and natural-sounding pitch correction for solo violin
(viola, cello and voice presets too). Standalone C++17, no JUCE, no third-party dependencies.
Used by the Fermata engine (`Source/Engine/PitchService`) and the Practice view (`libs/practicecore`).

```cmake
add_subdirectory(libs/pitchcore)
target_link_libraries(myTarget PRIVATE pitchcore::pitchcore)
```

```cpp
#include <pitchcore/pitchcore.h>
using namespace pitchcore;

Analysis analysis = analyze(channels, numChannels, numSamples, sampleRate);   // AnalysisSettings::violin()
PitchEdit edit;                       // A = 441, adaptive targets on the player's reference
CorrectionCurve curve = buildCorrectionCurve(analysis, edit);
render(channels, numChannels, analysis, curve, 0, numSamples, dest);           // or PreparedRender for chunks
auto arrows = assessNotes(analysis, edit.settings.tuning, edit.settings.targets);  // out-of-tune suggestions
```

## What it does

| Stage | Header | Notes |
|---|---|---|
| Pitch tracking | `Analyzer.h` | Probabilistic YIN with an FFT difference function, sub-sample period refinement (windowed sinc), Viterbi HMM over 20-cent bins with fixed-lag decoding (bounded memory for hour-long takes), silence gate, harmonic refinement from upper partials (reduces the pull of the previous note's reverb), sub-octave check (a higher note ringing in the room can make the tracker lock an octave low). |
| Note segmentation | `Analyzer.h` | Works on a vibrato-free centre curve (cycle-synchronous averaging), so vibrato, slow drift and legato never split or merge notes. Bow-change re-articulations, repeated notes, glides. Per note: perceived centre, vibrato rate/depth, drift, confidence, `correctable` (false for double stops and unreliable notes). `splitNote` / `mergeWithNext` for the editor. |
| Targets | `NoteTargets.h`, `TargetModel.h` | Where each note *should* be. Adaptive (default): written note from the player's reference, key estimated from the notes with modulations (or set by the user), spelling from the key, then one least-squares solve over melodic (expressive) interval sizes, just intervals between simultaneous notes, open-string resonance and scale-degree tendencies (raised leading tones), starting from A = 441. With `followPlayer` (default) targets ride on the player's own slowly drifting reference, so notes are judged and corrected against each other rather than against a fixed A. Fixed: any `Tuning` (equal, Pythagorean, just, meantone, Werckmeister, Kirnberger, Vallotti, Young, Scala). |
| Intonation | `Intonation.h`, `NoteTargets.h` | One rule for the editor arrows and the Practice view: in tune <= 8 c, noticeable <= 20 c, clearly out above, uncertain for short or low-confidence notes (tolerance widens for short notes). Summaries by pitch class, register and time window with a `systematic` flag. |
| Correction | `Correction.h` | Per-frame curve: note centres move by `amount` toward the target, natural vibrato kept (`vibratoScale` 0..2), optional drift flattening, raised-cosine transitions between legato notes, hold/ramp into rests, per-note overrides keyed by sample range (survive re-analysis). |
| Rendering | `Renderer.h` | Pitch-synchronous overlap-add driven by the analysis, formants (violin body resonances) preserved, optional formant shift, identical edit on every channel. |
| Storage | `Serialization.h` | Analysis as JSON or compact binary (20 bytes/frame); `PitchEdit` as JSON (session PITCH node). Locale independent. |

## Guarantees

- Rendering is offline, length-preserving and sample-aligned with zero latency; same channel count.
- Any sub-range renders bit-identically to the same samples of a full render. `changedRange`
  says what to re-render after an edit. `requiredSourceRange` + `renderFromWindow` / `PreparedRender`
  render from a window of the source (output range plus under 10 ms with the violin preset), also
  bit-identical, so long takes can be streamed in chunks; `PreparedRender` computes the pitch marks
  once (about 45 ms per 20 minutes) and renders chunks in parallel.
- Where the correction is zero, output equals input exactly.
- `analyze`, `buildCorrectionCurve` and `render` are pure and thread-safe; long calls take a
  progress callback that can cancel (throws `Cancelled`).
- Cost (one core, stereo 44.1 kHz): analysis about 25x real time; correction curve 75 ms for a
  19.4-minute take (5 ms when `DetectedTargets` are cached across per-note edits); render about
  300x real time.

## Validation

`tests/` (Catch2, 63 cases) use synthetic violin tones with exact ground truth: additive bowed-string
source, natural vibrato with jitter, body resonances, bow noise, hall reverb, stereo microphones and
noise. Highlights: sine pitch error below 0.3 c; reverberant stereo violin median error below 4 c
with no more than 1 % gross errors; corrected notes land within 2.5 c of target with vibrato kept;
body resonances stay within 2 dB at 1-6 kHz while pitch moves; bit-exact chunked rendering.

Real recordings: the Bach Violin Dataset (Dong et al. 2022, Zenodo 6050245; professional recordings
with scores and estimated score alignments; not committed) checked with `pitchcore-cli`:

| Recording | Notes | Pitch matches score | Octave errors | Key found | Median deviation from targets: adaptive / equal / Pythagorean |
|---|---|---|---|---|---|
| John Garner, BWV 1002 Double (Allemanda) | 760 | 90.4 % | 3.4 % | B minor | 6.3 / 7.4 / 8.1 c |
| John Garner, BWV 1002 Double (Presto) | 1336 | 81.1 % | 4.3 % | B minor | 7.9 / 10.5 / 15.8 c |
| John Garner, BWV 1002 Tempo di Borea Double | 714 | 86.5 % | 3.5 % | B minor | 6.4 / 7.2 / 8.7 c |
| Karen Gomyo, BWV 1006 Preludio | 1635 | 83.7 % | 3.7 % | E major | 4.9 / 6.1 / 8.5 c |

"Pitch matches score" compares the median pitch in the middle of each aligned score note with the
written note, so errors of the estimated alignment count against it. The adaptive targets fit how
these players actually tune better than equal temperament in every case, and much better than
Pythagorean. Correcting the Preludio and the Sarabande Double at default settings brings the median
deviation of reliable notes from 4.6-6.2 c to 0.6 c (90th percentile from 17 c to under 2 c), with
the level unchanged (-0.01 dB) and note timing kept.

## Command-line tool

```
pitchcore-cli analyze take.wav [--json analysis.json] [--report notes.json]
pitchcore-cli correct take.wav out.wav [--amount 1] [--vibrato 1] [--drift 0] [--ref 441]
              [--temperament adaptive|equal|pythagorean|...] [--key "D major"] [--lock] [--piano]
```

Prints keys, per-note target, played pitch, relative and absolute deviation, the player's reference,
vibrato, confidence and an arrow, then trends by note name. Built when pitchcore is the top-level
project (`-DPITCHCORE_BUILD_TOOLS=ON` otherwise).

## Known limitations

- Double stops and chords: detected and marked not correctable (the tracker follows one voice); the
  Practice view assesses them from the score.
- In a very reverberant hall a note boundary can be reported up to ~50 ms late while the previous
  note still dominates the room.
- About 3-4 % of notes in reverberant recordings of fast passages are still tracked an octave off
  when a ringing earlier note makes the waveform genuinely ambiguous.
- Within a corrected legato phrase, grains may sit up to half a period from their original
  position (inaudible; there is no timing drift).
