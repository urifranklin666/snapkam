#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

// One key of an Asset.IntStepAnimationTrackKeyFramed track.
struct StepKey {
    double time = 0; // seconds
    int value = 0;
};

// Position in an animated texture's frame sequence at `time` seconds.
//
// The surveyed tracks hold two keys, (0, 0) and (duration, frame count), so
// the value is read as a straight line between keys, rounded down. Looping,
// ping-pong and reversed playback are inferred from the provider's flags and
// have no reference render yet.
inline int animatedSequenceIndex(const std::vector<StepKey> &keys, int frames, double time, bool reversed,
                                 bool pingPong)
{
    if (frames <= 0)
        return 0;
    int index = 0;
    const double total = keys.empty() ? 0 : keys.back().time;
    if (keys.size() >= 2 && total > 0 && std::isfinite(time) && time > 0) {
        double local = std::fmod(time, total);
        if (pingPong && std::fmod(std::floor(time / total), 2.0) == 1.0)
            local = total - local;
        double value = keys.back().value;
        for (size_t i = 1; i < keys.size(); ++i) {
            if (local < keys[i].time) {
                const double span = keys[i].time - keys[i - 1].time;
                const double part = span > 0 ? (local - keys[i - 1].time) / span : 0;
                value = keys[i - 1].value + part * (keys[i].value - keys[i - 1].value);
                break;
            }
        }
        index = std::clamp(int(std::floor(value)), 0, frames - 1);
    }
    return reversed ? frames - 1 - index : index;
}
