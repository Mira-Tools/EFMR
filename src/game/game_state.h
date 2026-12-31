#pragma once
#include "engine_link.h"

namespace ef::state {
// What the game shows or does besides its world. Main thread only.
struct Now {
    bool loading{},video{},cutscene{},dialog{},fight{};
    float timeScale=1;
    // The player's characters are not on screen, or not the player's.
    bool away() const {return loading || video || cutscene || dialog;}
};
class Reader {
    engine::Call<engine::Object()> instance;
    engine::Call<bool(engine::Object)> isLoading,loadingCg,fmv,timeline,before,after,talking,preparing,inFight,bossFight;
    engine::Call<float()> scale;
    engine::Object video{},loader{},cutscene{},dialogTimeline{},dialog{},battle{};
    size_t world=SIZE_MAX;
public:
    // Every part is optional.
    void bind(engine::Binder &b);
    Now read(const engine::Live &live) const;
};
}
