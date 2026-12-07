#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/*  Fermata design tokens.

    Every colour, size and font the UI uses comes from here, so the look can be tuned in one
    place. Values mirror the design canvas ("Editor UI design: luxury classical recording").

    Principles the tokens encode:
      - The music is the brightest thing on screen: chrome stays dark and low contrast,
        waveforms and pitch curves carry the light.
      - One accent (brass). Red is reserved for recording and clipping.
      - Numbers always use tabular figures so readouts never jitter.
*/
namespace fermata::ui
{

//==============================================================================
namespace palette
{
    // Surfaces, darkest to lightest
    inline const juce::Colour ground      { 0xff0b0c0e };   // app background
    inline const juce::Colour chrome      { 0xff0e0f12 };   // header, side panels
    inline const juce::Colour panel       { 0xff121317 };   // cards
    inline const juce::Colour raised      { 0xff15171b };   // controls, inner cards
    inline const juce::Colour control     { 0xff1a1c21 };   // pressed areas, empty meter
    inline const juce::Colour controlHi   { 0xff1c1e23 };   // knob bodies, play button
    inline const juce::Colour hairline    { 0xff1e2026 };   // panel borders
    inline const juce::Colour line        { 0xff23262d };   // control borders
    inline const juce::Colour lineStrong  { 0xff2f3239 };   // hovered borders, popovers

    // Text
    inline const juce::Colour text        { 0xffece8e1 };   // primary (ivory)
    inline const juce::Colour textMuted   { 0xffa9a59d };   // secondary
    inline const juce::Colour textSubtle  { 0xff8a857c };   // labels; still 5:1 on panel

    // Accent and states
    inline const juce::Colour brass       { 0xffd4b47a };   // the one accent
    inline const juce::Colour brassHover  { 0xffe8cf9e };
    inline const juce::Colour brassInk    { 0xff1a160f };   // text on brass
    inline const juce::Colour brassWash   { 0xff2a2620 };   // selected segment background
    inline const juce::Colour brassBorder { 0xff5c4c2e };
    inline const juce::Colour brassTint   { 0xff221e17 };

    inline const juce::Colour record      { 0xffe5484d };
    inline const juce::Colour recordWash  { 0xff2a1416 };
    inline const juce::Colour recordDeep  { 0xff1a1214 };
    inline const juce::Colour recordEdge  { 0xff5a2427 };
    inline const juce::Colour recordText  { 0xfff2a7a9 };

    inline const juce::Colour signalLow   { 0xff4e8a83 };   // meter, quiet
    inline const juce::Colour signal      { 0xff6fa8a0 };   // meter, healthy; "ok" dots
    inline const juce::Colour signalText  { 0xff8fc2ba };
    inline const juce::Colour signalWash  { 0xff18261f };
    inline const juce::Colour caution     { 0xffe2b85c };   // hot, needs review
    inline const juce::Colour coral       { 0xfff08a8d };   // far out of tune

    // Audio
    inline const juce::Colour wave        { 0xffd9cfbe };   // RMS body
    inline const juce::Colour wavePeak    { 0x4dcfc6b6 };   // peak envelope (30% alpha)
    inline const juce::Colour waveDim     { 0xff8c8578 };   // unselected take

    // Take lanes: distinct in lightness as well as hue
    inline const juce::Colour takeColours[] { juce::Colour (0xff8fa9c9), juce::Colour (0xffc9a36b),
                                              juce::Colour (0xff9dc2b5), juce::Colour (0xffb79bc9),
                                              juce::Colour (0xffd9cdb8) };

    inline juce::Colour takeColour (int takeIndex)
    {
        return takeColours[(size_t) (juce::jmax (0, takeIndex) % 5)];
    }

    // Intonation, shared by Pitch and Practice. Arrows point toward the target:
    // sharp notes get an orange arrow down, flat notes a blue arrow up.
    inline const juce::Colour sharp   { 0xfff2a65a };
    inline const juce::Colour flat    { 0xff7aa7e8 };
    inline const juce::Colour inTune  { 0xff8fc2ba };

    // Pitch roll: piano keys and their lanes, ticks, and notes left as played (double stops)
    inline const juce::Colour keyWhite      { 0xff14161a };
    inline const juce::Colour keyBlack      { 0xff0f1013 };
    inline const juce::Colour laneWhite     { 0xff131418 };
    inline const juce::Colour laneBlack     { 0xff101114 };
    inline const juce::Colour laneLine      { 0xff16181c };
    inline const juce::Colour tick          { 0xff2a2d35 };
    inline const juce::Colour divider       { 0xff1a1c21 };
    inline const juce::Colour asPlayedFill  { 0x1a8a857c };
    inline const juce::Colour asPlayedEdge  { 0xff3a3d45 };
    inline const juce::Colour stripPeak     { 0x47cfc6b6 };   // the comp's waveform under the roll
    inline const juce::Colour stripBody     { 0xffa79f91 };

