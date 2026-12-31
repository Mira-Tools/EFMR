#pragma once
#include <algorithm>
#include <cmath>

namespace ef::motion {
// One clock for the motion, the camera, the face and the music. It runs in
// real time, whatever the game's time scale, and leans on the music while
// that plays, because the ear notices a gap before the eye does.
struct Clock {
    double time{},length{};
    bool playing{},loop{},finished{};
    void start(double seconds,bool repeat) {
        *this={0,seconds,true,repeat,false};
    }
    void seek(double seconds) {
        time=std::clamp(seconds,0.,length);
        finished=false;
    }
    // Returns true when a looping performance starts over. `music` is the
    // motion time the listener hears now, or NaN without music.
    bool advance(double elapsed,double music) {
        if (!playing || finished) return false;
        // A long stall skips ahead only when the music did so too.
        time+=std::clamp(elapsed,0.,.25);
        if (std::isfinite(music)) {
            const double gap=music-time;
            time=std::abs(gap)>.25?music:time+gap*.1;
        }
        time=std::max(time,0.);
        if (time<length) return false;
        if (loop && length>0) {
            time=std::fmod(time,length);
            return true;
        }
        time=length;
        finished=true;
        playing=false;
        return false;
    }
};
}
