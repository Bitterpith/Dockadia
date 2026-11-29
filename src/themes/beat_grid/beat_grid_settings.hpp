#pragma once

namespace dockadia::beat_grid {

struct PadTuning {
    unsigned brightness{100};
    unsigned saturation{100};
    unsigned waveGlow{100};
};

// Both the control panel and the scene run on the application UI thread.
inline PadTuning& CurrentPadTuning() {
    static PadTuning tuning;
    return tuning;
}

}
