#pragma once

#include "../Model/PracticeModel.h"
#include "../Theme/FermataTheme.h"

/*  A light engraver for the Practice workspace: lays out a MusicXML part as printed pages of
    one treble staff (bars, key and time signatures, note heads, stems, beams, accidentals,
    ledger lines, dots and ties), so intonation can be shown on the notes themselves.

    It is not a full engraver: rests, slurs, articulations and dynamics are left out. Page and
    system breaks follow the file when it has them (so "page 5" means the player's page 5);
    otherwise bars are packed into systems and pages of a comfortable size.

    Everything is in page units: a page is 480 x 620, drawn scaled to fit the screen.
*/
namespace fermata::ui::score
{

constexpr float pageWidth = 480.0f, pageHeight = 620.0f;
constexpr int noAccidental = 99;

struct Head
{
    int note = -1;              // index into the notes given to layout()
    float x = 0.0f, y = 0.0f;   // centre
    int step = 0;               // staff position: 0 = bottom line (E4), 8 = top line (F5)
    bool hollow = false;        // half and whole notes
    bool small = false;         // grace notes
    int accidental = noAccidental;   // shown accidental: -2..2, 0 = natural
    float accidentalX = 0.0f;
    int dots = 0;
};

struct Stem
{
    float x = 0.0f, from = 0.0f, to = 0.0f;   // from the head end to the free end
    int flags = 0;              // unbeamed eighths and shorter
    bool up = true;
    bool small = false;         // grace note (with a slash)
};

struct Beam
{
    float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;   // edge nearest the stem ends
    float direction = 1.0f;     // +1 when the heads are below (stems up)
};

struct Tie
{
    float x1 = 0.0f, x2 = 0.0f, y = 0.0f;
    bool above = false;
};

struct Signature
{
    float x = 0.0f;
    int keyFifths = 0;          // key: sharps positive, flats negative
    int beats = 0, beatType = 0;   // time: 0 when this is a key
};

struct System
{
    int page = 0;               // index into Layout::pages
    float top = 0.0f;           // y of the top staff line
    float space = 6.0f;         // distance between staff lines
    float left = 0.0f, right = 0.0f;
    float clefX = 0.0f;
    std::vector<int> measures;          // indices into the measures given to layout()
    std::vector<float> measureLeft, measureRight;
    std::vector<Signature> signatures;  // at the start and where they change
    std::vector<Head> heads;
    std::vector<Stem> stems;
    std::vector<Beam> beams;
    std::vector<Tie> ties;
    std::vector<std::pair<float, float>> ledgers;   // centre x, y
    juce::String firstNumber;           // bar number shown above the system

    float stepY (int step) const noexcept     { return top + 4.0f * space - (float) step * space * 0.5f; }
    float bottom() const noexcept             { return top + 4.0f * space; }
};

struct Page
{
    int number = 1;             // as printed (from the file when it marks page breaks)
    std::vector<int> systems;
};

struct Layout
{
    std::vector<System> systems;
    std::vector<Page> pages;
    std::vector<std::pair<int, int>> headOfNote;   // note -> { system, head }, { -1, -1 } if not drawn
    std::vector<int> pageOfMeasure;                // measure -> page index
    bool pagesFromFile = false;

    int pageOfNote (int note) const noexcept;
    const Head* findHead (int note) const noexcept;
};

/** Lays the part out. Measures and notes as the Practice model gives them. */
Layout layout (const std::vector<ScoreMeasureView>&, const std::vector<ScoreNoteView>&);

/** Diatonic staff position of a written pitch on a treble staff (0 = E4 on the bottom line). */
int staffStep (char step, int octave) noexcept;

/** Paints one page (in page units: apply a transform first). headColour gives each note's ink. */
void paintPage (juce::Graphics&, const Layout&, int pageIndex, const juce::String& runningTitle,
                const std::function<juce::Colour (int note)>& headColour,
                const std::function<void()>& underlay = {});   // drawn on the paper, under the music

// Glyphs, centred on (x, y), sized by the staff space
juce::Path clef (float x, float bottomLineY, float space);
juce::Path accidental (int alter, float x, float y, float space);

} // namespace fermata::ui::score
