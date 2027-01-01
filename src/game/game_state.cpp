#include "game_state.h"

namespace ef::state {
using namespace il2cpp;
void Reader::bind(engine::Binder &b) {
    const engine::Binder::Part part(b);
    const auto game=b.type("Beyond.Gameplay","GameInstance"),worldClass=b.type("Beyond.Gameplay.Core","GameWorld");
    const auto levels=b.type("Beyond.Gameplay.Core","GameLevelLoader"),videos=b.type("Beyond.Gameplay.View","VideoManager");
    const auto timelines=b.type("Beyond.Gameplay.Core","MainStreamTimelineManagerBase");
    const auto dialogs=b.type("Beyond.Gameplay.Core","DialogManager"),battles=b.type("Beyond.Gameplay.Core","BattleManager");
    b.call(instance,game,"get_instance",Class,{},true);
    world=b.offset(game,"m_world");
    video=b.statics(game,"videoManager");
    loader=b.statics(worldClass,"levelLoader");
    cutscene=b.statics(worldClass,"cutsceneManager");
    dialogTimeline=b.statics(worldClass,"dialogTimelineManager");
    dialog=b.statics(worldClass,"dialogManager");
    battle=b.statics(worldClass,"battle");
    b.call(fmv,videos,"get_isPlayingFMV",Boolean,{});
    b.call(isLoading,levels,"get_isLoading",Boolean,{});
    b.call(loadingCg,levels,"get_isPlayingLoadingCg",Boolean,{});
    b.call(timeline,timelines,"get_isMainTimelinePlaying",Boolean,{});
    b.call(before,timelines,"get_isInBeforeScreen",Boolean,{});
    b.call(after,timelines,"get_isInAfterScreen",Boolean,{});
    b.call(talking,dialogs,"get_isPlaying",Boolean,{});
    b.call(preparing,dialogs,"get_isPreparing",Boolean,{});
    b.call(inFight,battles,"get_isSquadInFight",Boolean,{});
    b.call(bossFight,battles,"get_isInBossFight",Boolean,{});
    b.call(scale,b.type("UnityEngine","Time"),"get_timeScale",Float,{},true);
}
void Reader::bind_scenery(engine::Binder &b) {
    const engine::Binder::Part part(b);
    const auto manager=b.type("Beyond.Gameplay.View","CameraManager");
    const auto sensors=b.type("Beyond.Gameplay.Water","WaterSensorSystem");
    cameras=b.statics(b.type("Beyond.Gameplay","GameInstance"),"cameraManager");
    weather=b.statics(b.type("Beyond.Gameplay.Core","GameWorld"),"waterSensorSystem");
    b.call(mask,manager,"GetMainCameraCullingMask",Int32,{});
    b.call(fullMask,manager,"GetMainCamDefaultCullingMask",Int32,{},true);
    b.call(raining,sensors,"get_raining",Boolean,{});
    b.call(snowing,sensors,"get_snowing",Boolean,{});
    b.call(rain,sensors,"get_rainIntensity",Float,{});
    b.call(snow,sensors,"get_snowIntensity",Float,{});
}
Now Reader::read(const engine::Live &live) const {
    Now now;
    if (scale) now.timeScale=scale();
    const auto game=instance?instance():nullptr;
    if (!game) return now;
    const auto asks=[](const engine::Call<bool(Object)> &m,Object o) {return m && o && m(o);};
    now.video=asks(fmv,live.read_static(video));
    // GameWorld statics are read only while a world exists, so its class
    // has its static data.
    if (world==SIZE_MAX || !engine::field(game,world)) return now;
    const auto levels=live.read_static(loader),talk=live.read_static(dialog),fights=live.read_static(battle);
    now.loading=asks(isLoading,levels) || asks(loadingCg,levels);
    for (const auto field:{cutscene,dialogTimeline}) {
        const auto manager=live.read_static(field);
        now.cutscene|=asks(timeline,manager) || asks(before,manager) || asks(after,manager);
    }
    now.dialog=asks(talking,talk) || asks(preparing,talk);
    now.boss=asks(bossFight,fights);
    now.fight=now.boss || asks(inFight,fights);
    now.world=true;
    if (mask && fullMask)
        if (const auto manager=live.read_static(cameras)) now.menu=mask(manager)!=fullMask();
    if (const auto sensors=weather?live.read_static(weather):nullptr) {
        now.raining=asks(raining,sensors);
        now.snowing=asks(snowing,sensors);
        if (rain) now.rain=rain(sensors);
        if (snow) now.snow=snow(sensors);
    }
    return now;
}
}
