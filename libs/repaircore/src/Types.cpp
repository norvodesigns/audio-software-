#include "repaircore/Types.h"

#include <algorithm>
#include <cmath>

namespace repaircore {

const char* toString(EventKind kind) {
    switch (kind) {
        case EventKind::click: return "click";
        case EventKind::pageTurn: return "pageTurn";
        case EventKind::creak: return "creak";
        case EventKind::breath: return "breath";
        case EventKind::cough: return "cough";
        case EventKind::rumble: return "rumble";
        case EventKind::other: break;
    }
    return "other";
}

EventKind eventKindFromString(const std::string& name) {
    for (auto k : {EventKind::click, EventKind::pageTurn, EventKind::creak, EventKind::breath, EventKind::cough,
                   EventKind::rumble})
        if (name == toString(k)) return k;
    return EventKind::other;
}

float NoiseProfile::levelAt(double hz) const {
    if (frequencyHz.empty()) return -200.0f;
    if (hz <= frequencyHz.front()) return levelDb.front();
    if (hz >= frequencyHz.back()) return levelDb.back();
    const auto it = std::upper_bound(frequencyHz.begin(), frequencyHz.end(), static_cast<float>(hz));
    const auto i = static_cast<size_t>(it - frequencyHz.begin());
    const double f0 = frequencyHz[i - 1], f1 = frequencyHz[i];
    const double t = (std::log(hz) - std::log(f0)) / (std::log(f1) - std::log(f0));
    return static_cast<float>(levelDb[i - 1] + t * (levelDb[i] - levelDb[i - 1]));
}

bool RepairEdit::isIdentity() const {
    for (const auto& h : heals) {
        if (h.range.empty()) continue;
        if (h.mode == HealMode::heal && h.strength > 0.0f) return false;
        if (h.mode == HealMode::reduce && h.reduceDb > 0.0f) return false;
    }
    return !(noise.enabled && noise.reduceDb > 0.0f);
}

}  // namespace repaircore
