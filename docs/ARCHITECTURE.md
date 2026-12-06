# Architecture

## Threads and ownership

```
UI (message thread) ──EditOps──▶ Session (ValueTree + UndoManager) ──listener──▶ AudioEngine
                                                                       │ builds immutable RenderGraph
                                                                       ▼
                                   audio thread: Mixer ◀── hazard-pointer swap, never locks/allocates
                                        │  reads memory-mapped WAV (pages touched ahead by the prefetch thread)
                                        ▼
                     device out ◀── master meters, BS.1770 loudness
                     device in  ──▶ input meters ──▶ ThreadedWriter FIFO ──▶ disk thread (WAV, header flushed every 2 s)
```

- **Session** (`Source/Engine/Session.h`) is the document. Every change goes through **EditOps**, so it is undoable
  and named. The engine and UI listen to the same ValueTree.
- **Lanes**: lane 0 of a track is the audible comp; lanes 1+ keep every record pass (take numbers).
- **Overlaps**: "top wins". A clip hides what is under it except inside its fades, where the material underneath
  gets the complementary gain, so a fade over an overlap is a crossfade (equal-power or constant-amplitude).
- **Mixer** is shared by playback and export, so an export always matches what you heard.
- **Sources** are WAV files inside the project folder; imports are converted on the way in. Paths are stored
  relative to the project, so a project folder moves between macOS and Windows unchanged.

## Project folder

```
My Session/
  My Session.fermata          XML session (format version 1)
  My Session.fermata.autosave written every minute while there are unsaved changes
  Audio/                      recorded and imported WAV files
  Audio/Pitch/                pitch-corrected renders (a cache: re-rendered if deleted)
  Peaks/                      waveform caches (safe to delete)
  Analysis/                   pitch analysis caches (safe to delete)
  Scores/                     MusicXML scores imported for the Practice view
  Practice/                   practice reports (<score>/<take>-<uid>.json) and history.jsonl
```

## Pitch correction

`PitchService` (`Source/Engine/PitchService.h`) connects the `pitchcore` library to sessions. It is compiled
in when `libs/pitchcore` is present (`FERMATA_HAS_PITCHCORE`).

- Each source has a `PITCH` node: `enabled` and `edits` (pitchcore `PitchEdit` as JSON) change undoably through
  `EditOps::setSourcePitch`; `analysisFile`, `renderedSource` and `renderedEditsHash` are caches and never enter
  the undo history.
- `analyse()` runs on the job queue and writes `Analysis/<file>-<uid>.fpa`.
- After an edit (300 ms debounce, or `renderNow()`), the corrected audio is rendered in the background to
  `Audio/Pitch/` (streamed in chunks with pitchcore's `PreparedRender`, so memory stays small on long takes)
  and added as a hidden source (`origin="rendered"`, `renderOf`, `editsHash`). The render is
  length-preserving and sample-aligned, so every clip, fade and crossfade of the original stays valid.
- Playback substitutes the render only while correction is enabled **and** its hash matches the current edits,
  so a stale render is never heard; the original plays until the new render lands.
- The last four renders per source are kept, so undo/redo of pitch edits switch back instantly.
- UI code should hide sources with `origin == "rendered"` from source lists.

## Practice view

`PracticeService` (`Source/Engine/PracticeService.h`, `Workspace::getPractice()`) connects `practicecore` (practice
workstream) to sessions; compiled when `libs/practicecore` is present (`FERMATA_HAS_PRACTICECORE`).

- `importScore()` copies a MusicXML/.mxl score into `Scores/`; the session's `PRACTICE` node holds its relative path
  and the reference A (`referenceHz`, default 441). Both are settings, not undoable edits.
- `analyseTake()` runs on the job queue, reuses the Pitch page's analysis of the take when there is one, keeps the
  report in memory, writes `Practice/<score>/<take>-<uid>.json` (read back with `reportFromJson` after reopening)
  and appends a line to `Practice/history.jsonl`.
- `getPitchSuggestions()` gives the Pitch page's per-note arrows from the same report.

## Real-time rules (audio thread)

1. No locks, no allocation, no file or network I/O, no logging.
2. Read session state only through the current RenderGraph.
3. Publish results only through atomics (meters, position, recording counters).
