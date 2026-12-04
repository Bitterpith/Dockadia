#pragma once

namespace dockadia {

enum class BeatGridStyle { ClassicFireworkPair, FireworkPair, FireworkTrio };

constexpr BeatGridStyle NextBeatGridStyle(BeatGridStyle style) {
    switch (style) {
    case BeatGridStyle::ClassicFireworkPair: return BeatGridStyle::FireworkPair;
    case BeatGridStyle::FireworkPair: return BeatGridStyle::FireworkTrio;
    default: return BeatGridStyle::ClassicFireworkPair;
    }
}

}
