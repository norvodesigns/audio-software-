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
  Audio/                      recorded, imported and rendered WAV files
  Peaks/                      waveform caches (safe to delete)
  Analysis/                   pitch analysis caches (safe to delete)
```

## Real-time rules (audio thread)

1. No locks, no allocation, no file or network I/O, no logging.
2. Read session state only through the current RenderGraph.
3. Publish results only through atomics (meters, position, recording counters).
