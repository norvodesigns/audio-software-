#include "practicecore/MusicXml.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

#include "Xml.h"
#include "Zip.h"

namespace practicecore {

namespace {

using xml::Node;

int stepIndex(char step) {
    static const char order[] = "CDEFGAB";
    for (int i = 0; i < 7; ++i)
        if (order[i] == step) return i;
    return 0;
}

char stepAt(int idx) {
    static const char order[] = "CDEFGAB";
    return order[((idx % 7) + 7) % 7];
}

int basePc(char step) {
    static const int pcs[7] = {0, 2, 4, 5, 7, 9, 11};
    return pcs[stepIndex(step)];
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool containsWord(const std::string& haystack, const std::string& word) {
    size_t p = 0;
    while ((p = haystack.find(word, p)) != std::string::npos) {
        const bool leftOk = p == 0 || !std::isalpha(static_cast<unsigned char>(haystack[p - 1]));
        const size_t e = p + word.size();
        const bool rightOk = e >= haystack.size() || !std::isalpha(static_cast<unsigned char>(haystack[e]));
        if (leftOk && rightOk) return true;
        p = e;
    }
    return false;
}

std::vector<int> parseEndingNumbers(const std::string& s) {
    std::vector<int> out;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) out.push_back(std::atoi(cur.c_str()));
        cur.clear();
    };
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (std::isdigit(static_cast<unsigned char>(c))) cur += c;
        else if (c == '-' && !cur.empty()) {
            // range "1-3"
            const int a = std::atoi(cur.c_str());
            cur.clear();
            size_t j = i + 1;
            std::string b;
            while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) b += s[j++];
            const int bi = b.empty() ? a : std::atoi(b.c_str());
            for (int k = a; k <= bi; ++k) out.push_back(k);
            i = j - 1;
        } else flush();
    }
    flush();
    if (out.empty()) out.push_back(1);
    return out;
}

double unitQuarters(const std::string& unit) {
    if (unit == "whole") return 4.0;
    if (unit == "half") return 2.0;
    if (unit == "quarter") return 1.0;
    if (unit == "eighth") return 0.5;
    if (unit == "16th") return 0.25;
    if (unit == "32nd") return 0.125;
    if (unit == "breve") return 8.0;
    return 1.0;
}

struct PendingNote {
    ScoreNote note;
    double localQ = 0.0;
};

struct MeasureData {
    std::string number;
    bool implicit = false;
    double widthTenths = 0.0;
    double lengthQ = 0.0;
    bool newPage = false;
    bool newSystem = false;
    bool hasKey = false;
    KeySignature key;
    bool hasTime = false;
    TimeSignature time;
    double tempo = 0.0;
    MeasureFlow flow;
    bool codaSign = false;
    bool toCodaWords = false;
    bool explicitCoda = false;
    bool explicitToCoda = false;
    int endingStartNumbersSet = 0;
};

struct PartState {
    int divisions = 1;
    Part part;
    int staves = 1;
};

}  // namespace

