#pragma once
#include "scripts.h"
#include "draw_match.h"
#include "efmi/core_kernels.h"
#include "symbols.h"
#include "animation_driver.h"
#include "engine.h"
#include "rig/identity.h"
#include "rig/prop.h"
#include "menu/controller.h"
#include "packs.h"
#include "palette.h"
#include "transition.h"
#include <climits>
#include <map>

namespace ef::script {
constexpr Id none = 0;

enum class Code : unsigned char {
    Num,Value,Index,Query,FloorDiv,Identity,Neg,Not,Inv,Add,Sub,Mul,Div,Rem,Pow,
    Eq,Ne,Identical,Different,Lt,Le,Gt,Ge,Or,And,Bor,Band,Bxor,Shl,Shr,Func,Scalar,
    ScalarEq,ScalarNe,ScalarLt,ScalarLe,ScalarGt,ScalarGe,LegacyVertex
};
struct Expr {
    Code op{};
    Id a{},b{},c{};
    float value{};
};
enum class Op : unsigned char {
    Branch, Jump, Set, SetPool, Call, Alias, Bind, Clear, Skip, Draw, Instanced, Dispatch,
    Check, Wide, Invalid, Render, Store, Caller, AutoVertices, AutoIndexed, AutoInstanced,
    MaterialTexture, ApplyTextures, ClearMaterial, GlowTexture, GlowParameter, ApplyEffects,
    CutoutTexture, RainTexture, ClearTextures, ClearEffects, SaveMaterial, RestoreMaterial, DiscardTexture,
    ActiveTexture, ActiveParameter, ImportSkeleton, RequirePose, RetargetPose, Shape, Proportions, NoFade, Translucent, Preset,
    Abort, ResetLimit, CheckRange, FillPool, CaptureOrOpaque, BindBackBuffer, IdentityQuery,
    DrawIndirect, RenderIndirect, DispatchIndirect, Palette, NativeTranslucent, FollowAnchor, Follow,
    BranchInstances, FilterAssign, FilterSlots, ExtractConstants,
    CheckPixels, SetLiteral, ClearBinding, BindGeometry, Sound, Missing, StoreElement,
    MoveCoordinates, Dissolve, Transition, Test, TestAll, TestAny, SetScalar
};
struct Instruction {
    Op op{};
    // The first comparison of a condition, held in the instruction itself.
    Code test{};
    int16_t literal{};
    Id a{},b{},c{};
    Instruction()=default;
    constexpr Instruction(Op op,Id a=0,Id b=0,Id c=0):op(op),a(a),b(b),c(c) {}
};
static_assert(sizeof(Instruction)==16);
// The third operand of Call and Check selects the callee's phases.
enum Invocation : Id { Inherit, PostOnly, Together };
constexpr Id allElements=UINT32_MAX;
struct Address { Id name{}, index{}, offset{}, length{}, last{}; };
// store with a pool element or a region on either side.
struct StoreCommand { Address to,from; Id at{}; };
struct ClearCommand {
    Address dest;
    std::array<float,4> values{};
    std::array<u32,4> bits{};
    bool integer{},outsideInteger{},depth{},stencil{},window{};
};
struct Proportions {
    Id output{},scale{},count{},bone{},weight{};
    Address config,vertices,field,palette;
};
// follow_anchor uses key, window and scale. follow uses the rest.
struct FollowOp {
    Id key{},scale{},output{},owner{},inner{},outer{},vertical{},moved{};
    Address window;
};
struct SkeletonLayout {
    struct Part {u32 offset{},bones{};std::vector<Id> maps,corrections;};
    struct Weight {u32 rows{},columns{};Id resource{};};
    struct Retarget {Id sources{},nodes{},binds{};};
    u32 bones{},instances{};
    std::vector<Part> parts;
    std::map<std::pair<u32,u32>,Weight> weights;
    std::map<u32,Retarget> retargets;
    std::optional<float> meshScale;
    struct Prop {u32 bone{};Id track{};};
    std::vector<Prop> props;
    std::optional<rig::IdentityConfig> identification;
    // Entries outside the palette opt into identity lookup without a pose.
    std::array<u32,64> identityLods{};
};
// The keys are read from their resource at the first use.
struct PropTrack {
    Id time{},scale{},keys{};
    std::vector<rig::PropTrack::Grip> grips;
};
struct SkeletonImport {
    Id layout{},component{},lod{},slot{},instance{},scale{};
    Address config,matrices,identityConfig;
    bool identityOnly{},observe{},confirmed{};
};
struct IdentityQuery {
    Id layout{},record{},slot{},callback{};
    Address config;
};
struct Shape {
    struct Target {Id source,weight,indices;};
    Id destination{},base{};
    std::vector<Target> keys;
    struct Quantized {
        Id config,vertices,offsets;
        std::vector<std::pair<u32,Id>> weights;
    };
    std::optional<Quantized> quantized;
};
struct Transfer { Address to,from; bool copy{},description{},unlessNull{}; };
struct TextureFilter {
    struct Metadata {
        uint64_t difference{};
        u32 format{};
        float confidence=.75f;
        bool configured{},hasDifference{};
    };
    Metadata values,previous;
};
struct Iteration {u32 count{},input{},output{},instructions{};};
// The section header identifies the declaring part even when its first
// directive is in the next part of a joined entry.
struct SectionSource {u32 file{},line{};};
struct FrameLimit {
    u32 maximum{},frame{},used{};
    bool acquire(u32 now) {
        if (!maximum) return true;
        if (frame!=now) {frame=now;used=0;}
        if (used>=maximum) return false;
        ++used;
        return true;
    }
};
struct List {
    // Every call reads the members up to the paths.
    std::vector<Instruction> code;
    FrameLimit executions;
    Id post{};
    CoreKernel kernel{};
    bool custom{},core{},textLayout{},textDraw{},nativeCommand{},inlinePost{},linearText{};
    bool native{}; // from an .efvk entry
    SectionSource source;
    // A ShaderOverride that only acts while some follow anchor is scaled.
    bool scaledOnly{};
    // The Mod folder that declares it, for the cost of each pack.
    u32 pack=Pack::none;
    std::shared_ptr<GraphicsPass> graphics;
    fs::path shader;
    fs::path vertex,pixel;
};
struct Decl {
    fs::path path;
    string fmt,initial;
    uint16_t viewFormat{};
    Id array{},stride{},width{},height{},mips{},widthMultiplier{},heightMultiplier{},byteWidth{};
    bool image{},structured{},texture2D{},multisample{},volume{};
    bool video{};
    Id loop{},time{}; // of a video, zero for the defaults
    bool private_color() const {
        return texture2D && !multisample && path.empty() && initial.empty() && viewFormat && width && height;
    }
};
struct Pool {
    std::unordered_map<int,float> values;
    std::unordered_map<int,View> resources;
    enum Mode { Ring, Fifo, Spatial } mode=Ring;
    Id sizeExpr{},radiusExpr{},expireExpr{},initialExpr{},refreshExpr{},resetExpr{},allocateExpr{};
    float initial{};
    int capacity=-1,radius=1;
    u32 expiry=UINT32_MAX,checked{};
    bool refresh{},reset=true,allocate{};
    struct Entry { u32 key{},frame{};bool used{}; };
    std::vector<Entry> objects;
    size_t next{};
};
// One activation per native wardrobe, shared by its exact mesh selectors.
struct WardrobeStart {
    Id active{},dirty{},detected{},enabled{},ready{},gate{};
    std::vector<Id> prepare;
    bool started{};
};
struct Trigger {
    Id command{}, post{};
    u32 count{};
    bool indexRule{},native{},vertexRule{};
    u32 format{};
    int priority{};
    DrawRange range;
    ImageRange image;
    bool accepts(const DrawArgs &draw,bool scaled=true) const {
        return (draw.vertices?vertexRule:indexRule) && (!count || count==draw.count) && range.matches(draw,scaled);
    }
    std::optional<float> filter;
    std::shared_ptr<WardrobeStart> wardrobe;
    // The reason that every run of this section fails, if one is known.
    Id broken{};
    u32 file{};
    // Packets of the last draw that ran this rule first, as a size hint.
    u32 packets=8;
};
struct BufferRule {
    Id command{},post{};
    int priority{};
    DrawRange draw;
    DrawTest bytes,stride;
    std::optional<float> filter;
    bool matches(const Data &data,const DrawArgs &args) const;
};
struct MaterialRule {
    float filter{};
    std::array<int,3> sources{-1,-1,-1};
    int when=-1;
    Id before{},after{},fadeSwitch{};
    bool shadow{};
    bool converted{},explicitEffects{};
    int rain=-1,discard=-1,glow=-1,cutout=-1,shift=-1,effects=-1,fade=-1;
};
struct KeyTiming {
    u32 ms{};
    bool cosine{};
};
struct KeyStep {
    std::vector<std::pair<Id,Id>> values;
    Id condition{},down{},up{};
    KeyTiming press,release;
};
struct KeyButton {
    std::vector<string> chords;
    float since{};
    bool sampled{},pressed{};
};
struct Key {
    enum Type { Activate, Hold, Toggle, Cycle, Triggered } type=Activate;
    KeyButton forward,back;
    std::vector<KeyStep> steps;
    int current=-1;
    u32 delay{},releaseDelay{};
    bool wrap=true,smart=true,on{};
    // The declaring file's namespace or path and the section name.
    string scope,section;
    SectionSource source;
    bool restores() const {return type==Hold || type==Toggle || type==Triggered;}
};
struct Preset {
    Key action;
    u32 required=1;
    std::unordered_set<const Instruction *> sources;
    bool excluded{};
};
// A scalar variable that some expression reads but nothing can ever set:
// no declaration, assignment or runtime output. It always reads as zero.
struct UnprovidedRead {
    string name,file;
    u32 line{};
};
struct NativeMenu {
    menu::Controller controller;
    std::vector<Id> variables;
    Id enabled{},character{};
    Id held{};
    std::array<Id,6> outputs{};
    string scope,section;
    SectionSource source;
    bool inputActive{},inputCharacter{};
};

// Expressions of a [NativeNode...] section. Zero for an omitted setting.
struct NodeInputs {
    std::array<Id,3> offset{};
    std::array<Id,4> rotation{};
    Id active{};
};

// The expressions of a [NativeBoneRule...] section. Zero for an omitted one.
struct BoneRuleInputs {Id strength{},active{};};

// Four expressions per property of a [NativeEngineMaterial...] section.
struct MaterialInputs {
    std::vector<std::array<Id,4>> values;
    Id active{};
};

// Expressions of a [NativeEffect...] section. Zero for an omitted setting.
struct EffectInputs {
    std::array<Id,3> offset{};
    Id active{};
};

// Compiled command lists, lookups and the symbols they reference. The
// compiler's per-file scope and parser are released before the first draw.
struct Program {
    Statistics stats;
    fs::path userConfig;
    Symbols symbols;
    // Symbols live in fixed blocks. Even short names stay at a stable
    // address when an indexed register is interned during a draw.
    std::unordered_map<SV,Id> names;
    std::vector<Expr> exprs{Expr{}};
    std::vector<Transfer> transfers;
    std::vector<Address> textureChecks;
    std::vector<Address> indirectSources;
    std::vector<ClearCommand> clears;
    std::vector<StoreCommand> stores;
    std::vector<Iteration> iterations;
    std::unordered_map<Id,SkeletonLayout> skeletons;
    std::unordered_map<Id,PropTrack> props;
    std::vector<SkeletonImport> imports;
    std::vector<IdentityQuery> identityQueries;
    std::vector<Shape> shapes;
    std::vector<Proportions> proportions;
    std::vector<Id> proportionReads;
    // What specialize() leaves for the thread that starts the program.
    std::vector<Id> lateExprs;
    std::vector<Instruction *> lateCommands;
    std::vector<FollowOp> follows;
    std::unordered_set<uint64_t> computeExtents;
    std::vector<std::array<Id,5>> args;
    std::unordered_map<Id,List> lists;
    std::unordered_map<Id,FrameLimit> copyLimits;
    std::vector<Id> constants,afterConstants,present,post;
    std::vector<std::pair<Id,unsigned>> legacyUidFlags;
    Id legacyHud{};
    std::unordered_map<Id,Decl> declarations;
    std::unordered_map<uint64_t,Id> imageHints;
    std::unordered_map<Id,TextureFilter> filters;
    std::unordered_map<Id,Pool> pools;
    bool poolFrames{}; // some expression reads when an element was written
    std::unordered_map<u32,std::vector<Trigger>> triggers;
    // Format-only filters can be numerous. Only actual commands need a
    // resource lookup during CheckTextureOverride.
    std::vector<Trigger> imageCommands;
    std::vector<BufferRule> bufferRules;
    bool bufferCommands{};
    float buffer_filter(const Data &data,const DrawArgs &args,float fallback=0) const;
    struct ShaderGroup {
        std::vector<Id> ids;
        float filter=1;
        unsigned share{};
    };
    std::unordered_map<uint64_t,ShaderGroup> shaderOverrides;
    std::vector<CrossIBFilters> vertexFilters;
    std::unordered_map<u32,std::vector<DrawRange>> ranges;
    std::vector<DrawRange> anyCount;
    std::unordered_map<u32,std::vector<DrawRange>> vertexRanges;
    std::vector<DrawRange> anyVertices;
    std::vector<Key> keys;
    std::map<Id,Preset> presets;
    std::map<string,size_t> failures;
    std::vector<ShaderRule> patches;
    std::vector<ShaderIssue> shaderIssues;
    std::vector<ShaderPredicate> predicates;
    std::vector<ShaderPredicate> pipelinePredicates;
    std::vector<NativeMenu> menus;
    struct AnimationClock {
        Id seconds{},frame{},active{};
        bool original{}; // Unmodified time/frame_number of an existing script.
        Id driver{}; // One-based for tracks with an explicit playback duration.
        std::optional<float> previous;
        SectionSource source;
    };
    std::vector<Animation> animations;
    std::vector<AnimationClock> animationClocks;
    std::vector<AnimationDriver> animationDrivers;
    std::vector<AnimationCurve> animationCurves;
    // The performance on stage, for the variables of a script.
    struct MotionClock {
        string set; // the folder's name in lower case, empty for any
        Id active{},time{},phase{};
        SectionSource source;
    };
    std::vector<MotionClock> motionClocks;
    void animation_outputs(auto visit) const {
        for (const auto &clock:motionClocks) {
            visit(clock.active);visit(clock.time);visit(clock.phase);
        }
        for (const auto &clock:animationClocks) {
            visit(clock.seconds);visit(clock.frame);visit(clock.active);
        }
        for (const auto &driver:animationDrivers) {
            visit(driver.phase);visit(driver.value);visit(driver.finished);visit(driver.playing);
        }
        for (const auto &rule:transitions) {
            visit(rule.active);visit(rule.progress);
        }
        for (const auto &curve:animationCurves) {
            visit(curve.target);
            for (const auto &point:curve.points) visit(point.weight);
        }
    }
    EngineState engine;
    std::vector<NodeInputs> nodeInputs;
    std::vector<BoneRuleInputs> boneRuleInputs;
    std::vector<MaterialInputs> materialInputs;
    std::vector<EffectInputs> effectInputs;
    std::vector<ScriptSound> sounds;
    std::unordered_map<Id,u32> soundIds;
    std::vector<Id> soundCommands;
    std::vector<TransitionRule> transitions;
    std::unordered_map<Id,u32> transitionIds;
    std::vector<Id> transitionCommands;
    std::unordered_map<Id,PaletteBindings> palettes;
    std::vector<Id> menuCommands;
    std::vector<MaterialRule> materials;
    struct { Id mask{},alpha{},channel{},invert{},kind{},composite{}; } translucency;
    // First expression read of each $ variable: source file index and line.
    struct Source { string path; std::vector<std::pair<u32,string>> parts; u32 pack=Pack::none; };
    std::vector<Source> sources;
    // The file or entry part that holds a line, and the line within it.
    std::pair<string,u32> locate(SectionSource at) const {
        std::pair<string,u32> found{{},at.line};
        if (at.file>=sources.size()) return found;
        const auto &source=sources[at.file];
        found.first=source.path;
        for (const auto &[start,part]:source.parts)
            if (at.line>=start) found={part,at.line-start+1};
        return found;
    }
    std::vector<UnprovidedRead> unprovided;
    std::vector<Pack> packs;
    std::vector<PackNeed> packNeeds;
    struct Repeated {string name;SectionSource first,again;};
    std::vector<Repeated> repeated;
    struct Reordered {u32 hash{};string first,second;SectionSource firstSource,secondSource;};
    std::vector<Reordered> reordered;
    std::array<Id,2> cursorImages{}; // mask and colour

    Id intern(string n) {
        if (auto it=names.find(n);it!=names.end()) return it->second;
        const auto id=Id(symbols.size());
        symbols.push_back(std::move(n));
        names.emplace(symbols[id].name,id);
        return id;
    }
    // One member of a register family, for an index known only at run time.
    std::unordered_map<Id,std::vector<Id>> elements;
    Id element(Id family,unsigned index) {
        auto &ids=elements[family];
        if (ids.empty()) ids.resize(symbols[family].slot);
        auto &id=ids[index];
        if (!id) id=intern(symbols[family].name+std::to_string(index));
        return id;
    }
    Id expr(Expr e) { exprs.push_back(e); return Id(exprs.size()-1); }
    // Folds live reads into comparisons and commands, on the loading thread.
    void specialize();
    void finish_specialization();
};
} // namespace ef::script
