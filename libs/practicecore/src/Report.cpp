#include "practicecore/Report.h"

#include <cmath>
#include <cstdio>
#include <sstream>

#include "Findings.h"

namespace practicecore {

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

namespace {

// Small streaming JSON writer: tracks commas, no pretty printing.
class Json {
public:
    Json& beginObject() { value(); out_ += '{'; first_ = true; return *this; }
    Json& endObject() { out_ += '}'; first_ = false; return *this; }
    Json& beginArray() { value(); out_ += '['; first_ = true; return *this; }
    Json& endArray() { out_ += ']'; first_ = false; return *this; }
    Json& key(const char* k) {
        if (!first_) out_ += ',';
        out_ += '"';
        out_ += k;
        out_ += "\":";
        first_ = true;  // the value that follows needs no comma
        afterKey_ = true;
        return *this;
    }
    Json& str(const std::string& s) { value(); out_ += '"'; out_ += jsonEscape(s); out_ += '"'; return *this; }
    Json& num(double v, int decimals = 1) {
        value();
        if (!std::isfinite(v)) { out_ += "null"; return *this; }
        const double scale = std::pow(10.0, decimals);
        double r = std::round(v * scale) / scale;
        if (r == 0.0) r = 0.0;  // no "-0"
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.*f", decimals, r);
        std::string t = buf;
        if (t.find('.') != std::string::npos) {
            while (!t.empty() && t.back() == '0') t.pop_back();
            if (!t.empty() && t.back() == '.') t.pop_back();
        }
        out_ += t;
        return *this;
    }
    Json& integer(long long v) { value(); out_ += std::to_string(v); return *this; }
    Json& boolean(bool b) { value(); out_ += b ? "true" : "false"; return *this; }
    Json& null() { value(); out_ += "null"; return *this; }

    // key + value shorthands
    Json& kv(const char* k, const std::string& s) { return key(k).str(s); }
    Json& kv(const char* k, const char* s) { return key(k).str(s); }
    Json& kd(const char* k, double v, int decimals = 1) { return key(k).num(v, decimals); }
    Json& ki(const char* k, long long v) { return key(k).integer(v); }
    Json& kb(const char* k, bool b) { return key(k).boolean(b); }