ImportResult importMusicXml(const std::string& rawText) {
    ImportResult res;
    const std::string text = xml::toUtf8(rawText);
    xml::Document doc;
    std::string err;
    if (!xml::parse(text, doc, &err)) {
        res.error = err;
        return res;
    }
    const Node* root = doc.root.get();
    const bool timewise = root->name == "score-timewise";
    if (root->name != "score-partwise" && !timewise) {
        res.error = "not a MusicXML score (root element <" + root->name + ">)";
        return res;
    }
    Score& score = res.score;
    if (const Node* work = root->child("work")) score.title = work->childText("work-title");
    score.movement = root->childText("movement-title");
    if (score.title.empty()) score.title = score.movement;
    if (const Node* ident = root->child("identification"))
        for (const Node* c : ident->childrenNamed("creator"))
            if (c->attr("type") == "composer" || score.composer.empty()) score.composer = c->trimmedText();
    if (score.title.empty()) {
        for (const Node* cr : root->childrenNamed("credit"))
            for (const Node* w : cr->childrenNamed("credit-words")) {
                if (score.title.empty() && !w->trimmedText().empty()) score.title = w->trimmedText();
            }
    }
    if (const Node* defaults = root->child("defaults")) {
        if (const Node* sc = defaults->child("scaling")) {
            score.layout.millimetres = xml::toDouble(sc->childText("millimeters"));
            score.layout.tenths = xml::toDouble(sc->childText("tenths"));
        }
        if (const Node* pl = defaults->child("page-layout")) {
            score.layout.heightTenths = xml::toDouble(pl->childText("page-height"));
            score.layout.widthTenths = xml::toDouble(pl->childText("page-width"));
        }
    }

    // ---- parts and their measure lists ----
    std::vector<std::string> partIds;
    std::map<std::string, Part> partInfo;
    if (const Node* pl = root->child("part-list"))
        for (const Node* sp : pl->childrenNamed("score-part")) {
            Part p;
            p.id = sp->attr("id");
            p.name = sp->childText("part-name");
            p.abbreviation = sp->childText("part-abbreviation");
            if (p.name.empty())
                if (const Node* inst = sp->child("score-instrument")) p.name = inst->childText("instrument-name");
            partIds.push_back(p.id);
            partInfo[p.id] = p;
        }
    std::map<std::string, std::vector<const Node*>> measuresByPart;
    if (!timewise) {
        for (const Node* part : root->childrenNamed("part")) {
            const std::string id = part->attr("id");
            if (!partInfo.count(id)) {
                Part p;
                p.id = id;
                partIds.push_back(id);
                partInfo[id] = p;
            }
            measuresByPart[id] = part->childrenNamed("measure");
        }
    } else {
        for (const Node* m : root->childrenNamed("measure"))
            for (const Node* part : m->childrenNamed("part")) {
                const std::string id = part->attr("id");
                if (!partInfo.count(id)) {
                    Part p;
                    p.id = id;
                    partIds.push_back(id);
                    partInfo[id] = p;
                }
                // Copy measure attributes onto the per-part node: they live on the parent here.
                measuresByPart[id].push_back(part);
            }
    }
    std::vector<const Node*> timewiseMeasures = timewise ? root->childrenNamed("measure") : std::vector<const Node*>{};
    // Drop parts that never appear.
    partIds.erase(std::remove_if(partIds.begin(), partIds.end(), [&](const std::string& id) { return !measuresByPart.count(id); }),
                  partIds.end());
    if (partIds.empty()) {
        res.error = "the score has no parts";
        return res;
    }
    size_t measureCount = 0;
    for (const auto& id : partIds) measureCount = std::max(measureCount, measuresByPart[id].size());
    if (measureCount == 0) {
        res.error = "the score has no measures";
        return res;
    }
    std::vector<MeasureData> md(measureCount);
    std::vector<std::vector<PendingNote>> pending(partIds.size());

    for (size_t pi = 0; pi < partIds.size(); ++pi) {
        PartState st;
        st.part = partInfo[partIds[pi]];
        const auto& measures = measuresByPart[partIds[pi]];
        std::map<std::pair<int, int>, size_t> openTies;  // (staff, midi) -> pending index of tie start
        int slurDepth = 0;
        bool pizz = false;
        std::vector<int> activeEnding;
        for (size_t mi = 0; mi < measures.size(); ++mi) {
            const Node* m = measures[mi];
            const Node* mAttrNode = timewise ? timewiseMeasures[mi] : m;
            MeasureData& d = md[mi];
            if (d.number.empty()) d.number = mAttrNode->attr("number");
            if (mAttrNode->attr("implicit") == "yes") d.implicit = true;
            if (mAttrNode->hasAttr("width")) d.widthTenths = std::max(d.widthTenths, xml::toDouble(mAttrNode->attr("width")));
            if (!activeEnding.empty()) d.flow.endingNumbers = activeEnding;

            int pos = 0;        // divisions from measure start
            int maxPos = 0;
            int lastOnset = 0;  // onset of previous non-chord note
            int lastDuration = 0;
            for (const auto& childPtr : m->children) {
                const Node* c = childPtr.get();
                if (c->name == "attributes") {
                    if (c->has("divisions")) st.divisions = std::max(1, xml::toInt(c->childText("divisions"), 1));
                    if (const Node* k = c->child("key")) {
                        if (k->has("fifths")) {
                            d.hasKey = true;
                            d.key.fifths = xml::toInt(k->childText("fifths"));
                            d.key.minor = lower(k->childText("mode")) == "minor";
                        }
                    }
                    if (const Node* t = c->child("time")) {
                        const std::string beats = t->childText("beats");
                        int b = 0;
                        // "3+2" composite meters
                        std::string acc;
                        for (char ch : beats + "+") {
                            if (std::isdigit(static_cast<unsigned char>(ch))) acc += ch;
                            else if (!acc.empty()) { b += std::atoi(acc.c_str()); acc.clear(); }
                        }
                        if (b > 0) {
                            d.hasTime = true;
                            d.time.beats = b;
                            d.time.beatType = std::max(1, xml::toInt(t->childText("beat-type"), 4));
                        }
                    }
                    if (const Node* tr = c->child("transpose")) {
                        st.part.transposeChromatic = xml::toInt(tr->childText("chromatic"));
                        st.part.transposeDiatonic = xml::toInt(tr->childText("diatonic"));
                        st.part.octaveChange = xml::toInt(tr->childText("octave-change"));
                    }
                    if (c->has("staves")) st.staves = xml::toInt(c->childText("staves"), 1);
                } else if (c->name == "backup") {
                    pos -= xml::toInt(c->childText("duration"));
                    if (pos < 0) pos = 0;
                } else if (c->name == "forward") {
                    pos += xml::toInt(c->childText("duration"));
                    maxPos = std::max(maxPos, pos);
                } else if (c->name == "print") {
                    if (c->attr("new-page") == "yes") d.newPage = true;
                    if (c->attr("new-system") == "yes") d.newSystem = true;
                } else if (c->name == "barline") {
                    const std::string loc = c->attr("location", "right");
                    if (const Node* rep = c->child("repeat")) {
                        if (rep->attr("direction") == "forward") d.flow.repeatStart = true;
                        if (rep->attr("direction") == "backward") {
                            d.flow.repeatEnd = true;
                            if (rep->hasAttr("times")) d.flow.repeatTimes = std::max(2, xml::toInt(rep->attr("times"), 2));
                        }
                    }
                    if (const Node* end = c->child("ending")) {
                        const std::string type = end->attr("type");
                        if (type == "start") {
                            activeEnding = parseEndingNumbers(end->attr("number"));
                            d.flow.endingNumbers = activeEnding;
                            d.flow.endingStart = true;
                        } else if (type == "stop" || type == "discontinue") {
                            if (d.flow.endingNumbers.empty()) d.flow.endingNumbers = activeEnding;
                            activeEnding.clear();
                        }
                    }
                    if (c->has("segno")) d.flow.segno = true;
                    if (c->has("coda")) d.codaSign = true;
                } else if (c->name == "direction" || c->name == "sound") {
                    const Node* snd = c->name == "sound" ? c : c->child("sound");
                    if (snd) {
                        if (snd->hasAttr("tempo") && d.tempo <= 0.0) d.tempo = xml::toDouble(snd->attr("tempo"));
                        if (snd->hasAttr("dacapo") && snd->attr("dacapo") == "yes") d.flow.daCapo = true;
                        if (snd->hasAttr("dalsegno")) d.flow.dalSegno = true;
                        if (snd->hasAttr("segno")) d.flow.segno = true;
                        if (snd->hasAttr("coda")) { d.flow.coda = true; d.explicitCoda = true; }
                        if (snd->hasAttr("tocoda")) { d.flow.toCoda = true; d.explicitToCoda = true; }
                        if (snd->hasAttr("fine")) d.flow.fine = true;
                        if (snd->attr("pizzicato") == "yes") pizz = true;
                        if (snd->attr("pizzicato") == "no") pizz = false;
                    }
                    if (c->name == "direction") {
                        for (const Node* dt : c->childrenNamed("direction-type")) {
                            if (dt->has("segno")) d.flow.segno = true;
                            if (dt->has("coda")) d.codaSign = true;
                            for (const Node* w : dt->childrenNamed("words")) {
                                const std::string s = lower(w->trimmedText());
                                if (s.find("d.c.") != std::string::npos || s.find("da capo") != std::string::npos) d.flow.daCapo = true;
                                if (s.find("d.s.") != std::string::npos || s.find("dal segno") != std::string::npos) d.flow.dalSegno = true;
                                if (s.find("to coda") != std::string::npos) d.toCodaWords = true;
                                if (s == "fine") d.flow.fine = true;
                                if (containsWord(s, "pizz")) pizz = true;
                                if (containsWord(s, "arco")) pizz = false;
                            }
                            if (const Node* metro = dt->child("metronome")) {
                                const double perMinute = xml::toDouble(metro->childText("per-minute"));
                                if (perMinute > 0.0 && d.tempo <= 0.0) {
                                    double unit = unitQuarters(metro->childText("beat-unit", "quarter"));
                                    if (metro->has("beat-unit-dot")) unit *= 1.5;
                                    d.tempo = perMinute * unit;
                                }
                            }
                        }
                    }
                } else if (c->name == "note") {
                    const bool isChord = c->has("chord");
                    const bool isGrace = c->has("grace");
                    const bool isCue = c->has("cue");
                    const bool isRest = c->has("rest");
                    const int dur = isGrace ? 0 : xml::toInt(c->childText("duration"));
                    int onset = isChord ? lastOnset : pos;
                    if (!isChord && !isGrace) {
                        lastOnset = pos;
                        lastDuration = dur;
                        pos += dur;
                        maxPos = std::max(maxPos, pos);
                    } else if (isChord) {
                        (void)lastDuration;
                    }
                    const Node* pitch = c->child("pitch");
                    if (isRest || isCue || !pitch) continue;

                    PendingNote pn;
                    ScoreNote& n = pn.note;
                    n.part = static_cast<int>(pi);
                    n.measure = static_cast<int>(mi);
                    n.grace = isGrace;
                    n.staff = xml::toInt(c->childText("staff"), 1);
                    n.voice = xml::toInt(c->childText("voice"), 1);
                    n.xmlId = c->attr("id");
                    if (c->hasAttr("default-x")) {
                        n.defaultX = xml::toDouble(c->attr("default-x"));
                        n.defaultY = xml::toDouble(c->attr("default-y"));
                        n.hasLayout = true;
                    }
                    const std::string stepStr = pitch->childText("step", "C");
                    n.written.step = stepStr.empty() ? 'C' : static_cast<char>(std::toupper(static_cast<unsigned char>(stepStr[0])));
                    n.written.alter = static_cast<int>(std::lround(xml::toDouble(pitch->childText("alter"), 0.0)));
                    n.written.octave = xml::toInt(pitch->childText("octave"), 4);
                    // Sounding pitch after transposition.
                    {
                        const int diat = stepIndex(n.written.step) + 7 * n.written.octave + st.part.transposeDiatonic +
                                         7 * st.part.octaveChange;
                        const int sStep = ((diat % 7) + 7) % 7;
                        const int sOct = static_cast<int>(std::floor(diat / 7.0));
                        const int sMidi = n.written.midi() + st.part.transposeChromatic + 12 * st.part.octaveChange;
                        n.sounding.step = stepAt(sStep);
                        n.sounding.octave = sOct;
                        n.sounding.alter = sMidi - (12 * (sOct + 1) + basePc(n.sounding.step));
                        if (std::abs(n.sounding.alter) > 2) n.sounding = n.written;  // inconsistent transpose data
                    }
                    pn.localQ = static_cast<double>(onset) / st.divisions;
                    n.durationQ = static_cast<double>(dur) / st.divisions;
                    n.pizzicato = pizz;

                    bool tieStart = false, tieStop = false;
                    for (const Node* t : c->childrenNamed("tie")) {
                        if (t->attr("type") == "start") tieStart = true;
                        if (t->attr("type") == "stop") tieStop = true;
                    }
                    for (const Node* notations : c->childrenNamed("notations")) {
                        for (const Node* t : notations->childrenNamed("tied")) {
                            if (t->attr("type") == "start") tieStart = true;
                            if (t->attr("type") == "stop") tieStop = true;
                        }
                        bool slurStartsHere = false;
                        for (const Node* s : notations->childrenNamed("slur")) {
                            if (s->attr("type") == "start") { ++slurDepth; slurStartsHere = true; }
                            if (s->attr("type") == "stop") { n.slurred = true; slurDepth = std::max(0, slurDepth - 1); }
                        }
                        if (slurStartsHere) n.slurred = true;
                        if (notations->has("fermata")) n.fermata = true;
                        if (const Node* orn = notations->child("ornaments")) {
                            if (orn->has("trill-mark") || orn->has("wavy-line")) n.trill = true;
                            if (orn->has("tremolo")) n.tremolo = true;
                        }
                        if (const Node* tech = notations->child("technical")) {
                            if (tech->has("string")) n.string = xml::toInt(tech->childText("string"));
                            if (tech->has("fingering")) {
                                const std::string f = tech->childText("fingering");
                                if (!f.empty() && std::isdigit(static_cast<unsigned char>(f[0]))) n.finger = f[0] - '0';
                            }
                            if (tech->has("open-string")) n.finger = 0;
                            if (tech->has("harmonic")) n.harmonic = true;
                        }
                    }
                    if (slurDepth > 0) n.slurred = true;

                    const int midi = n.sounding.midi();
                    const auto key = std::make_pair(n.staff, midi);
                    auto& list = pending[pi];
                    if (tieStop) {
                        auto it = openTies.find(key);
                        if (it != openTies.end()) {
                            n.tieContinuation = true;
                            ScoreNote& head = list[it->second].note;
                            head.durationQ += n.durationQ;
                            head.tiedDurationNotes += 1;
                            if (!tieStart) openTies.erase(it);
                            list.push_back(pn);
                            continue;
                        }
                    }
                    list.push_back(pn);
                    if (tieStart) openTies[key] = list.size() - 1;
                }
            }
            const double lenQ = static_cast<double>(maxPos) / st.divisions;
            d.lengthQ = std::max(d.lengthQ, lenQ);
        }
        for (const auto& pn : pending[pi])
            if (!pn.note.grace && !pn.note.tieContinuation) ++st.part.noteCount;
        score.parts.push_back(st.part);
    }

    // ---- measures: numbering, keys, times, starts, pages ----
    score.measures.resize(measureCount);
    KeySignature key;
    TimeSignature time;
    double tempo = 0.0;
    double q = 0.0;
    int page = 1, system = 1, lastNumber = 0;
    std::vector<int> codaSignMeasures;
    for (size_t mi = 0; mi < measureCount; ++mi) {
        auto& m = score.measures[mi];
        const auto& d = md[mi];
        m.index = static_cast<int>(mi);
        m.number = d.number;
        m.implicit = d.implicit;
        if (d.hasKey) key = d.key;
        if (d.hasTime) time = d.time;
        if (d.tempo > 0.0) tempo = d.tempo;
        m.key = key;
        m.time = time;
        m.tempoQpm = tempo;
        m.flow = d.flow;
        if (d.toCodaWords && !d.explicitCoda) m.flow.toCoda = true;
        if (d.codaSign && !d.toCodaWords && !d.explicitToCoda && !d.explicitCoda) codaSignMeasures.push_back(static_cast<int>(mi));
        if (mi > 0 && d.newPage) {
            ++page;
            ++system;
            score.hasPageBreaks = true;
        } else if (mi > 0 && d.newSystem) {
            ++system;
        }
        m.page = page;
        m.system = system;
        m.widthTenths = d.widthTenths;
        // Bar numbers: numeric part of the printed number; implicit pickups keep 0.
        int num = 0;
        {
            std::string digits;
            for (char ch : d.number) {
                if (std::isdigit(static_cast<unsigned char>(ch))) digits += ch;
                else if (!digits.empty()) break;
            }
            num = digits.empty() ? lastNumber + 1 : std::atoi(digits.c_str());
        }
        m.displayNumber = (d.implicit && mi == 0) ? 0 : num;
        if (!d.implicit || mi > 0) lastNumber = num;
        m.startQ = q;
        m.lengthQ = d.lengthQ > 0.0 ? d.lengthQ : time.measureQuarters();
        q += m.lengthQ;
    }
    // Coda signs without words: first is "to coda", second is the coda itself.
    if (codaSignMeasures.size() == 1) {
        bool haveToCoda = false;
        for (const auto& m : score.measures) haveToCoda = haveToCoda || m.flow.toCoda;
        if (haveToCoda) score.measures[static_cast<size_t>(codaSignMeasures[0])].flow.coda = true;
    } else if (codaSignMeasures.size() >= 2) {
        score.measures[static_cast<size_t>(codaSignMeasures[0])].flow.toCoda = true;
        score.measures[static_cast<size_t>(codaSignMeasures[1])].flow.coda = true;
    }
    score.pageCount = page;

    // ---- notes ----
    for (auto& list : pending)
        for (auto& pn : list) {
            ScoreNote n = pn.note;
            const auto& m = score.measures[static_cast<size_t>(n.measure)];
            n.onsetQ = m.startQ + pn.localQ;
            n.beat = 1.0 + pn.localQ * m.time.beatType / 4.0;
            score.notes.push_back(n);
        }
    std::stable_sort(score.notes.begin(), score.notes.end(), [](const ScoreNote& a, const ScoreNote& b) {
        if (a.part != b.part) return a.part < b.part;
        if (std::abs(a.onsetQ - b.onsetQ) > 1e-9) return a.onsetQ < b.onsetQ;
        if (a.grace != b.grace) return a.grace;  // graces first at the same onset
        return a.sounding.midi() < b.sounding.midi();
    });
    for (size_t i = 0; i < score.notes.size(); ++i) score.notes[i].index = static_cast<int>(i);

    if (score.notes.empty()) res.warnings.push_back("the score contains no pitched notes");
    res.ok = true;
    return res;
}