    // Practice: finding cards washed in their direction, the note card, page thumbnails
    inline const juce::Colour sharpCard     { 0xff1a1712 };
    inline const juce::Colour sharpCardEdge { 0xff4a3a24 };
    inline const juce::Colour flatCard      { 0xff121822 };
    inline const juce::Colour flatCardEdge  { 0xff25364d };
    inline const juce::Colour popover       { 0xff1a1c21 };
    inline const juce::Colour thumbPaper    { 0xffe9e3d7 };
    inline const juce::Colour thumbLine     { 0xffcfc7b8 };
    inline const juce::Colour notPlayed     { 0xff3a3d45 };
    inline const juce::Colour wrongNote     { 0xffc9a46a };   // the wrong-note ring, on the dark legend

    // Edit: the spectrogram, quiet to loud (warm, so partials read like the brass accent),
    // its ground, and the kinds of noise repair finds
    inline const juce::Colour spectrumGroundTop    { 0xff0c0d10 };
    inline const juce::Colour spectrumGroundBottom { 0xff16161a };
    inline const juce::Colour spectrum[] { juce::Colour (0x00b08252), juce::Colour (0x61966c46),
                                           juce::Colour (0x9ab08252), juce::Colour (0xd1e2bc78),
                                           juce::Colour (0xf2f4e2be) };
    inline const juce::Colour selectionWash  { 0x24d4b47a };   // a selected range
    inline const juce::Colour noiseClick     { 0xffe2b85c };   // bow clicks
    inline const juce::Colour noiseMechanical { 0xffb9aedb };  // page turns, chair creaks
    inline const juce::Colour noiseRoom      { 0xff9fb8c9 };   // breaths, coughs, rumble
}

/** The printed page in the Practice workspace: warm paper and ink, with the intonation colours
    deepened so they read on paper. */
namespace paper
{
    inline const juce::Colour sheet  { 0xfff3eee4 };
    inline const juce::Colour staff  { 0xff5a554d };
    inline const juce::Colour bar    { 0xff2a2723 };
    inline const juce::Colour ledger { 0xff3a3631 };
    inline const juce::Colour ink    { 0xff1e1c19 };
    inline const juce::Colour grey   { 0xff9a948a };   // not judged, not played
    inline const juce::Colour sharp  { 0xffc0581a };
    inline const juce::Colour flat   { 0xff2b66a8 };
    inline const juce::Colour wrong  { 0xff8c6a2e };   // a different note was played
    inline const juce::Colour faint  { 0xff8a857c };   // running titles, page numbers, bar numbers
    inline const juce::Colour mark   { 0xffa07832 };   // the open note and the note playing
    inline const juce::Colour rim    { 0xff6b665e };   // edge of the in-tune swatch in the legend
}

//==============================================================================
namespace spacing
{
    constexpr int xxs = 4, xs = 8, sm = 12, md = 16, lg = 20, xl = 24, xxl = 32;
}

namespace radius
{
    constexpr float small = 6.0f, control = 8.0f, card = 14.0f, inner = 10.0f, pill = 999.0f;
}

namespace motion
{
    constexpr int hoverMs = 120, panelMs = 180;
    constexpr double meterFallDbPerSecond = 20.0;
    constexpr double peakHoldSeconds = 1.5;
    constexpr int meterRefreshHz = 60;
}

namespace metrics
{
    constexpr int headerHeight = 56;
    constexpr int inspectorWidth = 320;
    constexpr int transportHeight = 84;
    constexpr int controlHeight = 34;
    constexpr int minTouchTarget = 26;   // dense desktop controls; primary actions are 36+
}

//==============================================================================
enum class Weight { light, regular, medium, semibold };

/** Embedded typefaces: Inter for the interface, Instrument Serif for names of things the
    musician made (takes, passages, tracks). Both under the SIL Open Font License.
*/
struct Typography
{
    /** Interface text. `size` is the CSS-style em size in points. */
    static juce::Font ui (float size = 13.0f, Weight weight = Weight::regular);

    /** Same as ui() but with tabular figures, for every number that changes. */
    static juce::Font numeric (float size = 13.0f, Weight weight = Weight::regular);

    /** Serif display face for take names, passage titles and the wordmark. */
    static juce::Font display (float size);

    /** Small spaced caps label ("SESSION HEALTH"). Draw the text upper-cased. */
    static juce::Font capsLabel (float size = 11.0f);

    static juce::Typeface::Ptr defaultTypeface();
};

//==============================================================================
/** Visual variants for buttons, read by FermataLookAndFeel from the component's properties. */
enum class ButtonVariant { secondary, primary, quiet, danger, chipGold };

void setVariant (juce::Button&, ButtonVariant);
ButtonVariant getVariant (const juce::Button&);

/** Paints the standard card: rounded panel with a hairline border. */
void paintCard (juce::Graphics&, juce::Rectangle<float> bounds,
                juce::Colour fill = palette::panel,
                juce::Colour border = palette::hairline,
                float cornerRadius = radius::card);

/** Draws a small spaced-caps section label in the subtle colour. */
void drawCapsLabel (juce::Graphics&, const juce::String& text, juce::Rectangle<int> area,
                    juce::Justification = juce::Justification::centredLeft);

} // namespace fermata::ui
