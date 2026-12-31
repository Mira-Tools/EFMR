#include "game_state.h"

namespace ef::state {
using namespace il2cpp;
void Reader::bind(Binder &b) {
    const auto game=b.type("Beyond.Gameplay","GameInstance"),worldClass=b.type("Beyond.Gameplay.Core","GameWorld");
    const auto levels=b.type("Beyond.Gameplay.Core","GameLevelLoader"),videos=b.type("Beyond.Gameplay.View","VideoManager");
    const auto timelines=b.type("Beyond.Gameplay.Core","MainStreamTimelineManagerBase");
    const auto dialogs=b.type("Beyond.Gameplay.Core","DialogManager"),battles=b.type("Beyond.Gameplay.Core","BattleManager");
    b.want(instance,game,"GameInstance","get_instance",Class,{},true);
    world=b.offset(game,"GameInstance","m_world",b.note);
    video=b.statics(game,"GameInstance","videoManager",b.note);
    loader=b.statics(worldClass,"GameWorld","levelLoader",b.note);
    cutscene=b.statics(worldClass,"GameWorld","cutsceneManager",b.note);
    dialogTimeline=b.statics(worldClass,"GameWorld","dialogTimelineManager",b.note);
    dialog=b.statics(worldClass,"GameWorld","dialogManager",b.note);
    battle=b.statics(worldClass,"GameWorld","battle",b.note);
    b.want(fmv,videos,"VideoManager","get_isPlayingFMV",Boolean,{});
    b.want(isLoading,levels,"GameLevelLoader","get_isLoading",Boolean,{});
    b.want(loadingCg,levels,"GameLevelLoader","get_isPlayingLoadingCg",Boolean,{});
    b.want(timeline,timelines,"MainStreamTimelineManagerBase","get_isMainTimelinePlaying",Boolean,{});
    b.want(before,timelines,"MainStreamTimelineManagerBase","get_isInBeforeScreen",Boolean,{});
    b.want(after,timelines,"MainStreamTimelineManagerBase","get_isInAfterScreen",Boolean,{});
    b.want(talking,dialogs,"DialogManager","get_isPlaying",Boolean,{});
    b.want(preparing,dialogs,"DialogManager","get_isPreparing",Boolean,{});
    b.want(inFight,battles,"BattleManager","get_isSquadInFight",Boolean,{});
    b.want(bossFight,battles,"BattleManager","get_isInBossFight",Boolean,{});
    b.want(scale,b.type("UnityEngine","Time"),"Time","get_timeScale",Float,{},true);
}
Now Reader::read(const Binder &b) const {
    Now now;
    if (scale) now.timeScale=scale();
    const auto game=instance?instance():nullptr;
    if (!game) return now;
    const auto asks=[](const Method<bool(Object)> &m,Object o) {return m && o && m(o);};
    now.video=asks(fmv,b.read_static(video));
    // GameWorld statics are read only while a world exists, so its class
    // has its static data.
    if (world==SIZE_MAX || !Binder::field(game,world)) return now;
    const auto levels=b.read_static(loader),talk=b.read_static(dialog),fights=b.read_static(battle);
    now.loading=asks(isLoading,levels) || asks(loadingCg,levels);
    for (const auto field:{cutscene,dialogTimeline}) {
        const auto manager=b.read_static(field);
        now.cutscene|=asks(timeline,manager) || asks(before,manager) || asks(after,manager);
    }
    now.dialog=asks(talking,talk) || asks(preparing,talk);
    now.fight=asks(inFight,fights) || asks(bossFight,fights);
    return now;
}
}
