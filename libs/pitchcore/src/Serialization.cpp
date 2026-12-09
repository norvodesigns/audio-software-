#include "pitchcore/Serialization.h"

#include <cmath>
#include <cstring>

#include "Json.h"

namespace pitchcore {

using detail::JsonValue;
using detail::JsonWriter;

namespace {

bool setError(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

float asFloat(const JsonValue& v) {
    return v.type == JsonValue::Type::Number ? static_cast<float>(v.number) : kNoPitch;
}

// --- little-endian binary helpers ---
void putU32(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void putU64(std::vector<std::uint8_t>& b, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void putF32(std::vector<std::uint8_t>& b, float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    putU32(b, v);
}
void putF64(std::vector<std::uint8_t>& b, double d) {
    std::uint64_t v;
    std::memcpy(&v, &d, 8);
    putU64(b, v);
}

struct Reader {
    const std::uint8_t* p;
    size_t n, pos = 0;
    bool ok = true;
    bool need(size_t k) {
        if (pos + k > n) ok = false;
        return ok;
    }
    std::uint32_t u32() {
        if (!need(4)) return 0;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[pos + static_cast<size_t>(i)]) << (8 * i);
        pos += 4;
        return v;
    }
    std::uint64_t u64() {
        if (!need(8)) return 0;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(p[pos + static_cast<size_t>(i)]) << (8 * i);
        pos += 8;
        return v;
    }
    float f32() {
        const std::uint32_t v = u32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    double f64() {
        const std::uint64_t v = u64();
        double d;
        std::memcpy(&d, &v, 8);
        return d;
    }
};

const char kMagic[4] = {'P', 'C', 'A', 'N'};

void writeTuning(JsonWriter& w, const Tuning& t) {
    w.key("tuning");
    w.beginObject();
    w.field("temperament", temperamentId(t.temperament));
    w.field("root", static_cast<double>(t.root));
    w.field("referenceHz", t.referenceHz);
    w.field("anchor", static_cast<double>(t.anchorPitchClass));
    w.field("scaleMask", static_cast<double>(t.scaleMask));
    if (t.temperament == Temperament::Custom) {
        w.beginArray("custom");
        for (double d : t.customOffsets) w.value(d);
        w.endArray();
    }
    w.endObject();
}

bool readTuning(const JsonValue& v, Tuning& t, std::string* error) {
    Temperament temp = Temperament::Equal;
    if (!temperamentFromId(v.stringOr("temperament", "equal"), temp))
        return setError(error, "Unknown temperament '" + v.stringOr("temperament", "") + "'");
    t.temperament = temp;
    t.root = static_cast<int>(v.numberOr("root", 0)) % 12;
    t.referenceHz = v.numberOr("referenceHz", t.referenceHz);
    if (!(t.referenceHz > 300.0 && t.referenceHz < 600.0)) return setError(error, "Reference pitch out of range");
    t.anchorPitchClass = static_cast<int>(v.numberOr("anchor", 9)) % 12;
    t.scaleMask = static_cast<unsigned>(v.numberOr("scaleMask", 4095)) & 0xFFFu;
    if (const JsonValue* c = v.find("custom")) {
        if (c->type != JsonValue::Type::Array || c->array.size() != 12) return setError(error, "Custom temperament needs 12 values");
        for (size_t i = 0; i < 12; ++i) t.customOffsets[i] = c->array[i].number;
    }
    return true;
}

bool parseSpelling(const std::string& name, Spelling& out) {
    if (name.empty()) return false;
    const char letter = name[0];
    if (letter < 'A' || letter > 'G') return false;
    int acc = 0;
    for (size_t i = 1; i < name.size(); ++i) {
        if (name[i] == '#') acc += 1;
        else if (name[i] == 'b') acc -= 1;
        else if (name[i] == 'x') acc += 2;
        else return false;
    }
    if (acc < -2 || acc > 2) return false;
    out = Spelling{letter, acc};
    return true;
}

void writeTargets(JsonWriter& w, const TargetSettings& t) {
    w.key("targets");
    w.beginObject();
    w.field("style", t.style == TargetStyle::Fixed ? "fixed" : "adaptive");
    w.field("followPlayer", t.followPlayer);
    w.field("withPiano", t.withPiano);
    w.beginArray("keys");
    for (const auto& k : t.keys) {
        w.beginObject();
        w.field("start", static_cast<double>(k.start));
        w.field("tonic", k.key.tonic.known() ? k.key.tonic.name() : std::string("C"));
        w.field("minor", k.key.minor);
        w.endObject();
    }
    w.endArray();
    w.endObject();
}

bool readTargets(const JsonValue& v, TargetSettings& t, std::string* error) {
    const std::string style = v.stringOr("style", "adaptive");
    if (style == "adaptive") t.style = TargetStyle::Adaptive;
    else if (style == "fixed") t.style = TargetStyle::Fixed;
    else return setError(error, "Unknown target style '" + style + "'");
    t.followPlayer = v.boolOr("followPlayer", t.followPlayer);
    t.withPiano = v.boolOr("withPiano", t.withPiano);
    t.keys.clear();
    if (const JsonValue* keys = v.find("keys")) {
        if (keys->type != JsonValue::Type::Array) return setError(error, "Target keys must be an array");
        for (const auto& kv : keys->array) {
            KeyRegion r;
            r.start = static_cast<SampleIndex>(kv.numberOr("start", 0));
            if (!parseSpelling(kv.stringOr("tonic", "C"), r.key.tonic))
                return setError(error, "Unknown key tonic '" + kv.stringOr("tonic", "") + "'");
            r.key.minor = kv.boolOr("minor", false);
            t.keys.push_back(r);
        }
    }
    return true;
}

void optionalField(JsonWriter& w, const char* key, const std::optional<double>& v) {
    if (v) w.field(key, *v);
}

std::optional<double> optionalRead(const JsonValue& v, const char* key) {
    const JsonValue* x = v.find(key);
    if (x && x->type == JsonValue::Type::Number) return x->number;
    return std::nullopt;
}

}  // namespace

// ------------------------------------------------------------------------------------------------
// Analysis
// ------------------------------------------------------------------------------------------------

std::string toJson(const Analysis& a) {
    JsonWriter w;
    w.beginObject();
    w.field("format", "pitchcore.analysis");
    w.field("version", static_cast<double>(Analysis::kFormatVersion));
    w.field("sampleRate", a.sampleRate);
    w.field("numSamples", static_cast<double>(a.numSamples));
    w.field("hopSize", static_cast<double>(a.hopSize));
    w.key("frames");
    w.beginObject();
    w.beginArray("f0");
    for (const auto& f : a.frames) w.valueFloat(f.f0Hz);
    w.endArray();
    w.beginArray("voicedProb");
    for (const auto& f : a.frames) w.valueFloat(f.voicedProb);
    w.endArray();
    w.beginArray("rmsDb");
    for (const auto& f : a.frames) w.valueFloat(f.rmsDb);
    w.endArray();
    w.beginArray("aperiodicity");
    for (const auto& f : a.frames) w.valueFloat(f.aperiodicity);
    w.endArray();
    w.beginArray("center");
    for (size_t i = 0; i < a.frames.size(); ++i) w.valueFloat(i < a.centerCents.size() ? a.centerCents[i] : kNoPitch);
    w.endArray();
    if (a.secondCents.size() == a.frames.size()) {
        w.beginArray("second");
        for (float c : a.secondCents) w.valueFloat(c);
        w.endArray();
    }
    w.endObject();
    w.beginArray("notes");
    for (const auto& n : a.notes) {
        w.beginObject();
        w.field("start", static_cast<double>(n.start));
        w.field("end", static_cast<double>(n.end));
        w.field("center", n.centerCents);
        w.field("vibratoRate", n.vibratoRateHz);
        w.field("vibratoDepth", n.vibratoDepthCents);
        w.field("drift", n.driftCents);
        w.field("confidence", static_cast<double>(n.confidence));
        w.field("correctable", n.correctable);
        if (n.isDoubleStop()) w.field("second", n.secondCents);
        w.endObject();
    }
    w.endArray();
    w.endObject();
    return w.str();
}

bool fromJson(const std::string& json, Analysis& out, std::string* error) {
    JsonValue root;
    if (!detail::parseJson(json, root, error)) return false;
    if (root.stringOr("format", "") != "pitchcore.analysis") return setError(error, "Not a pitchcore analysis document");
    if (root.numberOr("version", 0) > Analysis::kFormatVersion) return setError(error, "Analysis was written by a newer version");
    Analysis a;
    a.sampleRate = root.numberOr("sampleRate", 0);
    a.numSamples = static_cast<SampleIndex>(root.numberOr("numSamples", 0));
    a.hopSize = static_cast<int>(root.numberOr("hopSize", 0));
    if (a.sampleRate <= 0 || a.hopSize <= 0 || a.numSamples < 0) return setError(error, "Invalid analysis header");
    const JsonValue* frames = root.find("frames");
    if (!frames) return setError(error, "Missing frames");
    const char* names[5] = {"f0", "voicedProb", "rmsDb", "aperiodicity", "center"};
    const JsonValue* cols[5];
    for (int i = 0; i < 5; ++i) {
        cols[i] = frames->find(names[i]);
        if (!cols[i] || cols[i]->type != JsonValue::Type::Array) return setError(error, std::string("Missing frame column ") + names[i]);
    }
    const size_t T = cols[0]->array.size();
    for (int i = 1; i < 5; ++i)
        if (cols[i]->array.size() != T) return setError(error, "Frame columns differ in length");
    a.frames.resize(T);
    a.centerCents.resize(T);
    for (size_t t = 0; t < T; ++t) {
        a.frames[t].f0Hz = cols[0]->array[t].isNumber() ? static_cast<float>(cols[0]->array[t].number) : 0.0f;
        a.frames[t].voicedProb = asFloat(cols[1]->array[t]);
        a.frames[t].rmsDb = asFloat(cols[2]->array[t]);
        a.frames[t].aperiodicity = asFloat(cols[3]->array[t]);
        a.centerCents[t] = asFloat(cols[4]->array[t]);
    }
    if (const JsonValue* second = frames->find("second")) {
        if (second->type != JsonValue::Type::Array || second->array.size() != T) return setError(error, "Frame columns differ in length");
        a.secondCents.resize(T);
        for (size_t t = 0; t < T; ++t) a.secondCents[t] = asFloat(second->array[t]);
    }
    if (const JsonValue* notes = root.find("notes")) {
        for (const auto& nv : notes->array) {
            Note n;
            n.start = static_cast<SampleIndex>(nv.numberOr("start", 0));
            n.end = static_cast<SampleIndex>(nv.numberOr("end", 0));
            n.centerCents = nv.numberOr("center", 0);
            n.vibratoRateHz = nv.numberOr("vibratoRate", 0);
            n.vibratoDepthCents = nv.numberOr("vibratoDepth", 0);
            n.driftCents = nv.numberOr("drift", 0);
            n.confidence = static_cast<float>(nv.numberOr("confidence", 0));
            n.correctable = nv.boolOr("correctable", true);
            if (const JsonValue* sc = nv.find("second"); sc && sc->isNumber()) n.secondCents = sc->number;
            if (n.end < n.start) return setError(error, "Invalid note range");
            a.notes.push_back(n);
        }
    }
    out = std::move(a);
    return true;
}

std::vector<std::uint8_t> toBinary(const Analysis& a) {
    std::vector<std::uint8_t> b;
    b.reserve(52 + a.frames.size() * 24 + a.notes.size() * 64);
    b.insert(b.end(), kMagic, kMagic + 4);
    putU32(b, static_cast<std::uint32_t>(Analysis::kFormatVersion));
    putF64(b, a.sampleRate);
    putU64(b, static_cast<std::uint64_t>(a.numSamples));
    putU32(b, static_cast<std::uint32_t>(a.hopSize));
    putU32(b, static_cast<std::uint32_t>(a.frames.size()));
    putU32(b, static_cast<std::uint32_t>(a.notes.size()));
    for (size_t t = 0; t < a.frames.size(); ++t) {
        const auto& f = a.frames[t];
        putF32(b, f.f0Hz);
        putF32(b, f.voicedProb);
        putF32(b, f.rmsDb);
        putF32(b, f.aperiodicity);
        putF32(b, t < a.centerCents.size() ? a.centerCents[t] : kNoPitch);
    }
    putU32(b, a.secondCents.size() == a.frames.size() ? 1u : 0u);
    if (a.secondCents.size() == a.frames.size())
        for (float c : a.secondCents) putF32(b, c);
    for (const auto& n : a.notes) {
        putU64(b, static_cast<std::uint64_t>(n.start));
        putU64(b, static_cast<std::uint64_t>(n.end));
        putF64(b, n.centerCents);
        putF64(b, n.vibratoRateHz);
        putF64(b, n.vibratoDepthCents);
        putF64(b, n.driftCents);
        putF32(b, n.confidence);
        putU32(b, n.correctable ? 1u : 0u);
        putF64(b, n.secondCents);
    }
    return b;
}

bool fromBinary(const std::uint8_t* data, std::size_t size, Analysis& out, std::string* error) {
    if (size < 36 || std::memcmp(data, kMagic, 4) != 0) return setError(error, "Not a pitchcore binary analysis");
    Reader r{data, size, 4};
    const std::uint32_t version = r.u32();
    if (version > static_cast<std::uint32_t>(Analysis::kFormatVersion)) return setError(error, "Analysis was written by a newer version");
    Analysis a;
    a.sampleRate = r.f64();
    a.numSamples = static_cast<SampleIndex>(r.u64());
    a.hopSize = static_cast<int>(r.u32());
    const std::uint32_t T = r.u32(), numNotes = r.u32();
    if (!r.ok || a.sampleRate <= 0 || a.hopSize <= 0) return setError(error, "Invalid analysis header");
    const std::uint64_t noteBytes = version >= 2 ? 64u : 56u;
    if (static_cast<std::uint64_t>(T) * 20u + static_cast<std::uint64_t>(numNotes) * noteBytes > size - r.pos)
        return setError(error, "Truncated analysis data");
    a.frames.resize(T);
    a.centerCents.resize(T);
    for (std::uint32_t t = 0; t < T; ++t) {
        auto& f = a.frames[t];
        f.f0Hz = r.f32();
        f.voicedProb = r.f32();
        f.rmsDb = r.f32();
        f.aperiodicity = r.f32();
        a.centerCents[t] = r.f32();
    }
    if (version >= 2 && r.u32() != 0) {
        if (static_cast<std::uint64_t>(T) * 4u > size - r.pos) return setError(error, "Truncated analysis data");
        a.secondCents.resize(T);
        for (std::uint32_t t = 0; t < T; ++t) a.secondCents[t] = r.f32();
    }
    a.notes.resize(numNotes);
    for (auto& n : a.notes) {
        n.start = static_cast<SampleIndex>(r.u64());
        n.end = static_cast<SampleIndex>(r.u64());
        n.centerCents = r.f64();
        n.vibratoRateHz = r.f64();
        n.vibratoDepthCents = r.f64();
        n.driftCents = r.f64();
        n.confidence = r.f32();
        n.correctable = r.u32() != 0;
        if (version >= 2) n.secondCents = r.f64();
    }
    if (!r.ok) return setError(error, "Truncated analysis data");
    out = std::move(a);
    return true;
}

// ------------------------------------------------------------------------------------------------
// PitchEdit
// ------------------------------------------------------------------------------------------------

std::string toJson(const PitchEdit& e) {
    JsonWriter w;
    w.beginObject();
    w.field("format", "pitchcore.edit");
    w.field("version", static_cast<double>(PitchEdit::kFormatVersion));
    w.field("enabled", e.enabled);
    const auto& s = e.settings;
    w.key("settings");
    w.beginObject();
    writeTuning(w, s.tuning);
    writeTargets(w, s.targets);
    w.field("amount", s.amount);
    w.field("vibratoScale", s.vibratoScale);
    w.field("driftCorrection", s.driftCorrection);
    w.field("toleranceCents", s.toleranceCents);
    w.field("transitionMs", s.transitionMs);
    w.field("releaseHoldMs", s.releaseHoldMs);
    w.field("releaseRampMs", s.releaseRampMs);
    w.field("attackRampMs", s.attackRampMs);
    w.field("preserveFormants", s.preserveFormants);
    w.field("formantShiftCents", s.formantShiftCents);
    if (s.correctDoubleStops) w.field("correctDoubleStops", true);
    w.endObject();
    w.beginArray("notes");
    for (const auto& n : e.noteEdits) {
        w.beginObject();
        w.field("start", static_cast<double>(n.start));
        w.field("end", static_cast<double>(n.end));
        optionalField(w, "target", n.targetCents);
        optionalField(w, "amount", n.amount);
        optionalField(w, "vibratoScale", n.vibratoScale);
        optionalField(w, "driftCorrection", n.driftCorrection);
        optionalField(w, "formantShiftCents", n.formantShiftCents);
        optionalField(w, "secondTarget", n.secondTargetCents);
        if (n.bypass) w.field("bypass", true);
        w.endObject();
    }
    w.endArray();
    w.endObject();
    return w.str();
}

bool fromJson(const std::string& json, PitchEdit& out, std::string* error) {
    JsonValue root;
    if (!detail::parseJson(json, root, error)) return false;
    if (root.stringOr("format", "") != "pitchcore.edit") return setError(error, "Not a pitchcore edit document");
    if (root.numberOr("version", 0) > PitchEdit::kFormatVersion) return setError(error, "Edit was written by a newer version");
    PitchEdit e;
    e.enabled = root.boolOr("enabled", true);
    if (const JsonValue* s = root.find("settings")) {
        auto& cs = e.settings;
        if (const JsonValue* t = s->find("tuning"))
            if (!readTuning(*t, cs.tuning, error)) return false;
        if (const JsonValue* t = s->find("targets"))
            if (!readTargets(*t, cs.targets, error)) return false;
        cs.amount = s->numberOr("amount", cs.amount);
        cs.vibratoScale = s->numberOr("vibratoScale", cs.vibratoScale);
        cs.driftCorrection = s->numberOr("driftCorrection", cs.driftCorrection);
        cs.toleranceCents = s->numberOr("toleranceCents", cs.toleranceCents);
        cs.transitionMs = s->numberOr("transitionMs", cs.transitionMs);
        cs.releaseHoldMs = s->numberOr("releaseHoldMs", cs.releaseHoldMs);
        cs.releaseRampMs = s->numberOr("releaseRampMs", cs.releaseRampMs);
        cs.attackRampMs = s->numberOr("attackRampMs", cs.attackRampMs);
        cs.preserveFormants = s->boolOr("preserveFormants", cs.preserveFormants);
        cs.formantShiftCents = s->numberOr("formantShiftCents", cs.formantShiftCents);
        cs.correctDoubleStops = s->boolOr("correctDoubleStops", cs.correctDoubleStops);
    }
    if (const JsonValue* notes = root.find("notes")) {
        for (const auto& nv : notes->array) {
            NoteEdit n;
            n.start = static_cast<SampleIndex>(nv.numberOr("start", 0));
            n.end = static_cast<SampleIndex>(nv.numberOr("end", 0));
            n.targetCents = optionalRead(nv, "target");
            n.amount = optionalRead(nv, "amount");
            n.vibratoScale = optionalRead(nv, "vibratoScale");
            n.driftCorrection = optionalRead(nv, "driftCorrection");
            n.formantShiftCents = optionalRead(nv, "formantShiftCents");
            n.secondTargetCents = optionalRead(nv, "secondTarget");
            n.bypass = nv.boolOr("bypass", false);
            if (n.end < n.start) return setError(error, "Invalid note edit range");
            e.noteEdits.push_back(n);
        }
    }
    out = std::move(e);
    return true;
}

}  // namespace pitchcore
