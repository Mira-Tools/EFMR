#pragma once
#include "engine_link.h"

namespace ef::state {
// What the game shows or does besides its world. Main thread only.
struct Now {
    bool loading{},video{},cutscene{},dialog{},fight{};
    // A world exists. menu: the main camera leaves out some of its layers,
    // as it does behind a page of the interface.
    bool world{},menu{},boss{},raining{},snowing{};
    float rain{},snow{};
    float timeScale=1;
    // The player's characters are not on screen, or not the player's.
    bool away() const {return loading || video || cutscene || dialog;}
};
class Reader {
    friend struct Fake; // tests/dance_cast.cpp
    engine::Call<engine::Object()> instance;
    engine::Call<bool(engine::Object)> isLoading,loadingCg,fmv,timeline,before,after,talking,preparing,inFight,bossFight;
    engine::Call<float()> scale;
    engine::Call<bool(engine::Object)> raining,snowing;
    engine::Call<float(engine::Object)> rain,snow;
    engine::Call<int32_t(engine::Object)> mask;
    engine::Call<int32_t()> fullMask;
    engine::Object video{},loader{},cutscene{},dialogTimeline{},dialog{},battle{},cameras{},weather{};
    size_t world=SIZE_MAX;
public:
    // Every part is optional.
    void bind(engine::Binder &b);
    // The menu and the weather, which only scripts ask for.
    void bind_scenery(engine::Binder &b);
    Now read(const engine::Live &live) const;
};
}
