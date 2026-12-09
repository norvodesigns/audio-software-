#pragma once

#include "Model/EditModel.h"

/*  The Edit board's session for the gallery: the whole Chaconne comp (14:31), synthesised as a
    bowed violin in D minor with a page turn at 4:12.6, bow clicks, a chair creak, a breath and
    traffic rumble, and the found noises, heals and history from the design board.

    A small clip model underneath, so the page's edits really happen (and can be undone).
    Deterministic, so screenshots are reproducible.
*/
namespace fermata::gallery
{

class DemoEdit : public ui::EditModel,
                 public ui::RepairModel
{
public:
    DemoEdit();

    static constexpr double rate = 96000.0;
    static juce::int64 at (double seconds) { return (juce::int64) std::llround (seconds * rate); }

    // EditModel
    juce::uint32 getEditVersion() const override           { return version; }
    double getEditSampleRate() const override              { return rate; }
    juce::int64 getEditLength() const override             { return at (871.0); }
    const ui::WaveformSource* getEditWaveform() const override { return waveform.get(); }
    std::shared_ptr<const ui::HeardAudio> getHeardAudio() const override;
    std::vector<ui::EditPiece> getEditPieces() const override;
    bool splitAt (juce::int64) override;
    bool deleteRange (juce::int64, juce::int64) override;
    bool silenceRange (juce::int64, juce::int64) override;
    bool fadeIn (juce::int64, juce::int64, ui::EditFadeShape) override;
    bool fadeOut (juce::int64, juce::int64, ui::EditFadeShape) override;
    bool changeGain (juce::int64, juce::int64, float) override;
    std::optional<float> getRangeGain (juce::int64, juce::int64) const override;
    void setPieceFade (int, bool, juce::int64) override;
    ui::EditFadeShape getEditFadeShape() const override    { return fadeShape; }
    void setEditFadeShape (ui::EditFadeShape s) override   { fadeShape = s; }
    std::vector<ui::EditHistoryEntry> getEditHistory (int) const override;
    void goToHistoryEntry (int) override;
    ui::RepairModel* getRepair() override                  { return this; }

    // RepairModel
    juce::uint32 getRepairVersion() const override         { return version; }
    ui::RepairStatus getRepairStatus() const override      { return {}; }
    std::vector<ui::NoiseEvent> getNoises() const override { return noises; }
    void healNoises (const std::vector<int>& ids) override;
    void keepNoise (int id, bool keep) override;
    void unhealNoise (int id) override;
    void repairRegion (juce::int64, juce::int64, float, float, float) override;
    float getRepairStrength() const override               { return strength; }
    bool getKeepRoomTone() const override                  { return roomTone; }
    void setRepairDefaults (float s, bool keep) override   { strength = s; roomTone = keep; }
    NoiseReduction getNoiseReduction() const override      { return noiseReduction; }
    void setNoiseReduction (const NoiseReduction&) override;
    juce::Result learnNoiseProfile (juce::int64 start, juce::int64 end) override;
    void forgetNoiseProfile() override;
    void setCompareOriginal (bool on) override             { comparing = on; ++version; }
    bool isComparingOriginal() const override              { return comparing; }

    /** The page turn, which the snapshot selects. */
    int pageTurn() const noexcept                          { return 1; }

    /** A synthetic note of the performance. */
    struct Note { double start, length; double hz; float amplitude; double secondHz = 0.0; };

    /** A stretch of the comp: timeline [start, end) plays the performance from `source`. */
    struct Piece
    {
        juce::int64 start = 0, end = 0, source = 0;
        float gainDb = 0.0f;
        juce::int64 fadeIn = 0, fadeOut = 0;
        ui::EditFadeShape fadeInShape = ui::EditFadeShape::smooth, fadeOutShape = ui::EditFadeShape::smooth;
        int take = 3;
    };

    struct State
    {
        std::vector<Piece> pieces;
        std::vector<ui::NoiseEvent> noises;
        NoiseReduction noiseReduction;
    };

private:
    class Waveform;

    void push (const juce::String& what, const juce::String& where);
    void splitPieces (juce::int64 t);
    juce::String place (juce::int64 t) const;

    std::vector<Note> notes;
    std::vector<Piece> pieces;
    std::vector<ui::NoiseEvent> noises;
    std::unique_ptr<ui::WaveformSource> waveform;

    struct Step { ui::EditHistoryEntry entry; State after; };
    std::vector<Step> steps;   // oldest first
    int current = -1;          // index of the latest step not undone
    State initial;

    NoiseReduction noiseReduction { true, 12.0f, 0.5f, false };   // on, from the room tone
    ui::EditFadeShape fadeShape = ui::EditFadeShape::smooth;
    float strength = 0.8f;
    bool roomTone = true, comparing = false;
    juce::uint32 version = 1;
};

} // namespace fermata::gallery
