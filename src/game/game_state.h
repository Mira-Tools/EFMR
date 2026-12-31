#pragma once
#include "bind.h"

namespace ef::state {
// What the game shows or does besides its world. Main thread only.
struct Now {
    bool loading{},video{},cutscene{},dialog{},fight{};
    float timeScale=1;
    // The player's characters are not on screen, or not the player's.
    bool away() const {return loading || video || cutscene || dialog;}
};
class Reader {
    il2cpp::Method<il2cpp::Object()> instance;
    il2cpp::Method<bool(il2cpp::Object)> isLoading,loadingCg,fmv,timeline,before,after,talking,preparing,inFight,bossFight;
    il2cpp::Method<float()> scale;
    il2cpp::Object video{},loader{},cutscene{},dialogTimeline{},dialog{},battle{};
    size_t world=SIZE_MAX;
public:
    // Every part is optional. What is missing goes to the binder's note.
    void bind(il2cpp::Binder &b);
    Now read(const il2cpp::Binder &b) const;
};
}