    std::string take() { return std::move(out_); }

private:
    void value() {
        if (afterKey_) { afterKey_ = false; first_ = false; return; }
        if (!first_) out_ += ',';
        first_ = false;
    }
    std::string out_;
    bool first_ = true;
    bool afterKey_ = false;
};

const char* entryName(AlignmentPass::Entry e) {
    switch (e) {
        case AlignmentPass::Entry::Start: return "start";
        case AlignmentPass::Entry::Repeat: return "repeat";
        case AlignmentPass::Entry::Restart: return "restart";
        case AlignmentPass::Entry::AfterFreePlaying: return "after-free-playing";
    }
    return "start";
}

void reasonList(Json& j, unsigned reasons) {
    j.beginArray();
    if (reasons & pitchcore::ReasonMelodic) j.str("melodic");
    if (reasons & pitchcore::ReasonHarmonic) j.str("harmonic");
    if (reasons & pitchcore::ReasonOpenString) j.str("open-string");
    if (reasons & pitchcore::ReasonRinging) j.str("ringing-string");
    if (reasons & pitchcore::ReasonLeadingTone) j.str("leading-tone");
    if (reasons & pitchcore::ReasonPiano) j.str("piano");
    if (reasons & pitchcore::ReasonFixed) j.str("fixed-tuning");
    j.endArray();
}

std::string measureLabelOf(const Score& score, int m) {
    if (m < 0 || m >= static_cast<int>(score.measures.size())) return {};
    const auto& mm = score.measures[static_cast<size_t>(m)];
    return mm.number.empty() ? std::to_string(mm.displayNumber) : mm.number;
}

void summaryJson(Json& j, const SessionSummary& s) {
    j.beginObject()
        .kv("title", s.title)
        .kv("part", s.partName)
        .kv("key", s.keyName)
        .kd("durationSeconds", s.durationSeconds, 2)
        .ki("notesInScore", s.notesInScore)
        .ki("notesPlayed", s.notesPlayed)
        .ki("notesJudged", s.notesJudged)
        .ki("wrongNotes", s.wrongNotes)
        .ki("missedNotes", s.missedNotes)
        .ki("passes", s.passes)
        .kd("scoreCoverage", s.scoreCoverage, 3)
        .kd("shareWithin10", s.shareWithin10, 3)
        .kd("shareWithin20", s.shareWithin20, 3)
        .kd("meanAbsCents", s.meanAbsCents)
        .kd("meanSignedCents", s.meanSignedCents)
        .kd("referenceOffsetCents", s.referenceOffsetCents)
        .kd("estimatedReferenceHz", s.estimatedReferenceHz, 2)
        .kd("nominalReferenceHz", s.nominalReferenceHz, 2)
        .key("severityCounts")
        .beginObject()
        .ki("inTune", s.inTune)
        .ki("noticeable", s.noticeable)
        .ki("clearlyOut", s.clearlyOut)
        .ki("uncertain", s.uncertain)
        .endObject()
        .endObject();
}

void findingJson(Json& j, const Finding& f, bool withNotes) {
    j.beginObject()
        .kv("kind", f.kind)
        .kv("scope", f.scope)
        .kv("title", f.title)
        .kv("evidence", f.evidence)
        .kv("action", f.action)
        .kd("meanCents", f.meanCents)
        .kd("spreadCents", f.spreadCents)
        .ki("count", f.count)
        .ki("sharpCount", f.sharpCount)
        .ki("flatCount", f.flatCount)
        .kb("possiblyExpressive", f.possiblyExpressive)
        .kd("importance", f.importance, 2);
    if (f.loopFromMeasure >= 0) {
        j.key("loop").beginObject().ki("fromMeasure", f.loopFromMeasure).ki("toMeasure", f.loopToMeasure)
            .kv("label", f.loopLabel).endObject();
    } else {
        j.key("loop").null();
    }
    if (withNotes) {
        j.key("notes").beginArray();
        for (int id : f.notes) j.integer(id);
        j.endArray();
    }
    j.endObject();
}

}  // namespace

std::string toJson(const PracticeReport& r, const Score& score) {
    Json j;
    const auto frameSample = [&](int f) { return static_cast<long long>(f) * r.hopSamples; };
    j.beginObject()
        .kv("format", "fermata.practice")
        .ki("version", PracticeReport::kFormatVersion)
        .kd("sampleRate", r.sampleRate, 3)
        .ki("hopSamples", r.hopSamples)
        .ki("part", r.part);
    j.key("summary");
    summaryJson(j, r.summary);

    // Measures: written order, with page/system for the score view and the alignment confidence.
    j.key("measures").beginArray();
    for (size_t m = 0; m < score.measures.size(); ++m) {
        const auto& mm = score.measures[m];
        const float c = m < r.alignment.measureConfidence.size() ? r.alignment.measureConfidence[m] : -1.0f;
        j.beginObject().ki("index", static_cast<long long>(m)).kv("number", measureLabelOf(score, static_cast<int>(m)))
            .ki("page", mm.page).ki("system", mm.system);
        if (c >= 0.0f) j.kd("confidence", c, 2); else j.key("confidence").null();
        j.endObject();
    }
    j.endArray();

    j.key("passes").beginArray();
    for (const auto& p : r.alignment.passes) {
        j.beginObject().kv("entry", entryName(p.entry))
            .ki("start", frameSample(p.startFrame)).ki("end", frameSample(p.endFrame))
            .ki("firstMeasure", p.firstMeasure).ki("lastMeasure", p.lastMeasure)
            .kv("label", barRangeLabel(score, p.firstMeasure, p.lastMeasure)).endObject();
    }
    j.endArray();

    j.key("freePlaying").beginArray();
    for (const auto& f : r.alignment.freePlaying)
        j.beginObject().ki("start", frameSample(f.startFrame)).ki("end", frameSample(f.endFrame)).endObject();
    j.endArray();

    j.key("notes").beginArray();
    for (const auto& n : r.notes) {
        j.beginObject().ki("id", n.id).ki("scoreNote", n.scoreNote);
        if (n.scoreNote >= 0 && n.scoreNote < static_cast<int>(score.notes.size()) &&
            !score.notes[static_cast<size_t>(n.scoreNote)].xmlId.empty())
            j.kv("xmlId", score.notes[static_cast<size_t>(n.scoreNote)].xmlId);
        j.ki("measure", n.measure).kv("bar", n.measureNumber).ki("page", n.page).ki("system", n.system)
            .kd("beat", n.beat, 3).ki("pass", n.pass).ki("voice", n.voice)
            .kv("written", n.written.name()).kv("sounding", n.sounding.name())
            .kb("doubleStop", n.doubleStop).ki("chordSize", n.chordSize).kb("grace", n.grace).kb("missed", n.missed).kb("wrongNote", n.wrongNote);
        if (n.wrongNote) j.ki("playedMidi", n.playedMidi);
        j.ki("start", n.start).ki("end", n.end).kd("alignConfidence", n.alignConfidence, 2);
        j.kb("measured", n.measured);
        if (n.measured) {
            j.kd("measuredCents", n.measuredCents).kd("confidence", n.confidence, 2)
                .kd("vibratoRateHz", n.vibratoRateHz).kd("vibratoDepthCents", n.vibratoDepthCents)
                .kd("driftCents", n.driftCents);
        }
        j.kd("targetCents", n.targetCents).kd("equalCents", n.equalCents);
        j.key("reasons");
        reasonList(j, n.targetReasons);
        j.ki("scaleDegree", n.scaleDegree).ki("alteration", n.alteration);
        if (n.measured) {
            j.kd("referenceCents", n.referenceCents).kd("deviationCents", n.deviationCents)
                .kd("absoluteDeviationCents", n.absoluteDeviationCents)
                .kd("equalDeviationCents", n.equalDeviationCents)
                .kd("suggestedShiftCents", n.suggestedShiftCents);
        }
        j.kv("severity", pitchcore::severityId(n.severity)).ki("direction", n.direction).kd("weight", n.weight, 2);
        if (n.possiblyExpressive) j.kb("possiblyExpressive", true).kv("expressiveNote", n.expressiveNote);
        const auto& fg = n.fingering;
        j.key("fingering").beginObject().ki("string", fg.string).ki("position", fg.position).ki("finger", fg.finger)
            .kb("shift", fg.shift).ki("shiftSemitones", fg.shiftSemitones).kb("stringCrossing", fg.stringCrossing)
            .kb("fromScore", fg.fromScore).endObject();
        if (n.previous >= 0) j.ki("previous", n.previous);
        if (n.hasInterval) j.kd("intervalErrorCents", n.intervalErrorCents);
        j.endObject();
    }
    j.endArray();

    j.key("findings").beginArray();
    for (const auto& f : r.findings) findingJson(j, f, true);
    j.endArray();

    j.kv("coaching", coachingText(r));
    j.endObject();
    return j.take();
}

std::string historyEntryJson(const PracticeReport& r, const std::string& isoTime) {
    Json j;
    j.beginObject().kv("format", "fermata.practice.history").ki("version", PracticeReport::kFormatVersion)
        .kv("time", isoTime);
    j.key("summary");
    summaryJson(j, r.summary);
    j.key("findings").beginArray();
    for (const auto& f : r.findings) findingJson(j, f, false);
    j.endArray();
    j.endObject();
    return j.take();
}

}  // namespace practicecore