ImportResult importMusicXmlBytes(const std::string& bytes) {
    if (bytes.size() >= 4 && bytes[0] == 'P' && bytes[1] == 'K') {
        ImportResult res;
        std::vector<zip::Entry> entries;
        std::string err;
        if (!zip::listEntries(bytes, entries, &err)) {
            res.error = err;
            return res;
        }
        std::string rootPath;
        for (const auto& e : entries)
            if (e.name == "META-INF/container.xml") {
                std::string container;
                if (zip::extract(bytes, e, container, &err)) {
                    xml::Document doc;
                    if (xml::parse(xml::toUtf8(container), doc, nullptr)) {
                        if (const Node* rfs = doc.root->child("rootfiles"))
                            if (const Node* rf = rfs->child("rootfile")) rootPath = rf->attr("full-path");
                    }
                }
            }
        const zip::Entry* chosen = nullptr;
        for (const auto& e : entries)
            if (!rootPath.empty() && e.name == rootPath) chosen = &e;
        if (!chosen)
            for (const auto& e : entries) {
                const std::string l = lower(e.name);
                if (l.rfind("meta-inf/", 0) == 0) continue;
                if (l.size() > 4 && (l.substr(l.size() - 4) == ".xml" || l.find(".musicxml") != std::string::npos)) {
                    chosen = &e;
                    break;
                }
            }
        if (!chosen) {
            res.error = "no MusicXML file inside the .mxl archive";
            return res;
        }
        std::string xmlText;
        if (!zip::extract(bytes, *chosen, xmlText, &err)) {
            res.error = err;
            return res;
        }
        return importMusicXml(xmlText);
    }
    return importMusicXml(bytes);
}

ImportResult importMusicXmlFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        ImportResult res;
        res.error = "cannot open " + path;
        return res;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return importMusicXmlBytes(ss.str());
}

}  // namespace practicecore
