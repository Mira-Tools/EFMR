#include "frame.h"
#include "vulkan/runtime_state.h"
#include "vulkan/draw/variants.h"
#include "uid/damage_text.h"
#include "uid/layers.h"
#include "uid/service.h"
#include "game/lod_lock.h"
#include "game/camera.h"
#include "game/cloth_tune.h"
#include "game/voices.h"
#include "game/dance.h"
#include "game/login.h"
#include "game/dash.h"
#include "game/bone_rules.h"
#include "game/sounds.h"
#include "game/phone_layout.h"
#include "game/squad_fx.h"
#include "game/model_nodes.h"
#include "game/engine_material.h"
#include "game/effects.h"
#include "game/ink_look.h"
#include "game/script_state.h"
#include "game/crash_upload.h"
#include "hdr_output.h"
#include "vulkan/draw/hdr_twin.h"

namespace ef::vk {
void reload_scripts(bool pressed,bool requested) {
    const bool edge=pressed && !rt->reloadKey;
    rt->reloadKey=pressed;
    auto &reload=rt->scriptReload;
    if (!edge && !requested && !reload.active()) return;
    if (edge) {
        rt->log<<"F10 preparing scripts in background"<<std::endl;
        // The player's way back without the tool that hid them.
        layers::show_all();
    } else if (requested) rt->log<<"Control reload preparing scripts in background"<<std::endl;
    const auto status=reload.poll(rt->base/"Mods",edge || requested,rt->control.packs);
    if (status==ScriptReload::Status::Failed) {
        rt->log<<"F10 kept current scripts because background loading failed"<<std::endl;
        control_settled({false,"loading"});
        return;
    }
    if (status!=ScriptReload::Status::Ready) return;
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    if (!rt->scripts.persist(rt->base/"efmr-user.ini")) {
        reload.discard();
        rt->log<<"F10 kept current scripts because pending settings could not be saved"<<std::endl;
        control_settled({false,"save"});
        return;
    }
    ScriptReload::Build build;
    const auto saved=Clock::now();
    rt->kernels.reload();
    const auto cleared=Clock::now();
    if (!reload.activate(rt->scripts,build)) {
        rt->log<<"F10 kept current scripts because initialization failed"<<std::endl;
        control_settled({false,"initialize"});
        return;
    }
    control_loaded();
    const auto activated=Clock::now();
    rt->kernels.prewarm(std::move(build.shaders),[](uint64_t key){return rt->scripts.image_hint(key);});
    rt->replaySamplers.reload();
    for (auto &[_,commands]:rt->commands) {commands.restore.reject();commands.scene.primary=false;}
    rt->setRestoreTracking(false);
    for (auto &[_,recording]:rt->recordings) retire_transparency(recording);
    rt->transparency.reset();
    reload_graphics(build.rulesChanged);
    const auto relinked=Clock::now();
    rt->reloadUI.store(true);
    rt->activity.configure(rt->scripts);
    configure_diagnostics(Refresh::All);
    hdr_configure();
    configure_scene();
    // Every buffer already recorded remains pinned to its own command buffer.
    rt->uploads.reload(rt->frame);
    rt->meshes={};
    rt->history={};
    const auto &stats=rt->scripts.stats();
    uid::configure(rt->base,rt->scripts,rt->log);
    damage_text::configure(rt->scripts.options().damageText,rt->log);
    rt->mods.configure(rt->scripts,rt->log);
    rt->perf.configure(rt->scripts,rt->log);
    lod::configure(rt->scripts.options().lod0,rt->log);
    camera::configure(rt->base,rt->scripts,rt->log);
    squad::configure(rt->base,rt->scripts,rt->log);
    dance::configure(rt->base,rt->scripts,rt->log);
    sounds::configure(rt->scripts,rt->log);
    cloth::configure(rt->base,rt->log);
    voices::configure(rt->base,rt->log);
    phone::configure(rt->base,rt->scripts,rt->log);
    login::configure(rt->base,rt->log);
    dash::configure(rt->base,rt->log);
    configure_binds();
    nodes::configure(rt->scripts,rt->log);
    rules::configure(rt->scripts,rt->log);
    materials::configure(rt->scripts,rt->log);
    effects::configure(rt->scripts,rt->log);
    ink::configure(rt->scripts.options(),rt->log);
    state::configure(rt->scripts,rt->log);
    crash_upload::configure(rt->scripts.options().blockLogUpload,rt->log);
    if (stats.uidLegacy || stats.uidConflicts) rt->log<<"UID scripts verified="<<stats.uidLegacy
        <<" unrecognised="<<stats.uidConflicts<<'\n';
    rt->log<<"F10 reloaded "<<stats.files<<" scripts nativeEntries="<<stats.nativeEntries
           <<" fallbackPacks="<<stats.fallbackPacks<<" shaderOverrides="<<stats.shaderOverrides
           <<" shaderConflicts="<<stats.shaderConflicts<<" unprovided="<<stats.unprovided
           <<" missingReferences="<<stats.missingReferences<<" ignoredSettings="<<stats.ignoredSettings
           <<" repeatedSections="<<stats.repeatedSections<<" reorderedOverrides="<<stats.reorderedOverrides<<std::endl;
    rt->log<<rt->scripts.unprovided()<<rt->scripts.order_notes(16);
    if (const auto &packs=rt->control.packs;!packs.disabled.empty() || !packs.keys.empty()) {
        rt->log<<"Packs switched for this session disabled="<<packs.disabled.size()<<" keys="<<packs.keys.size()<<'\n';
        for (const auto &pack:rt->scripts.packs()) if (!pack.enabled) rt->log<<"Pack off "<<pack.path<<'\n';
    }
    if (stats.nativeTranslucency) rt->log<<"TTL: validated depth-copy replay enabled with opaque fallback\n";
    else if (stats.opaqueTranslucency) rt->log<<"TTL: opaque fallback from first draw (capture inactive)\n";
    if (stats.privatePasses && !rt->privateQueue)
        rt->log<<"Private colour passes require a graphics-capable private queue at startup. Keeping original draws.\n";
    if (stats.projectionPasses)
        rt->log<<"Position projection passes="<<stats.projectionPasses<<" geometryShader="<<rt->geometryShader
               <<" privateGraphics="<<bool(rt->privateQueue)<<'\n';
    if (stats.fallbackPacks) rt->log<<rt->scripts.diagnostics(8);
    const auto done=Clock::now();
    auto ms=[](auto a,auto b){return std::chrono::duration<double,std::milli>(b-a).count();};
    rt->log<<"F10 ms background="<<build.backgroundMs<<" switch="<<ms(start,done)
           <<" save="<<ms(start,saved)<<" kernels="<<ms(saved,cleared)<<" activate="<<ms(cleared,activated)
           <<" graphics="<<ms(activated,relinked)<<" resources="<<ms(relinked,done)<<std::endl;
    control_settled({true,{},0,uint32_t(stats.files),uint32_t(stats.nativeEntries),uint32_t(stats.fallbackPacks),
                     uint32_t(stats.shaderConflicts),rt->control.failures,uint32_t(stats.unprovided),ms(start,done)});
}
}
