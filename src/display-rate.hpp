#pragma once
#include <algorithm>
namespace mv {
enum class Performance { Quality, Balanced, Economy, Automatic, Custom };

// Called on the GUI refresh, never on a source or output. Recover more
// slowly than we shed work so short render spikes cannot cause oscillation.
struct LoadGate {
    bool busy = false;
    int votes = 0;
    void sample(double ratio) {
        if (busy ? ratio < 0.50 : ratio > 0.80) {
            if (++votes >= (busy ? 25 : 3)) { busy = !busy; votes = 0; }
        } else votes = 0;
    }
};
inline int displayRate(Performance mode, bool primary, bool active, int custom, bool busy) {
    if (primary || active || mode == Performance::Quality) return 0; // native
    if (mode == Performance::Custom) return custom;
    if (mode == Performance::Economy || (mode == Performance::Automatic && busy)) return 12;
    return 30;
}

// Graphics-thread only. The swap chain keeps the previous image when disabled.
struct DisplayClock {
    int last = -1;
    double phase = 0;
    bool due(int rate, double elapsed) {
        if (rate != last) { last = rate; phase = 0; return rate >= 0; }
        if (rate <= 0) return rate == 0;
        phase += std::clamp(elapsed * rate, 0.0, 1.0);
        if (phase < 0.999999) return false;
        phase = std::max(0.0, phase - 1.0);
        return true;
    }
};
}
