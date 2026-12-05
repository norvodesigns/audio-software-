# Fermata UI gallery

Runs the real Fermata UI shell (`Source/UI`) on a synthetic violin session, with no engine or
audio device needed. Use it to develop and review the interface, run the UI unit tests, and
produce screenshots.

```sh
cmake -S tools/ui-gallery -B build/ui-gallery -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ui-gallery

# then, from the build folder's artefacts:
"Fermata UI Gallery" --test                # unit tests for meters, fader law, gain advice, readouts
"Fermata UI Gallery" --snapshot shots      # one 2x PNG per workspace
"Fermata UI Gallery"                       # interactive window
```

Add `-DFERMATA_JUCE_DIR=/path/to/JUCE` to use a local JUCE checkout instead of downloading
JUCE 9.0.6. On Linux, JUCE needs the usual X11, XInput, Xrandr, Xinerama, Xcursor, FreeType and
fontconfig development packages; headless runs work under `Xvfb`.
