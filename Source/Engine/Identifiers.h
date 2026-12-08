#pragma once

#include <juce_data_structures/juce_data_structures.h>

/** Every ValueTree type and property name used in a Fermata session file.

    The session is saved as XML, so renaming any of these breaks existing projects.
    Add new identifiers freely; never rename or reuse old ones.
*/
namespace fermata::ids
{
#define FERMATA_IDENTIFIER(name) inline const juce::Identifier name { #name };

// Node types
FERMATA_IDENTIFIER (SESSION)
FERMATA_IDENTIFIER (SOURCES)
FERMATA_IDENTIFIER (SOURCE)
FERMATA_IDENTIFIER (TRACKS)
FERMATA_IDENTIFIER (TRACK)
FERMATA_IDENTIFIER (CLIP)
FERMATA_IDENTIFIER (MARKERS)
FERMATA_IDENTIFIER (MARKER)
FERMATA_IDENTIFIER (PITCH)
FERMATA_IDENTIFIER (REPAIR)
FERMATA_IDENTIFIER (SOURCE_DEST)
FERMATA_IDENTIFIER (UI_STATE)
FERMATA_IDENTIFIER (PRACTICE)

// Session
FERMATA_IDENTIFIER (formatVersion)
FERMATA_IDENTIFIER (sampleRate)
FERMATA_IDENTIFIER (nextUid)
FERMATA_IDENTIFIER (nextTake)
FERMATA_IDENTIFIER (recordBitDepth)
FERMATA_IDENTIFIER (masterGainDb)

// Shared
FERMATA_IDENTIFIER (uid)
FERMATA_IDENTIFIER (name)
FERMATA_IDENTIFIER (colour)
FERMATA_IDENTIFIER (take)

// Source
FERMATA_IDENTIFIER (file)
FERMATA_IDENTIFIER (numChannels)
FERMATA_IDENTIFIER (length)
FERMATA_IDENTIFIER (origin)
FERMATA_IDENTIFIER (createdAt)
FERMATA_IDENTIFIER (recordedAt)

// Track
FERMATA_IDENTIFIER (gainDb)
FERMATA_IDENTIFIER (pan)
FERMATA_IDENTIFIER (mute)
FERMATA_IDENTIFIER (solo)
FERMATA_IDENTIFIER (armed)
FERMATA_IDENTIFIER (monitor)
FERMATA_IDENTIFIER (input)
FERMATA_IDENTIFIER (auditionLane)

// Clip
FERMATA_IDENTIFIER (source)
FERMATA_IDENTIFIER (lane)
FERMATA_IDENTIFIER (start)
FERMATA_IDENTIFIER (offset)
FERMATA_IDENTIFIER (fadeIn)
FERMATA_IDENTIFIER (fadeInCurve)
FERMATA_IDENTIFIER (fadeOut)
FERMATA_IDENTIFIER (fadeOutCurve)
FERMATA_IDENTIFIER (muted)

// Marker
FERMATA_IDENTIFIER (kind)
FERMATA_IDENTIFIER (end)

// Pitch (child of SOURCE)
FERMATA_IDENTIFIER (enabled)
FERMATA_IDENTIFIER (edits)
FERMATA_IDENTIFIER (analysisFile)
FERMATA_IDENTIFIER (analysisVersion)
FERMATA_IDENTIFIER (ignored)
FERMATA_IDENTIFIER (compareOriginal)
FERMATA_IDENTIFIER (renderedSource)
FERMATA_IDENTIFIER (renderedEditsHash)
FERMATA_IDENTIFIER (renderOf)    // on a rendered SOURCE: the source it was rendered from
FERMATA_IDENTIFIER (editsHash)   // on a rendered SOURCE: hash of the edits it holds
FERMATA_IDENTIFIER (renderKind)  // on a rendered SOURCE: "repair" for RepairService renders (absent: pitch)

// Practice (child of SESSION; settings, not undoable)
FERMATA_IDENTIFIER (scoreFile)
FERMATA_IDENTIFIER (referenceHz)

// Source/destination edit points
FERMATA_IDENTIFIER (sourceTake)
FERMATA_IDENTIFIER (sourceIn)
FERMATA_IDENTIFIER (sourceOut)
FERMATA_IDENTIFIER (destIn)
FERMATA_IDENTIFIER (destOut)

#undef FERMATA_IDENTIFIER
} // namespace fermata::ids
