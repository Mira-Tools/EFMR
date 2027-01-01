#pragma once
#include "efmi/resources.h"
#include "efmi/shader_rule.h"
#include "efmi/crossib.h"
#include "options.h"
#include "engine.h"
#include "game_values.h"
#include "packs.h"
#include "sound.h"
#include <bitset>

namespace ef {
namespace rig {struct PoseLinks;}
class RedirectBatch;
class PositionProjector;
using Dispatch = std::function<bool(const std::filesystem::path &, Compute &)>;
struct DrawArgs {
    u32 count{},first{};
    int base{};
    u32 instances=1,start{},vertices{};
};
struct Input {
    u32 hash{}, count{}, first{}, instances = 1, start{}, number{};
    int base{};
    DrawArgs arguments() const {return {count,first,base,instances,start,vertices};}
    u32 width = 1, height = 1;
    std::array<u32, 16> vsSize{}, psSize{};
    struct Stage {
        std::array<u32,128> type{},stride{},dimension{};
        std::array<u32,16> cbType{};
        bool declared{},bound{},filterSet{},implicitFilter{};
    };
    Stage vertex,pixel;
    std::array<u32, 128> imageHashes{};
    std::array<int,3> materials{-1,-1,-1};
    int rainSlot=-1,discardSlot=-1;
    bool singleRainSample{};
    u32 pixelViews{};
    float vertexFilter=-1, pixelFilter=-1;
    std::span<const ShaderCommands> shaderCommands;
    u32 outputs{};
    bool depth{};
    int targetWidth{},targetHeight{};
    // Left, top, right and bottom, filled only for scripts that read them.
    std::optional<std::array<int,4>> scissor;
    unsigned uidControlled{},uidHidden{};
    std::function<View(std::string_view)> resolve;
    u32 vertices{};
    uint64_t posePass{};
    std::span<const std::pair<u32,float>> normalChecks;
    std::optional<FadeRule> fade;
    std::optional<SingleRule> single;
    RedirectBatch *redirect{};
    // Set by an explicit, verified depth-copy completion, never by Present.
    bool redirectAfterCopy{};
    // Unknown interfaces keep the offline VM behaviour. A known mismatch
    // cannot alone justify replaying an otherwise untouched game draw.
    bool allowImplicitGlow=true;
    bool auxiliaryGlow{};
    // The renderer clears this for a pass outside the shader families that
    // the camera fade preference covers.
    bool fadeFamily=true;
    const ShaderHooks *overrides{};
    bool indirect{};
    bool knownTargets{},fullTargetViewport{},translucentLit{},translucentShadow{};
    // VS constant slots that the fragment stage reads alongside the same
    // rolling VS t0 descriptor. Zero for independent stage bindings.
    u32 sharedPoseConfigs{};
    // Full SPIR-V declaration of the first vertex constant buffers, in
    // bytes. vsSize is the number of rows actually referenced by the shader.
    std::array<u32,4> vsDeclaredBytes{};
    CrossIBVertex legacyVertex{};
    // This recorder lives only for the current invocation. A following
    // compute pass can sample the output before this draw returns.
    PositionProjector *projector{};
};
class PositionProjector {
public:
    virtual bool project(const Input &,const DrawSlots &,const Draw &,const View &target,u32 offset) noexcept=0;
protected:
    ~PositionProjector()=default;
};
struct Glow {
    View texture;
    std::array<float,4> shift{0,0,0,1};
};
// Edits of one draw that sit between its mesh and the game's shading.
struct DrawEdits {
    // Scale and offset of UV0, then of the coordinates of single textures:
    // diffuse, lightmap, normal, glow and cutout.
    static constexpr unsigned moves=6;
    // Behind them the plane of a dissolve, as direction and distance in the
    // mesh at rest, and the light along it, as colour and width.
    enum Row : unsigned { Plane=moves,Edge };
    std::array<std::array<float,4>,8> rows{}; // the uniform block
    uint8_t moved{}; // which of the first six differ from the identity
    bool dissolve{},edge{};
    // Drawn only while another outfit replaces it. A pass that cannot cut
    // it at the plane leaves it out.
    bool leaving{};
    bool operator==(const DrawEdits &) const=default;
};
enum class TargetRoute { Inherit, BackBuffer, Resource, Unsupported };
struct TargetBinding {
    TargetRoute route{};
    bool viewport{},uncached{},depth{},secondaryMask{};
    u32 references{},unbound{};
};
struct GraphicsPass {
    std::filesystem::path vertex,pixel;
    std::vector<std::pair<std::string,std::string>> states;
    bool redirected{},unsupported{};
    std::optional<std::array<u32,4>> blendExpressions;
    TargetBinding target;
    // Only passes in front of the window have a sampler of their own.
    enum class Filter:uint8_t {Default,Linear,Point,Anisotropic} filter{};
    bool projectPosition{};
    bool vertex_only() const {
        return !vertex.empty() && pixel.empty() && states.empty() && !redirected && !unsupported;
    }
};
struct Opacity {
    View mask;
    float alpha{};
    unsigned channel{};
    bool invert{},lit{};
};
struct Packet {
    DrawSlots slots;
    Draw draw;
    u32 instances{}, start{};
    std::shared_ptr<std::array<float,1024>> params;
    std::shared_ptr<const Glow> glow;
    std::shared_ptr<const DrawEdits> edits;
    // What the edits become once a transition starts, so that its programs
    // can be built before.
    std::shared_ptr<const DrawEdits> upcoming;
    std::shared_ptr<const GraphicsPass> graphics;
    View cutout,rainSample;
    bool namedMaterial{},noFade{},auxiliaryGlow{};
    std::shared_ptr<const Opacity> opacity;
    bool nonIndexed{};
    u32 maskRule{};
    std::optional<std::array<float,4>> blendConstants;
    bool smoothNormal{};
};
struct Output {
    std::vector<Packet,Recycled<Packet>> draws;
    bool matched{}, skip{}, failed{};
    std::string reason;
    bool missingTexture{};
    bool nativeOnly{};
    // While the scripts are measured, the last pack that added a draw.
    u32 pack=Pack::none;
    std::shared_ptr<rig::PoseLinks> poses;
};
struct MaterialFeatures {
    bool glow{},cutout{},rain{},state{},active{},discard{},skeleton{},shape{},identity{},proportions{},menu{},cameraFade{};
    bool identityConfig{},identityOnly{},poseStatus{},menuActions{},menuInput{},menuVisuals{},screenOpener{};
    bool sparseShape{},bindCorrection{},skeletonRetarget{},poseDependencies{},posePass{},menuPalette{},translucentDraws{},proportionControls{};
    bool identityComponents{},menuState{},wideIdentity{},quantizedShape{},identityQuery{},identityConfirmed{},weightedBones{};
    bool followScale{},animation{},animationDrivers{};
    bool engineNodes{},engineMaterials{},boneRules{},engineEffects{};
    bool sound{},prop{},motionClock{};
    bool uvTransform{},dissolve{},video{};
};
struct Statistics {
    size_t files{}, sections{}, actions{}, overrides{}, selectors{}, callbacks{}, shaders{}, keys{}, invalid{};
    size_t nativeEntries{},fallbackPacks{},graphicsPasses{};
    size_t privatePasses{},projectionPasses{};
    size_t scissorPasses{}; // custom shaders that turn the scissor test off
    size_t shaderOverrides{},shaderConflicts{};
    size_t vertexSelectors{};
    size_t shaderPredicates{},unsupportedRegex{},legacyVertexFilters{};
    size_t maskRules{},fadeRules{},singleRules{},materialRules{},normalRules{};
    bool opaqueTranslucency{};
    bool nativeTranslucency{};
    bool cursorShowing{},cursorHotspot{};
    bool gameState{}; // Some expression names a value of game_values.h.
    bool scissorReads{};
    bool cursorImages{};
    bool textureFiltering{};
    std::bitset<128> differenceFormats;
    uint64_t skeletonImports{},skeletonReuses{},skeletonFallbacks{},retargets{};
    bool retargetMeshSpace{};
    float retargetTravel{};
    uint64_t poseKeeps{};
    uint64_t identityOriginal{},identityAmbiguous{},identityRecycled{};
    uint64_t shapeBuilds{},shapeReuses{};
    // Game vertex windows that scripts copy or deform. A shared one was
    // already read or deformed by an earlier pass of the same frame.
    uint64_t vertexReads{},vertexShared{},vertexBytes{},vertexNs{};
    size_t uidLegacy{},uidConflicts{};
    // Variables read in an expression that nothing provides (see unprovided()).
    size_t unprovided{};
    // Commands left out because they name a section that no file declares.
    size_t missingReferences{};
    // Settings that only concern D3D11 resources.
    size_t ignoredSettings{};
    // Sections and orders that the DX11 loader treats differently, see
    // Scripts::order_notes().
    size_t repeatedSections{},reorderedOverrides{};
    MaterialFeatures features;
    uint64_t instructions{}, dispatches{}, matches{}, errors{}, keyActivations{},coreNs{},missingTextures{};
};
// An operation from the control channel. present() applies it where the
// same user input would apply and stores the outcome. Pending means it did
// not run in this frame. The span is not retained after present().
struct ControlAction {
    enum Kind : uint8_t {Key,Button,Slider} kind{};
    enum Outcome : uint8_t {Pending,Applied,NotFound,Unsupported,Inactive,Unavailable,Range,MenuDisabled,Failed};
    u32 target{},control{};
    // Back for a cycle key, secondary for a button.
    bool alternate{};
    float value{};
    Outcome outcome=Pending;
};
// A variable that the menus and keys of one pack write, and the values they
// can give it. `any` means that one of them knows no limits.
struct PublicValue {
    std::string name;
    float value{};
    std::vector<float> choices; // ascending
    std::optional<std::pair<float,float>> range;
    bool any{};
    bool takes(float v) const;
};
// Who has a key: a script key or, with binding, a native menu.
struct KeyClaim {
    u32 index{};
    std::optional<u32> binding;
};
struct Animation {
    std::string scope,source,name,group;
    bool active=true,paused=false;
    float speed=1;
    double seconds{},frame{};
    bool driven{},stopped{},finished{};
    // The declaring section in lower case, empty for a script's own clock.
    std::string section;
};
struct Frame {
    float time{}, cursorX{}, cursorY{};
    u32 width{}, height{};
    std::function<bool(std::string_view)> pressed;
    float dpi=96;
    bool focused=true;
    std::span<ControlAction> actions;
    bool mouseActivity{}; // device input, independent of the system cursor position
    float frameTime{},fps{};
    bool hunting{},frameAnalysis{};
    struct Cursor {
        int screenX{},screenY{},windowX{},windowY{};
        u32 hotspotX{},hotspotY{};
        bool showing{};
        // The cursor's bitmaps, only for scripts that use them.
        std::shared_ptr<Data> mask,color;
    };
    std::optional<Cursor> cursor;
    GameValues game{};
    // The performance on stage (docs/motion.md), for scripts with a clock.
    struct Performance {bool active{};double time{},length{};std::string_view id;} performance;
};
struct OverlayItem {
    std::filesystem::path vertex,pixel;
    View image;
    std::array<float,1024> params;
    u32 count{},start{};
    u32 textInstances{};
    bool widget{};
    u32 instances=1,firstInstance{};
    struct Image {int16_t source;View view;bool operator==(const Image &) const=default;};
    std::vector<Image> textures;
    // An attachment without vertices clears the private layer.
    View target;
    std::shared_ptr<const GraphicsPass> style;
    std::array<float,4> clearColor{};
};
namespace script { struct Machine; }
namespace control { struct Snapshot; struct Hotkeys; struct RuntimeKeys; }
class Scripts {
    friend class ScriptReload;
    friend class ScriptSetup;
    std::unique_ptr<script::Machine> impl;
public:
    Scripts();
    ~Scripts();
    Scripts(Scripts &&) noexcept;
    Scripts &operator=(Scripts &&) noexcept;
    void load(const std::filesystem::path &mods);
    void set_dispatch(Dispatch run);
    const NativeOptions &options() const;
    bool uses_single_key(std::string_view name) const;
    // The first script key or enabled menu that this press also works, such
    // as "ctrl 1" with no other modifier held.
    std::optional<KeyClaim> chord_owner(std::string_view chord) const;
    // Index of the native menu or animation of a section, by the entry or
    // the part that declares it, both in lower case. The menu must have the
    // control, as a slider or as a button.
    std::optional<u32> menu_at(std::string_view source,std::string_view section,u32 control,bool slider) const;
    std::optional<u32> animation_at(std::string_view source,std::string_view section) const;
    struct SliderState {float value,low,high;};
    std::optional<SliderState> slider(u32 menu,u32 control);
    // What the keys and menus of a pack write, in a fixed order until the
    // next load. Frame thread only.
    std::vector<PublicValue> public_values(u32 pack);
    // Gives several of them new values at once, by their index in
    // public_values. Nothing changes unless every value is one that a key
    // or menu of the pack can set.
    ControlAction::Outcome assign(u32 pack,std::span<const std::pair<u32,float>> values);
    // Present only for the single verified legacy UI script.
    std::optional<bool> legacy_hud_hidden() const;
    std::vector<std::filesystem::path> compute_files() const;
    std::filesystem::path image_hint(uint64_t key) const;
    bool reads_game_texture(u32 width,u32 height) const;
    void present(const Frame &frame = {});
    // Frame thread only. Indices and views expire at the next reload.
    std::span<const Animation> animations() const;
    bool play_animation(u32 index);
    bool stop_animation(u32 index);
    bool pause_animation(u32 index,bool paused);
    bool speed_animation(u32 index,float speed);
    // Rules and current values for live objects of the game (engine.h).
    // Frame thread only.
    const EngineState &engine() const;
    // The [NativeSound...] sections, and what the commands asked for since
    // the last call. Frame thread only.
    std::span<const ScriptSound> sounds() const;
    std::vector<SoundEvent> take_sounds();
    // The [NativeTransition...] sections and how many of them sweep now.
    struct TransitionCount {
        size_t declared{},running{};
        uint64_t started{};
        bool operator==(const TransitionCount &) const=default;
    };
    TransitionCount transitions() const;
    const std::vector<OverlayItem> &overlay() const;
    bool gamepad_menu() const;
    const std::vector<ShaderRule> &shader_rules() const;
    const std::vector<ShaderIssue> &shader_issues() const;
    const std::vector<ShaderPredicate> &shader_predicates() const;
    const std::vector<ShaderPredicate> &pipeline_predicates() const;
    bool persist(const std::filesystem::path &path);
    bool interested(u32 hash,const DrawArgs &draw) const;
    bool interested(u32 hash,u32 count,u32 first,int base=0) const {
        return interested(hash,DrawArgs{count,first,base});
    }
    float filter(u32 hash,const DrawArgs &draw,u32 format=0,const Data *image=nullptr) const;
    float filter(u32 hash,u32 count,u32 first,u32 format=0) const {
        return filter(hash,DrawArgs{count,first},format);
    }
    float material_filter(bool shadow) const;
    bool wants_draw(const DrawArgs &draw) const;
    // Some follow anchor had a scale other than 1 in this or the last frame.
    bool follow_active() const;
    std::shared_ptr<const ShaderHooks> shader_overrides(uint64_t vertex,uint64_t pixel) const;
    bool wants_draw(u32 count,u32 first,int base) const {return wants_draw(DrawArgs{count,first,base});}
    Output execute(const Input &draw);
    const Statistics &stats() const;
    std::string diagnostics(size_t limit = 6) const;
    // One line per variable that an expression reads and nothing provides.
    std::string unprovided() const;
    // One line per section that the DX11 loader would ignore because its
    // name was used before, and per pair of equal-priority overrides that it
    // would run the other way round. Nothing here changes what runs.
    std::string order_notes(size_t limit=SIZE_MAX) const;
    // Total count of recorded loading and execution faults.
    size_t failure_count() const;
    // Key bindings and native menu controls in the order that control
    // actions address them. Frame thread only.
    void describe(control::Snapshot &out);
    // Views of the current bindings, valid until the next load. No script
    // evaluation, variable reads or disk access.
    void hotkeys(control::Hotkeys &out,const control::RuntimeKeys &runtime) const;
    // Relative source paths in load order, including joined entry parts.
    // Frame thread only. Views remain valid until the next load.
    std::span<const std::string_view> loaded_files() const;
    // The Mod folders of this load, also those switched off, and what they
    // need from each other.
    const std::vector<Pack> &packs() const;
    const std::vector<PackNeed> &pack_needs() const;
    // Times the scripts of each pack while on. The costs only grow.
    void measure(bool on);
    bool measured() const;
    std::span<const PackCost> pack_costs() const;
    float value(std::string name) const;
    bool defined(std::string name) const;
};
} // namespace ef
