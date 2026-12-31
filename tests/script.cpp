#include "script/scripts.h"
#include "script/compiler/verified_shader.h"
#include "vulkan/frame/activity.h"
#include <fstream>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << "Check failed at " << __LINE__ << ": " #x "\n"; return 1; } } while (0)
namespace fs = std::filesystem;
static int legacy_commands() {
    const fs::path mods="legacy-commands-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"data.buf",std::ios::binary).write("ABCDEFGH",8);
    std::ofstream(mods/"model.ini")<<R"([ResourceSource]
filename=data.buf
stride=4
[ResourceResult]
[ResourceScratch]
[TextureOverrideModel]
hash=deadbeef
match_index_count=3
analyse_options = deferred_ctx_immediate dump_rt dump_vb
__________________________
cloth mesh
if first_instance == 0
    ResourceResult = no_view_cache copy ResourceSource
else
    ResourceResult = copy_description no_view_cache ResourceSource
endif
ResourceScratch = unless_null no_view_cache ref ResourceResult
ResourceScratch = no_view_cache null unless_null
run = CustomShaderUpdate
post dump = txt ResourceResult
(Marker slide bar)
handling = skip
vb0 = reference ResourceResult no_view_cache
vb1 = ref ResourceSource
drawindexed = 3,0,0
[CustomShaderUpdate]
cs = update.hlsl
cs-t0 = no_view_cache ref ResourceSource->Region(4, 4)
cs-u0 = ref no_view_cache ResourceScratch
dispatch=1,1,1
)";
    ef::Scripts vm;
    unsigned calls=0;
    vm.set_dispatch([&](const auto &,ef::Compute &cs) {
        auto in=cs.inputs[0].read();
        auto out=cs.uav[0].write();
        if (in.size()!=4 || in[0]!='E' || out.size()!=8) return false;
        out[1]=in[0];
        ++calls;
        return true;
    });
    vm.load(mods);
    CHECK(!vm.stats().invalid);
    ef::Input input{0xdeadbeef,3};
    for (unsigned i=0;i<2;++i) {
        input.start=i;
        const auto out=vm.execute(input);
        CHECK(!out.failed && out.skip && out.draws.size()==1 && calls==i+1);
        auto &vb=out.draws.front().slots.vb;
        CHECK(vb[0].read()[0]==(i?0:'A') && vb[0].read()[1]=='E' && vb[1].read()[1]=='B');
    }
    // Only headings in legacy scripts are tolerated. An unsupported
    // assignment must still fall back before skipping the original draw.
    std::ofstream(mods/"model.ini",std::ios::app)
        <<"[TextureOverrideBad]\nhash=12344321\nmatch_index_count=3\nhandling=skip\nunknown = true\n";
    vm.load(mods);
    auto bad=vm.execute({0x12344321,3});
    CHECK(vm.stats().invalid==1 && bad.failed && !bad.skip);

    // Options without a meaning here leave the operand alone. Anything
    // else in front of it is an error rather than an empty binding.
    std::ofstream(mods/"model.ini")<<R"([ResourceA]
filename=data.buf
stride=4
[ResourceTyped]
type=Buffer
format=28
[ResourceImage]
filename=picture.bmp
[Constants]
global $format=dxgi_format_r16g16_float
global $number=0
[TextureOverrideOptions]
hash=50000001
match_index_count=3
handling=skip
vb0=mono ref ResourceA
vb1=ref raw ResourceA
vb2=set_viewport reference ResourceA mono
vb3=resolve_msaa ResourceA
ps-t0=raw unless_null ResourceA
$number=ResourceTyped->Format
drawindexed=3,0,0
[TextureOverrideUnknown]
hash=50000002
match_index_count=3
handling=skip
vb0=stereo2mono ref ResourceA
drawindexed=3,0,0
[TextureOverrideOffset]
hash=50000003
match_index_count=3
handling=skip
vb0->ElementOffset(POSITION,0)=12
drawindexed=3,0,0
[TextureOverrideFormat]
hash=50000004
match_index_count=3
handling=skip
if dxgi_format_r8g8b8a8==0
drawindexed=3,0,0
endif
[TextureOverrideMatch]
match_format=31
match_priority=2
$snorm=1
)";
    vm.load(mods);
    auto options=vm.execute({0x50000001,3});
    CHECK(!options.failed && options.draws.size()==1 && vm.value("$\\mods\\model.ini\\number")==28);
    CHECK(vm.value("$\\mods\\model.ini\\format")==34);
    for (int i=0;i<4;++i) CHECK(options.draws[0].slots.vb[i].read()[0]=='A');
    CHECK(options.draws[0].slots.vb[3].data!=options.draws[0].slots.vb[0].data);
    CHECK(vm.execute({0x50000002,3}).reason=="unknown option stereo2mono in vb0=stereo2mono ref resourcea");
    CHECK(vm.execute({0x50000003,3}).reason=="element offset" && vm.execute({0x50000004,3}).reason=="unknown format");
    return 0;
}

// A faulty line in one section leaves the others on the same mesh alone.
static int isolation() {
    const fs::path mods="isolation-case/Mods";
    fs::create_directories(mods/"a");
    fs::create_directories(mods/"b");
    fs::create_directories(mods/"c");
    std::ofstream(mods/"a/a.buf",std::ios::binary).write("ABCDEFGH",8);
    std::ofstream(mods/"a/good.ini")<<R"(namespace=good
[Constants]
global $draws=0
[ResourceA]
filename=a.buf
stride=8
[ResourceOut]
[CustomShaderOnce]
max_executions_per_frame=1
cs=once.hlsl
ResourceOut=copy ResourceA
cs-u0=ref ResourceOut
dispatch=1,1,1
[TextureOverrideGood]
hash=10000001
match_index_count=3
$draws=$draws+1
run=CustomShaderOnce
handling=skip
vb0=ref ResourceA
vb1=ref ResourceOut
drawindexed=3,0,0
[TextureOverrideMissing]
hash=10000002
match_index_count=3
run=CommandListNowhere
preset=Nowhere
handling=skip
vb0=ref ResourceA
vb1=ref ResourceNowhere
drawindexed=3,0,0
[TextureOverrideHidden]
hash=10000003
match_index_count=3
handling=skip
run=CommandListNowhere
[TextureOverrideHide]
hash=10000004
match_index_count=3
handling=skip
[TextureOverrideReplace]
hash=10000004
match_index_count=3
unknown=1
drawindexed=3,0,0
[TextureOverrideReplacePart]
hash=10000005
match_index_count=3
handling=skip
drawindexed=3,0,0
)";
    std::ofstream(mods/"b/bad.ini")<<R"(namespace=bad
[Constants]
global $a=1
bogus=3
global $b=2
$c=unknown_operand
global $d=4
[Present]
bogus=4
if unknown_operand
$wrong=1
else
$wrong=2
endif
run=CommandListTick
[CommandListTick]
x100=unknown_operand
$ticks=$ticks+1
[KeyStep]
key=k
type=cycle
$step=1,2
run=CommandListKey
[CommandListKey]
bogus=5
$pressed=$pressed+1
[TextureOverrideBad]
hash=10000001
match_index_count=3
$touched=1
if first_index==0
unknown=1
endif
[TextureOverrideFirst]
hash=10000001
match_index_count=3
match_priority=-1
$first=1
unknown=1
[TextureOverrideAfter]
hash=10000005
match_index_count=3
$touched=2
post x100=unknown_operand
)";
    ef::Scripts vm;
    unsigned calls=0;
    vm.set_dispatch([&](const auto &,ef::Compute &cs) {
        cs.uav[0].write()[0]='Z';
        ++calls;
        return true;
    });
    vm.load(mods);
    const auto value=[&](const char *name){return vm.value(std::string("$\\bad\\")+name);};
    CHECK(vm.stats().missingReferences==4 && value("a")==1 && value("b")==2 && value("c")==0 && value("d")==4);
    ef::Frame frame;
    frame.pressed=[&](std::string_view key){return key=="k" && frame.time==2;};
    for (frame.time=1;frame.time<4;++frame.time) vm.present(frame);
    CHECK(value("wrong")==2 && value("ticks")==3 && value("step")==1 && value("pressed")==1);

    for (unsigned pass=0;pass<2;++pass) {
        // The repeated run may take the frame limit again, and nothing that
        // the failed sections did remains.
        const auto out=vm.execute({0x10000001,3});
        CHECK(!out.failed && out.skip && out.draws.size()==1 && value("touched")==0 && value("first")==0);
        const auto &vb=out.draws.front().slots.vb;
        CHECK(vb[0].read()[0]=='A' && vb[1].read()[0]=='Z' && vm.value("$\\good\\draws")==pass+1);
        vm.present({});
    }
    CHECK(calls==4 && vm.execute({0x10000001,3,1}).draws.size()==1 && value("touched")==1);
    auto out=vm.execute({0x10000002,3});
    CHECK(!out.failed && out.skip && out.draws.size()==1 && out.draws[0].slots.vb[0].read()[0]=='A' &&
          !out.draws[0].slots.vb[1].data);
    // An undeclared replacement must not leave a hole in the model, nor
    // must a replacement that failed next to the section hiding the mesh.
    out=vm.execute({0x10000003,3});
    CHECK(out.failed && !out.skip && out.reason=="missing commandlist\\good\\nowhere");
    out=vm.execute({0x10000004,3});
    CHECK(out.failed && !out.skip && out.draws.empty());
    // Commands after the draw belong to their section too.
    out=vm.execute({0x10000005,3});
    CHECK(!out.failed && out.skip && out.draws.size()==1 && value("touched")==1);
    return 0;
}

// Section settings are not commands, and a line without a value is none.
static int section_settings() {
    const fs::path mods="section-settings-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"a.buf",std::ios::binary).write("ABCDEFGH",8);
    std::ofstream(mods/"limit.ini")<<R"(namespace=limit
[TextureOverrideVertexLimitRaise]
hash=20000001
match_index_count=3
override_byte_stride=40
override_vertex_count=9000
uav_byte_stride=4
format=28
width=1
height=1
width_multiply=2.0
height_multiply=2.0
iteration=1,2
expand_region_copy=true
deny_cpu_read=true
)";
    std::ofstream(mods/"model.ini")<<R"(namespace=model
[Constants]
global $kept=5
global $blank =
[ResourceA]
filename=a.buf
stride=8
format=
[TextureOverrideModel]
hash=20000001
match_index_count=3
$kept =
run =
ps-t0 =
vb0=ref ResourceA
vb0 =
handling=skip
drawindexed=3,0,0
[ShaderOverrideNamed]
hash=0123456789abcdef
model=body
depth_filter=none
$kept=6
[ShaderOverrideScoped]
hash=0123456789abcdee
depth_filter=depth_active
$kept=7
)";
    ef::Scripts vm;
    vm.load(mods);
    // Only the condition that cannot be tested rejects its section.
    CHECK(vm.stats().ignoredSettings==11 && vm.stats().invalid==1 && vm.stats().shaderOverrides==1);
    const auto out=vm.execute({0x20000001,3});
    CHECK(!out.failed && out.skip && out.draws.size()==1 && out.draws[0].slots.vb[0].read()[0]=='A');
    CHECK(vm.value("$\\model\\kept")==5 && vm.defined("$\\model\\blank"));
    return 0;
}

// Declarations and names as the DX11 loader reads them.
static int names() {
    const fs::path mods="names-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"a.buf",std::ios::binary).write("ABCDEFGH",8);
    std::ofstream(mods/"hyphen.ini")<<"namespace = My-Lib\n[Constants]\nglobal $on=1\n";
    std::ofstream(mods/"space.ini")<<"namespace = My Lib\n[Constants]\nglobal $on=2\n";
    std::ofstream(mods/"use.ini")<<R"(namespace=use
[ResourceBody-A]
filename=a.buf
stride=4
[ResourceBody]
[PoolTail-B]
pool_size=2
[Constants]
global persist $a=8
persist global $b=5
global locked persist $c=6
locked global $d=7
persist global locked $e=$d-1
global $f
global $poolcount=9
[Present]
$x = $\My-Lib\on
if $\My Lib\on == 2 && $\my lib\on-$\My-Lib\on==1
$y = 1
endif
if ResourceBody-A !== null
$z = ResourceBody-A->Stride-1
endif
if ResourceBody === null
$n = 1
endif
$PoolTail-B[1]=4
$p = $PoolTail-B[1]-$PoolTail-B[0]
$q = $poolcount-1
$r = $a-$b
[TextureOverrideShort]
hash=1234567
match_index_count=3
handling=skip
[TextureOverridePrefixed]
hash=0x22222222
match_index_count=3
handling=skip
[TextureOverrideWrong]
hash=2222222g
match_index_count=3
handling=skip
[ShaderOverrideShort]
hash=0x123456789abcde
handling=skip
)";
    ef::Scripts vm;
    vm.load(mods);
    CHECK(!vm.stats().invalid && vm.stats().shaderOverrides==1);
    vm.present({});
    CHECK(!vm.stats().errors);
    const auto value=[&](const char *name){return vm.value(std::string("$\\use\\")+name);};
    CHECK(value("a")==8 && value("b")==5 && value("c")==6 && value("d")==7 && value("e")==6 && vm.defined("$\\use\\f"));
    CHECK(value("x")==1 && value("y")==1 && value("z")==3 && value("n")==1);
    CHECK(value("p")==4 && value("q")==8 && value("r")==3);
    CHECK(vm.execute({0x01234567,3}).skip && vm.execute({0x22222222,3}).skip && !vm.execute({0x02222222,3}).skip);
    CHECK(vm.diagnostics(32).find("invalid hash 2222222g in textureoverridewrong (Mods\\use.ini)")!=std::string::npos);
    CHECK(vm.shader_overrides(0x123456789abcde,0) && !vm.unprovided().size());
    return 0;
}

// Fixed-function keys of a custom shader, and the loader's own shaders.
static int custom_states() {
    const fs::path mods="custom-states-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"states.ini")<<R"(namespace=states
[CustomShaderEverything]
flags=skip_optimization
blend_state_merge=true
depth_stencil_state_merge=true
rasterizer_state_merge=1
antialiased_line_enable=true
multisample_enable=true
sample_mask=ffffffff
fill=solid
sampler=null
cull=
blend[1]=add one zero
alpha=add one zero
mask=f
stencil_front=always replace keep keep
stencil_ref=1
depth_bias=2
drawindexed=3,0,0
[CustomShaderPlain]
flags=debug
sampler=null
drawindexed=3,0,0
[CustomShaderDepth]
ps=null
drawindexed=3,0,0
[TextureOverrideEverything]
hash=40000001
match_index_count=3
run=CustomShaderEverything
[TextureOverridePlain]
hash=40000002
match_index_count=3
run=CustomShaderPlain
[TextureOverrideDepth]
hash=40000003
match_index_count=3
run=CustomShaderDepth
[TextureOverrideUnclipped]
hash=40000004
match_index_count=3
run=BuiltInCustomShaderDisableScissorClipping
[ShaderOverrideUnclipped]
hash=0123456789abcdef
disable_scissor=true
[Present]
run=CustomShaderLayer
[CustomShaderLayer]
vs=layer.hlsl
ps=layer.hlsl
sampler=point_filter
draw=4,0
)";
    ef::Scripts vm;
    vm.load(mods);
    CHECK(!vm.stats().invalid && !vm.stats().missingReferences && vm.stats().scissorPasses==1);
    const auto states=[](const ef::Output &out) {
        std::string text;
        if (out.failed || out.draws.size()!=1) return std::string("failed");
        if (out.draws[0].graphics) for (const auto &[key,value]:out.draws[0].graphics->states) text+=key+'='+value+';';
        return text;
    };
    CHECK(states(vm.execute({0x40000001,3}))=="blend[1]=add one zero;alpha=add one zero;mask=f;"
          "stencil_front=always replace keep keep;stencil_ref=1;depth_bias=2;");
    CHECK(states(vm.execute({0x40000002,3})).empty());
    const auto depth=states(vm.execute({0x40000003,3}));
    CHECK(depth.starts_with("mask[0]=0;mask[1]=0;") && depth.ends_with("mask[7]=0;"));
    auto out=vm.execute({0x40000004,3});
    CHECK(out.skip && states(out)=="scissor_enable=false;");
    const auto hooks=vm.shader_overrides(0x0123456789abcdef,0);
    ef::Input input{0x50000000,3};
    input.overrides=hooks.get();
    out=vm.execute(input);
    CHECK(out.skip && states(out)=="scissor_enable=false;");
    vm.present({});
    CHECK(vm.overlay().size()==1 && vm.overlay()[0].style->filter==ef::GraphicsPass::Filter::Point);
    return 0;
}

// Every operand of the DX11 loader has a value, and every slot a meaning.
static int operands() {
    const fs::path mods="operands-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"operands.ini")<<R"(namespace=operands
[ResourceRaw]
type=RWByteAddressBuffer
byte_width=64
[ResourceSized]
byte_width=32
[ResourceSource]
type=StructuredBuffer
stride=4
array=4
[PoolSeen]
pool_size=4
[TextureOverrideOperands]
hash=60000001
match_index_count=3
$groups=thread_group_count_x+thread_group_count_y+thread_group_count_z+dispatch_number+indirect_offset
$stages=(cs===-0.0)+(gs===-0.0)+(hs===-0.0)+(ds===-0.0)+(so0===-0.0)+(so3===-0.0)
$slots=(hs-t0===-0.0)+(ds-cb1===-0.0)+(gs-cb13===-0.0)+(cs-u8===-0.0)
$flags=d3d11_bind_shader_resource+d3d11_bind_unordered_access
$bind=ResourceRaw->BindFlags
$free=ps-t9->BindFlags
$masks=vs->cb_mask+ps->srv_mask+gs->cb_mask+cs->cb_size(0)
$dll=dll_sampler_slots+dll_game_targets+dll_game_texture_copy+bb
$left=scissor_left
$bottom=scissor0_bottom
$raw=ResourceRaw->Size
ResourceSized=copy_desc ResourceSource
$sized=ResourceSized->Size
hs-t0=ref ResourceRaw
ds-cb0=null
gs-cb13=ref ResourceRaw
so0=null
special=draw_3dmigoto_overlay
special=upscaling_switch_bb
$PoolSeen[2]=1
$written=PoolSeen->LastFrame(2)
$again=PoolSeen[2]->LastFrame
$never=PoolSeen->LastFrame(1)
$now=frame_number
handling=skip
drawindexed=3,0,0
[TextureOverrideBackBuffer]
hash=60000002
match_index_count=3
handling=skip
ps-t0=bb
drawindexed=3,0,0
)";
    ef::Scripts vm;
    vm.load(mods);
    vm.present({});
    ef::Input input{0x60000001,3};
    input.width=1920;input.height=1080;
    auto out=vm.execute(input);
    CHECK(vm.stats().invalid==1 && !out.failed && out.draws.size()==1 && vm.stats().scissorReads);
    const auto value=[&](const char *name){return vm.value(std::string("$\\operands\\")+name);};
    CHECK(value("groups")==0 && value("stages")==6 && value("slots")==4 && value("flags")==136 && value("dll")==0);
    CHECK(value("bind")==-1 && value("free")==-2 && value("masks")==0 && value("raw")==64 && value("sized")==32);
    CHECK(value("left")==0 && value("bottom")==1080 && value("now")>1);
    CHECK(value("written")==value("now") && value("again")==value("now") && value("never")==0);
    input.scissor={{10,20,30,40}};
    CHECK(!vm.execute(input).failed && value("left")==10 && value("bottom")==40);
    CHECK(vm.execute({0x60000002,3}).reason.starts_with("back buffer as a source"));
    return 0;
}

// The system cursor's bitmaps, for scripts that draw their own pointer.
static int cursor() {
    const fs::path mods="cursor-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"cursor.ini")<<R"(namespace=cursor
[ResourceMask]
[ResourceColor]
[Present]
ResourceMask=cursor_mask
ResourceColor=ref cursor_color
$color=cursor_color!==null
$width=ResourceColor->Width
$mask=ResourceMask->Height
run=CustomShaderPointer
[CustomShaderPointer]
vs=pointer.hlsl
ps=pointer.hlsl
ps-t0=ResourceMask
ps-t1=ResourceColor
draw=4,0
[ShaderRegexDispatch]
shader_model=cs_5_0
$dispatched=1
)";
    ef::Scripts vm;
    vm.load(mods);
    // The game's own dispatches never run commands. Say so.
    CHECK(vm.stats().cursorImages && vm.stats().unsupportedRegex==1 && vm.shader_issues()[0].reason=="shader stage");
    const auto image=[](ef::u32 height) {
        auto data=std::make_shared<ef::Data>();
        data->image=data->ownPixels=true;
        data->width=32;data->height=height;
        data->gamePixels=[](ef::ImagePixels *){return true;};
        return data;
    };
    ef::Frame frame;
    vm.present(frame);
    CHECK(!vm.stats().errors && vm.value("$\\cursor\\color")==0);
    auto &pointer=frame.cursor.emplace();
    pointer.mask=image(32);pointer.color=image(32);
    vm.present(frame);
    const auto width=vm.value("$\\cursor\\width");
    CHECK(vm.value("$\\cursor\\color")==1 && width==32 && vm.value("$\\cursor\\mask")==32);
    CHECK(vm.overlay().size()==1 && vm.overlay()[0].textures.size()==2);
    const auto first=vm.overlay()[0].textures[0].view.data,second=vm.overlay()[0].textures[1].view.data;
    CHECK(first->ownPixels && first!=second);
    // The same shape needs no second upload in the next frame.
    vm.present(frame);
    CHECK(vm.overlay()[0].textures[0].view.data==first && vm.overlay()[0].textures[1].view.data==second);
    pointer.mask=image(64);pointer.color.reset();
    vm.present(frame);
    CHECK(vm.value("$\\cursor\\color")==0 && vm.value("$\\cursor\\mask")==64);
    return 0;
}

// Repeated sections and equal priorities run as before. They are listed
// because the DX11 loader reads them differently.
static int order() {
    const fs::path mods="order-case/Mods";
    fs::create_directories(mods/"b");
    std::ofstream(mods/"a.ini")<<R"(namespace=one
[Constants]
global $n=0
[Constants]
global $m=2
[CommandListStep]
$n=$n+1
[TextureOverrideZulu]
hash=70000001
match_index_count=3
$last=1
run=CommandListStep
[TextureOverrideAlpha]
hash=70000001
match_index_count=3
$last=2
[TextureOverrideOther]
hash=70000001
match_index_count=6
[TextureOverrideFirst]
hash=70000001
match_index_count=3
match_priority=-1
)";
    std::ofstream(mods/"b/b.ini")<<"namespace=one\n[CommandListStep]\n$n=$n+10\n[TextureOverrideZulu]\nhash=70000002\n";
    std::ofstream(mods/"b/c.ini")<<"namespace=two\n[CommandListStep]\n$n=1\n";
    ef::Scripts vm;
    vm.load(mods);
    CHECK(!vm.execute({0x70000001,3}).failed && vm.value("$\\one\\n")==11 && vm.value("$\\one\\last")==2);
    CHECK(vm.stats().repeatedSections==2 && vm.stats().reorderedOverrides==1);
    const auto notes=vm.order_notes();
    CHECK(notes=="Repeated section one\\commandliststep Mods\\b\\b.ini:2 first Mods\\a.ini:6\n"
                 "Repeated section one\\textureoverridezulu Mods\\b\\b.ini:4 first Mods\\a.ini:8\n"
                 "Override order hash=70000001 one\\zulu Mods\\a.ini:8 runs before one\\alpha Mods\\a.ini:13\n");
    CHECK(vm.order_notes(1).ends_with("first Mods\\a.ini:6\nMore of these: 2\n"));
    return 0;
}

static int label_guard() {
    const fs::path mods="text-signature-case/Mods";
    fs::create_directories(mods);
    const auto path=mods/"hover_label_text_printer.hlsl";
    constexpr std::array<unsigned char,32> expected{
        0xed,0xea,0xaf,0xf3,0xf1,0x77,0x4a,0xd2,0x88,0x86,0x73,0x77,0x0c,0x6d,0x64,0x09,
        0x7e,0x39,0x1b,0xc3,0x62,0xd7,0xd6,0xfb,0x34,0x98,0x2d,0xdf,0x0e,0xfd,0x18,0xcb
    };
    for (auto text:{"abc\n","abc\r\n"}) {
        std::ofstream(path,std::ios::binary)<<text;
        CHECK(ef::script::verified_shader(path,expected));
    }
    std::ofstream(path,std::ios::binary)<<"abc\r\nchanged";
    CHECK(!ef::script::verified_shader(path,expected));
    // Matching the filename and state is insufficient to replace a GS.
    std::ofstream(mods/"label.ini")<<R"([Present]
run=CustomShaderLabel
[CustomShaderLabel]
vs=hover_label_text_printer.hlsl
gs=hover_label_text_printer.hlsl
ps=hover_label_text_printer.hlsl
depth_clip_enable=false
cull=none
blend=add one inv_src_alpha
topology=point_list
run=BuiltInCommandListUnbindAllRenderTargets
o0=set_viewport no_view_cache bb
draw=4096,0
)";
    ef::Scripts vm;
    vm.load(mods);
    vm.present();
    CHECK(!vm.stats().invalid && !vm.stats().errors && vm.overlay().size()==1);
    const auto &item=vm.overlay().front();
    CHECK(!item.textInstances && item.style && item.style->unsupported);
    return 0;
}

static int live_conditions() {
    const fs::path mods="live-conditions-case/Mods";
    fs::create_directories(mods);
    std::ofstream(mods/"actor.ini")<<R"(namespace=actor
[Constants]
global persist $mode=0
global $slot=2
[ResourceSaved]
[TextureOverrideActor]
hash=deaf0011
match_index_count=3
$mode=first_index-1
if $mode==-1 && $slot && (vs-cb2->Size==64 || vs-cb1->Size==64 || vs-cb3->Size==64) && vs-cb[$slot]->Offset==32
    ResourceSaved=ref vs-cb2
elif !$mode || $mode<-1 || ($mode>1 && vs-cb3->Size==64)
    ResourceSaved=ref vs-cb4
    store=$slot,ResourceSaved,9999
else
    ResourceSaved=unless_null ref vs-cb5
endif
vs-cb1=ref ResourceSaved
ps-cb1=ref ResourceSaved
vs-t0=ref ResourceSaved
ps-t0=ref ResourceSaved
vb0=ref ResourceSaved
ib=ref ResourceSaved
handling=skip
drawindexed=3,0,0
if first_index==2
    ResourceSaved=null
    ResourceSaved=null
endif
)";
    ef::Scripts vm;
    vm.load(mods);
    CHECK(!vm.stats().invalid);
    auto source=std::make_shared<ef::Data>();
    source->bytes=std::make_shared<ef::Bytes>(96);
    const ef::View window{source,32,64,-1,17,1.5f};
    std::vector<std::string> reads;
    ef::Input in{0xdeaf0011,3};
    in.resolve=[&](std::string_view name) {
        reads.emplace_back(name);
        if (name=="vs-cb2") return window;
        if (name=="vs-cb4") return ef::View{source,0,16};
        return ef::View{};
    };
    auto saved=[&](const ef::Output &result) {
        if (!result.skip || result.failed || result.draws.size()!=1) return false;
        const auto &slots=result.draws.front().slots;
        using S=ef::DrawSlots;
        const auto snapshot=window.record();
        return slots.ib==snapshot && slots.vb[0]==snapshot &&
               slots.get(S::VertexConstants,1)==snapshot && slots.get(S::PixelConstants,1)==snapshot &&
               slots.get(S::VertexViews,0)==snapshot && slots.get(S::PixelViews,0)==snapshot;
    };
    CHECK(saved(vm.execute(in)));
    CHECK(reads.size()==1 && reads.back()=="vs-cb2");
    in.first=1;
    CHECK(vm.execute(in).failed && vm.value("$\\actor\\mode")==-1);
    CHECK(reads.size()==2 && reads.back()=="vs-cb4");
    in.first=2;
    CHECK(saved(vm.execute(in)) && vm.value("$\\actor\\mode")==1);
    CHECK(reads.size()==3 && reads.back()=="vs-cb5");
    return 0;
}

static int frame_operands() {
    const fs::path mods="frame-operands-case/Mods", pack=mods/"native";
    fs::create_directories(pack);
    std::ofstream(mods/"legacy.ini")<<R"(namespace=legacy
[Present]
$dt=frame_time
$rate=fps
$capture=hunting*2+frame_analysis
$visible=cursor_showing
$screen=cursor_screen_x+cursor_screen_y
$window=cursor_window_x+cursor_window_y
$hotspot=cursor_hotspot_x+cursor_hotspot_y
$normalized=cursor_x+cursor_y
$api=stereo_active+stereo_available+sli+dx12
)";
    std::ofstream(pack/"ef-vulkan.mod")<<"version=1\nrequires=base-textures\nentry=main.ini\n";
    std::ofstream(pack/"main.efvk")<<"namespace=native\n[Present]\n$screen=cursor_screen_x+cursor_screen_y\n";
    ef::Scripts vm;
    vm.load(mods);
    CHECK(vm.stats().nativeEntries==1 && vm.stats().cursorShowing && vm.stats().cursorHotspot);
    ef::Frame f;
    f.width=800;f.height=600;f.cursorX=.25f;f.cursorY=.5f;
    f.frameTime=.02f;f.fps=50;f.hunting=true;f.frameAnalysis=true;
    f.cursor=ef::Frame::Cursor{-100,350,200,300,3,4,true};
    vm.present(f);
    CHECK(!vm.stats().invalid && !vm.stats().errors);
    CHECK(vm.value("$\\legacy\\dt")==.02f && vm.value("$\\legacy\\rate")==50);
    CHECK(vm.value("$\\legacy\\capture")==3 && vm.value("$\\legacy\\visible")==1);
    CHECK(vm.value("$\\legacy\\screen")==250 && vm.value("$\\native\\screen")==500);
    CHECK(vm.value("$\\legacy\\window")==500 && vm.value("$\\legacy\\hotspot")==7);
    CHECK(vm.value("$\\legacy\\normalized")==.75f && vm.value("$\\legacy\\api")==0);
    f.frameAnalysis=false;f.cursor.reset();
    vm.present(f);
    CHECK(vm.value("$\\legacy\\screen")==500 && vm.value("$\\legacy\\window")==500);
    CHECK(vm.value("$\\legacy\\capture")==2 && !vm.value("$\\legacy\\visible") && !vm.value("$\\legacy\\hotspot"));
    return 0;
}

int main() {
    CHECK(legacy_commands()==0);
    CHECK(isolation()==0);
    CHECK(section_settings()==0);
    CHECK(names()==0);
    CHECK(custom_states()==0);
    CHECK(operands()==0);
    CHECK(cursor()==0);
    CHECK(order()==0);
    CHECK(live_conditions()==0);
    CHECK(frame_operands()==0);
    CHECK(label_guard()==0);
    fs::path base="script-case", dir=base/"Mods";
    fs::create_directories(dir);
    fs::create_directories(base/"Core/EFMI");
    fs::create_directories(base/"qaqm/cache");
    std::ofstream(base/"d3dx.ini") << "[Include]\ninclude = qaqm\\root.ini\ninclude_recursive = Mods\n";
    std::ofstream(base/"qaqm/root.ini") << "[IncludePersist]\ninclude=active.ini\n";
    std::ofstream(base/"qaqm/active.ini") << "[IncludeOne]\ninclude=cache\\enabled.ini\ninclude=root.ini\n";
    std::ofstream(base/"qaqm/cache/enabled.ini") << "namespace=QAQM\\Persist\\Bridge_Test\n[Constants]\n"
        "global persist $Scale=1.0003\nglobal persist $active=1\n";
    std::ofstream(base/"qaqm/cache/disabled.ini") << "namespace=QAQM\\Persist\\Bridge_Test\n[Constants]\nglobal $active=0\n";
    std::ofstream(base/"d3dx_user.ini") << "[Constants]\n$\\qaqm\\persist\\bridge_test\\scale = 0.75\n";
    const unsigned token=(GetCurrentProcessId()%0xfffffe)+1;
    std::ofstream(dir/"activity.ini") << "namespace=QAQM\\Activity\n[Constants]\nglobal $token=0\n"
        "post $token="<<token<<"\nglobal $m0=0\n[Present]\n$m0=$\\test\\enabled\n";
    std::ofstream(base/"Core/EFMI/main.ini") << R"(namespace=EFMIv1
[Constants]
global $ready=1
[CommandListCallback_Component_DrawCustom]
[CommandListComponent_DrawInstances]
if $ready && !($gpu_posed == 0)
 run = CommandListCallback_Component_DrawCustom
endif
)";
    std::ofstream(dir/"mod.ini") << R"(namespace=test
[Constants]
global $object=0
global $enabled=0
global $key=0
[KeyChange]
key = alt 1
type=cycle
$key=0,1
[Present]
if $object
  $enabled=1
  post $object=0
endif
[TextureOverrideA]
hash=12345678
match_index_count=3
$object=1
if $enabled && DRAW_TYPE == 4
 $\EFMIv1\gpu_posed=1
 CommandList\EFMIv1\Callback_Component_DrawCustom = ref CommandListMesh
 run=CommandList\EFMIv1\Component_DrawInstances
endif
[CommandListMesh]
handling = skip
local $index = 2
$PoolWeights[$index+1]=5
if $key
  drawindexed = 3,0,0
elif $PoolWeights[3] == 5 && vs->cb_size(1)==4096
  ib=ref ResourceIndex
  vb0=ref ResourceVertices
  drawindexed=INDEX_COUNT, 1, -1
  drawindexed=3, 4, 0
else
  drawindexed=1,0,0
endif
[ResourceIndex]
filename=data.ib
format=DXGI_FORMAT_R16_UINT
[ResourceVertices]
type=Buffer
stride=8
filename=data.vb
[TextureOverrideFail]
hash=01020304
match_index_count=3
handling=skip
run=CommandListTypo
[TextureOverrideFailBranch]
hash=ff000000
match_index_count=3
if asdf ? 1
handling=skip
endif
[TextureOverrideFunctions]
hash=ff000001
match_index_count=3
local $v=first_vertex
$clamped=saturate($v)
$direction=sign($v)
$halved=$v >> 1
$high=1 << 31
$sample=random($v)
if abs(tan(atan(0.75))-0.75)<0.00001 && abs(sin(asin(0.5))-cos(acos(0.5)))<0.00001
    if trunc(-1.75)==-1 && rsqrt(4)==0.5 && abs(log(exp(2))-2)<0.00001 && exp2(3)==8
        if saturate(nan)===0 && sign(nan)==0 && sign(-0)===0 && random(-0)===0
            handling=skip
        endif
    endif
endif
[TextureOverrideOnlyRegion]
hash=0fab0fab
match_index_count=55
match_first_index=10
match_first_vertex=-2
handling=skip
[TextureOverrideSecondRegion]
hash=1fab0fab
match_index_count=55
match_first_index=22
handling=skip
[TextureOverrideVariableSize]
hash=2fab0fab
match_first_index=99
handling=skip
[ResourceShortIndices]
type=Buffer
format=R16_UINT
data=0 1 2 3 4 5 6
[ResourceLongIndices]
type=Buffer
format=R32_UINT
data=0 1 2 3
[TextureOverrideReplay]
hash=3fab0fab
match_index_count=3
handling=skip
draw=from_caller
ib=ref ResourceShortIndices->Region(2,12)
drawindexed=auto
ib=ref ResourceLongIndices
drawindexedinstanced=auto
[ResourceSource]
type=RWTexture2D
width=128
height=64
mips=6
format=R8G8B8A8_UNORM
[ResourceTarget]
type=Texture2D
[ResourceSmall]
type=Texture2D
width=32
height=8
width_multiply=0.5
mips=1
[ResourceSingle]
type=Texture2D
width=1
height=1
[ResourceHeight]
type=Buffer
stride=16
array=16
[TextureOverrideHeight]
hash=babababa
match_index_count=3
if !@ResourceTarget
 ResourceTarget=copy_desc ResourceSource
 ResourceSmall=copy_desc ResourceSource
 ResourceSingle=copy_desc ResourceSource
 $builds=$builds+1
endif
if ResourceTarget->Width==128 && ResourceTarget->Height==64 && ResourceTarget->Mips==6 && ResourceSmall->Width==16 && ResourceSmall->Height==8 && ResourceSmall->Mips==1 && ResourceSingle->Width==1 && ResourceSingle->Height==1
 vs-cb2=copy ResourceHeight
endif
post vs-cb2=null
)";
    ef::Scripts vm;
    vm.load(dir);
    CHECK(vm.value("$\\QAQM\\Persist\\Bridge_Test\\Scale")==.75f);
    CHECK(vm.value("$\\QAQM\\Persist\\Bridge_Test\\active")==1);
    ef::Input in{0x12345678,3};
    in.vsSize[1]=4096;
    CHECK(vm.interested(in.hash,3,0));
    CHECK(vm.wants_draw(3,17,-1) && vm.wants_draw(55,10,-2) && vm.wants_draw(55,22,55));
    CHECK(!vm.wants_draw(55,11,-2) && !vm.wants_draw(55,10,0));
    CHECK(vm.wants_draw(56,99,4) && !vm.wants_draw(56,22,4));
    CHECK(vm.interested(0x0fab0fab,55,10,-2) && !vm.interested(0x0fab0fab,55,10,0));
    auto a=vm.execute(in);
    CHECK(a.matched && !a.skip && !a.failed && a.draws.empty());
    vm.present();
    CHECK(vm.value("$\\test\\object")==0 && vm.value("$\\test\\enabled")==1);
    ef::Activity channel;
    channel.configure(vm);
    channel.publish(vm,1.f);
    auto mapping=OpenFileMappingW(FILE_MAP_READ,FALSE,(L"Local\\QAQR.Activity.v1."+std::to_wstring(token)).c_str());
    CHECK(mapping);
    auto values=static_cast<const DWORD *>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,28));
    CHECK(values && values[0]==0x31524151 && values[3]==token && values[5]==1);
    CHECK(std::bit_cast<float>(values[4])==1.f);
    channel.publish(vm,2.f);
    CHECK(std::bit_cast<float>(values[4])==2.f && !(values[2]&1));
    UnmapViewOfFile(values);CloseHandle(mapping);
    auto b=vm.execute(in);
    if (b.failed) std::cerr << b.reason << '\n';
    CHECK(!b.failed && b.skip && b.draws.size()==2);
    CHECK(b.draws[0].draw.base==-1 && b.draws[1].draw.first==4);
    CHECK(b.draws[0].slots.ib.data->stride==2 && b.draws[0].slots.vb[0].data->stride==8);
    ef::Frame key;
    key.pressed=[](auto n){return n=="alt 1";};
    vm.present(key);
    vm.present(key);
    CHECK(vm.execute(in).draws.size()==1 && vm.stats().keyActivations==1);
    in.hash=0x01020304;
    auto f=vm.execute(in);
    CHECK(f.failed && !f.skip && f.draws.empty());
    in.hash=0xff000000;
    CHECK(vm.execute(in).failed);
    ef::Input math{0xff000001,3};
    for (int baseVertex:{-3,3}) {
        math.base=baseVertex;
        const auto result=vm.execute(math);
        CHECK(!result.failed && result.skip);
        CHECK(vm.value("$\\test\\clamped")==float(baseVertex>0));
        CHECK(vm.value("$\\test\\direction")==(baseVertex>0?1:-1));
        CHECK(vm.value("$\\test\\halved")==(baseVertex>0?1:-2));
        CHECK(vm.value("$\\test\\high")==-2147483648.f);
        const auto normalized=vm.value("$\\test\\sample")/baseVertex;
        CHECK(normalized>=0 && normalized<1);
    }
    in.hash=0xbabababa;
    in.first=18;in.instances=2;in.start=4;
    for(int i=0;i<2;++i) {
        auto result=vm.execute(in);
        CHECK(!result.failed && result.skip && result.draws.size()==1);
        CHECK(result.draws[0].slots.get(ef::DrawSlots::VertexConstants,2).size()==256 && result.draws[0].draw.first==18);
        CHECK(result.draws[0].instances==2 && result.draws[0].start==4);
    }
    CHECK(vm.value("$\\test\\builds")==1);
    auto caller=in;
    caller.hash=0x3fab0fab;caller.base=-3;
    auto replay=vm.execute(caller);
    CHECK(!replay.failed && replay.skip && replay.draws.size()==3);
    const auto &orig=replay.draws[0],&one=replay.draws[1],&many=replay.draws[2];
    CHECK(orig.draw.count==3 && orig.draw.first==18 && orig.draw.base==-3 && orig.instances==2 && orig.start==4);
    CHECK(one.draw.count==6 && one.draw.first==0 && one.draw.base==0 && one.instances==1 && one.start==0);
    CHECK(many.draw.count==4 && many.draw.first==0 && many.draw.base==0 && many.instances==2 && many.start==4);
    std::ofstream(dir/"seed.bin",std::ios::binary).write("ABCDEFGH",8);
    std::ofstream(dir/"versions.ini") << R"(namespace=cache
[ResourceSeed]
filename=seed.bin
stride=4
[ResourceValues]
[ResourceAlias]
[TextureOverrideTemporary]
hash=55555554
match_index_count=3
handling=skip
if first_instance == 0
    ResourceAlias=ref ResourceSeed
elif first_instance == 1
    ResourceAlias=null
    x100=unknown_operand
elif first_instance == 2
    ResourceAlias=unless_null null
else
    ResourceAlias=null
endif
vb0=ref ResourceAlias
drawindexed=3,first_instance,0
[TextureOverrideVersions]
hash=55555555
match_index_count=3
handling=skip
ResourceValues=copy ResourceSeed
ResourceAlias=ref ResourceValues
vb0=ref ResourceValues
vb1=ref ResourceAlias->Region(4,4)
drawindexedinstanced=3,1,0,0,0
clear=ResourceAlias
drawindexedinstanced=3,1,0,0,1
ResourceValues->Region(4,4)=copy ResourceSeed->Region(0,4)
drawindexedinstanced=3,1,0,0,2
run=CustomShaderWrite
drawindexedinstanced=3,1,0,0,3
[CustomShaderWrite]
cs=write.hlsl
cs-u0=ref ResourceValues
dispatch=1,1,1
[TextureOverrideHeadCache]
hash=56565656
match_index_count=3
if $source !== @vb0 || $at != vb0->Offset
    $source = @vb0
    $at = vb0->Offset
    $rebuilds = $rebuilds + 1
endif
$start = vb0->Offset - FIRST_VERTEX * vb0->Stride
$index = ib->Offset
ResourceValues = ref vb0
ResourceAlias = copy ResourceValues
if @ResourceValues === @vb0 && @ResourceAlias !== @vb0 && !@vb1
    $identities = 1
endif
)";
    vm.set_dispatch([](const auto &,ef::Compute &cs) {
        cs.uav[0].write()[4]='Z';
        return true;
    });
    vm.load(dir);
    // Clearing an already initialized temporary must roll back on failure.
    // A later clear must not invalidate the earlier packet's geometry.
    ef::Input temporary{0x55555554,3};
    auto seeded=vm.execute(temporary);
    CHECK(!seeded.failed && seeded.draws.size()==1 && seeded.draws[0].slots.vb[0].data);
    temporary.start=1;
    CHECK(vm.execute(temporary).failed);
    temporary.start=2;
    auto kept=vm.execute(temporary);
    CHECK(!kept.failed && kept.draws.size()==1 && kept.draws[0].draw.first==2);
    CHECK(kept.draws[0].slots.vb[0].data==seeded.draws[0].slots.vb[0].data);
    temporary.start=3;
    auto cleared=vm.execute(temporary);
    CHECK(!cleared.failed && cleared.draws.size()==1 && !cleared.draws[0].slots.vb[0].data);
    CHECK(seeded.draws[0].slots.vb[0].read().size()==8);
    in.hash=0x55555555;
    const auto shaders=vm.compute_files();
    CHECK(shaders.size()==1 && shaders[0].filename()=="write.hlsl");
    auto versions=vm.execute(in);
    CHECK(!versions.failed && versions.draws.size()==4);
    auto byte=[&](size_t i,int slot) {return versions.draws[i].slots.vb[slot].read()[0];};
    CHECK(byte(0,0)=='A' && byte(1,0)==0);
    CHECK(byte(0,1)=='E' && byte(1,1)==0 && byte(2,1)=='A' && byte(3,1)=='Z');
    CHECK(versions.draws[3].start==3 && versions.draws[2].slots.vb[0].read()[4]=='A');
    CHECK(versions.draws[0].slots.vb[0].data==versions.draws[0].slots.vb[1].data);
    vm.execute(in);
    CHECK(byte(0,1)=='E' && byte(3,1)=='Z');
    in.hash=0x56565656;
    in.first=3;in.base=2;
    uint64_t serial=1,offset=0;
    auto indices=std::make_shared<ef::Data>();
    indices->stride=2;
    in.resolve=[&](std::string_view n)->ef::View {
        if (n=="vb0") {
            auto vertices=std::make_shared<ef::Data>();
            vertices->identify_game_view(serial,offset,128);
            vertices->stride=16;
            vertices->bytes=std::make_shared<ef::Bytes>(128);
            return {vertices,0,128,0};
        }
        if (n=="ib") return {indices,0,32,16};
        return {};
    };
    CHECK(!vm.execute(in).failed && !vm.execute(in).failed);
    CHECK(vm.value("$\\cache\\rebuilds")==1 && vm.value("$\\cache\\identities")==1);
    CHECK(vm.value("$\\cache\\start")==0 && vm.value("$\\cache\\at")==32 && vm.value("$\\cache\\index")==6);
    in.base=3;
    CHECK(!vm.execute(in).failed && vm.value("$\\cache\\rebuilds")==2 && vm.value("$\\cache\\at")==48);
    offset=128;
    CHECK(!vm.execute(in).failed && vm.value("$\\cache\\rebuilds")==3);
    ++serial;
    CHECK(!vm.execute(in).failed && vm.value("$\\cache\\rebuilds")==4);
    std::ofstream(dir/"pools.ini") << R"(namespace=pools
[Constants]
global $capacity=2
global $radius=3
[PoolActors]
pool_index_type=spatial
pool_size=$capacity
pool_spatial_radius=$radius
pool_expiration_timeout_frames=1
pool_expiration_refresh_on_read=1
pool_variable_default_value=-1
[PoolSeen]
pool_index_type=fifo
pool_size=2
[PoolRing]
pool_size=$capacity * 2
[PoolWeightsRW]
pool_index_type=fifo
pool_size=2
type=RWBuffer
format=R32G32B32A32_FLOAT
array=32
[TextureOverrideFilters]
hash=58585858
match_index_count=3
ps-t2=ref ResourceMap
cs-t0=ref ResourceMap
if ps-t1 === null && ps-t2 !== null && ps-t2 == 0 && ps-t1 == 0
    $textureBound=1
endif
if cs-t0 !== null && cs-u0 === null && iniparams !== null && vs-cb0 !== null
    $computeBound=1
endif
if o0 !== null && o1 === null && od !== null && -0 === null && 0 !== null
    $targets=1
endif
ps-t2=null
if ps-t2 === null && @ps-t2 == 0
    $cleared=1
endif
[ResourceMap]
type=Texture2D
width=2
height=2
format=R8G8B8A8_TYPELESS
[ResourceRead]
type=Texture2D
format=R8G8B8A8_UNORM_SRGB
[ResourceWrite]
type=RWTexture2D
format=R8G8B8A8_UNORM
[TextureOverrideViews]
hash=62626262
match_index_count=3
ResourceWrite=ref ResourceMap
ResourceRead=ref ResourceWrite
ps-t5=ref ResourceRead
cs-u2=ref ResourceWrite
if ps-t5->Format==29 && cs-u2->Format==28 && ResourceMap->Format==27 && @ps-t5 === @cs-u2
    $sameStorage=1
endif
[ShaderRegexLayer]
shader_model=ps_5_0
filter_index=18.5
vk_material_textures=main diffuse=t83 lightmap=t84 normalmap=t85 when=z11
post z11=0
[TextureOverrideLayer]
hash=63636363
match_index_count=3
ps-t83=ref ResourceMap
ps-t84=ref ResourceMap
if ps == 18.5
    z11=1
endif
drawindexed=3,0,0
z11=0
drawindexed=3,0,0
[TextureOverrideImplicit]
hash=64646464
match_index_count=3
ps-t83=ref ResourceMap
z11=1
post ps-t83=null
[TextureOverrideWithoutFilter]
hash=59595959
[TextureOverrideExplicitZero]
hash=60606060
filter_index=0
[ResourceLabel]
type=Buffer
data="Mixed; Case" ; comment
[ResourceRows]
type=StructuredBuffer
array=2
data=R32_FLOAT +1 -0.5 0.25 2
[ResourceTags]
type=Buffer
format=R16_UINT
data=7 0x1234
[TextureOverrideInline]
hash=67676767
match_index_count=3
vb0=ref ResourceLabel
vb1=ref ResourceRows
vb2=ref ResourceTags
drawindexed=3,0,0
[TextureOverrideActors]
hash=57575757
match_index_count=3
$a=vs-cb0->SpatialHash(0,1,2,0.125)
$b=vs-cb0->SpatialHash(4,5,6,0.125)
if !$seeded
  $PoolActors[$a]=41
  $PoolActors[$b]=73
  $PoolSeen[10]=1
  $PoolSeen[11]=2
  $miss=$PoolSeen[12]
  $hit=$PoolSeen[10]
  $PoolSeen[12]=3
  $evicted=$PoolSeen[10]
  $PoolRing[-1]=7
  $wrapped=$PoolRing[7]
  cs-u3=ref PoolWeightsRW[13]
  $templateBytes=cs-u3->Size
  $unassigned=PoolWeightsRW[13]->Index
  $seeded=1
endif
$first=$PoolActors[$a]
$second=$PoolActors[$b]
$firstSlot=PoolActors[$a]->Index
$secondSlot=PoolActors[$b]->Index
[ResourceSnapshot]
[ResourceLive]
[ResourceInput]
filename=seed.bin
stride=4
[TextureOverrideDefaults]
hash=58595958
match_index_count=3
ResourceSnapshot=ResourceInput
ResourceLive=ref ResourceInput
vb0=ResourceSnapshot
vb1=ResourceLive
clear=ResourceInput
drawindexed=3,0,0
[TextureOverrideVertices]
hash=58606058
match_index_count=3
vb1=vb0
post vb1=null
[ResourceBody]
filename=body.dds
[ResourceDetail]
filename=detail.dds
[ResourceLinear]
type=Texture2D
format=R8G8B8A8_UNORM
[TextureOverrideImageMetadata]
hash=58585859
match_index_count=3
if ps-t63->Format==-2 && vs-cb15->Size==-2 && vs-cb15->Stride==16 && ResourceBody->Size==-3 && ResourceLabel->Mips==-4 && ResourceLabel->Format==DXGI_FORMAT_R8_UINT && ResourceLinear->Format==28
    $propertyCodes=1
endif
ResourceLinear=ref ResourceBody
if ResourceBody->Format==29 && ResourceDetail->Format==99 && ResourceLinear->Format==28 && ResourceDetail->Width==4 && ResourceDetail->Mips==2
    $sRGB=1
endif
[TextureOverridePick]
hash=68686868
match_index_count=3
local $i=6
if ps-t[$i] == 7703 && ps-t[$i]->Format == 83 && ps-t[$i]->Width == 128 && ps-t[$i]->Mips == 5
    $discovered=1
endif
if @ps-t[$i] === @ps-t6 && @ps-t6
    $same=1
endif
ps-t[$i+1]=ref ps-t[$i]
checktextureoverride=ps-t[$i]
vb[$i-4]=ref vb[0]
$PoolRing[$i]=11
$weights=$PoolRing[2]
ps-t[-1]=ref ResourceMap
ps-t[128]=ref ResourceMap
if ps-t[-1] === null && ps-t[128] === null
    $outside=1
endif
$keyA=log2(@ResourceBody)+128
$keyB=log2(@ResourceDetail)+128
drawindexed=3,0,0
[TextureOverrideFound]
hash=12345677
filter_index=7703
this=ref ResourceMap
[TextureOverrideInstanceReads]
hash=60686868
match_index_count=3
ResourceLive=ref vs-cb0
$startKey=ResourceLive->SpatialHash(12,13,14,1)
$againKey=vs-cb0->SpatialHash(12,13,14,1)
$nextKey=ResourceLive->SpatialHash(76,77,78,1)
[ResourceCandidate]
[ResourceCandidateAlias]
[ResourceTint]
type=RWTexture2D
width=1280
height=256
[CommandListReceive]
ResourceCandidate=ref ps-t1
ResourceCandidateAlias=ref ResourceCandidate
[CustomShaderTint]
ResourceTint=copy_desc ResourceCandidateAlias
cs-t3=ref ResourceCandidateAlias
cs-u1=ref ResourceTint
)";
    // EFMI needs the file's colour space before dispatching a tint shader.
    // Header-only files ensure the query does not require pixel decoding.
    unsigned dds[37]{};
    dds[0]=0x20534444;dds[1]=124;dds[3]=dds[4]=4;dds[7]=2;dds[19]=32;
    dds[21]=0x30315844;dds[32]=29;dds[33]=3;dds[35]=1;
    std::ofstream(dir/"body.dds",std::ios::binary).write(reinterpret_cast<char*>(dds),sizeof(dds));
    dds[32]=99;
    std::ofstream(dir/"detail.dds",std::ios::binary).write(reinterpret_cast<char*>(dds),sizeof(dds));
    vm.load(dir);
    auto config=std::make_shared<ef::Data>();
    CHECK(vm.reads_game_texture(1280,256) && !vm.reads_game_texture(256,1280));
    CHECK(!vm.reads_game_texture(128,64)); // file and Mod sources need no game upload
    config->bytes=std::make_shared<ef::Bytes>(32);
    auto place=[&](float a,float b) {
        float rows[8]{a,0,0,0,b};
        std::memcpy(config->bytes->data(),rows,sizeof(rows));
    };
    in.resolve=[&](std::string_view)->ef::View {return {config};};
    in.hash=0x57575757;
    auto value=[&](const char *n){return vm.value(std::string("$\\pools\\")+n);};
    place(-.125f,2.f);
    CHECK(!vm.execute(in).failed);
    CHECK(value("first")==41 && value("second")==73 && value("firstSlot")!=value("secondSlot"));
    CHECK(value("miss")==0 && value("hit")==1 && value("evicted")==0 && value("wrapped")==7);
    CHECK(value("templateBytes")==512 && value("unassigned")==-1);
    place(.125f,2.125f);
    CHECK(!vm.execute(in).failed && value("first")==41 && value("second")==73);
    ef::Frame frame;
    frame.time=1;vm.present(frame);
    place(.25f,2.25f);
    CHECK(!vm.execute(in).failed && value("first")==41);
    frame.time+=1.f/60;vm.present(frame);
    place(1.f,3.f);
    CHECK(!vm.execute(in).failed && value("first")==41 && value("second")==73);
    vm.present(frame);vm.present(frame);
    CHECK(!vm.execute(in).failed && value("first")==-1 && value("second")==-1);
    in.hash=0x58595958;
    auto defaults=vm.execute(in);
    CHECK(!defaults.failed && defaults.draws.size()==1);
    CHECK(defaults.draws[0].slots.vb[0].read()[0]=='A' && defaults.draws[0].slots.vb[1].read()[0]==0);
    in.hash=0x58606058;
    in.resolve=[&](std::string_view name)->ef::View {return name=="vb0"?ef::View{config,0,32,0}:ef::View{};};
    auto redirect=vm.execute(in);
    CHECK(!redirect.failed && redirect.skip && redirect.draws.size()==1 && redirect.draws[0].slots.vb[1].original==0);
    in.hash=0x58585858;
    in.outputs=1;in.depth=true;
    in.resolve=[&](std::string_view n)->ef::View {return n=="vs-cb0"?ef::View{config}:ef::View{};};
    CHECK(!vm.execute(in).failed);
    CHECK(value("textureBound")==1 && value("computeBound")==1 && value("targets")==1 && value("cleared")==1);
    CHECK(vm.filter(0x59595959,3,0)==1 && vm.filter(0x60606060,3,0)==0);
    in.hash=0x62626262;
    CHECK(!vm.execute(in).failed && value("sameStorage")==1);
    in.hash=0x58585859;
    CHECK(!vm.execute(in).failed && value("srgb")==1 && value("propertyCodes")==1);
    in.hash=0x63636363;
    in.pixelFilter=vm.material_filter(false);
    in.materials={8,10,12};in.pixelViews=16;
    CHECK(in.pixelFilter==18.5f && vm.material_filter(true)==-1);
    auto routed=vm.execute(in);
    CHECK(!routed.failed && routed.draws.size()==2);
    CHECK(routed.draws[0].slots.get(ef::DrawSlots::PixelViews,8).data);
    CHECK(routed.draws[0].slots.get(ef::DrawSlots::PixelViews,10).data);
    CHECK(!routed.draws[1].slots.get(ef::DrawSlots::PixelViews,8).data);
    in.hash=0x64646464;
    auto implicit=vm.execute(in);
    CHECK(!implicit.failed && implicit.draws.size()==1 && implicit.draws[0].slots.get(ef::DrawSlots::PixelViews,8).data);
    in.pixelViews=84;
    auto realSlot=vm.execute(in);
    CHECK(!realSlot.failed && realSlot.draws.size()==1 && !realSlot.draws[0].slots.get(ef::DrawSlots::PixelViews,8).data);
    in.hash=0x67676767;
    auto init=vm.execute(in);
    CHECK(!init.failed && init.draws.size()==1);
    auto &streams=init.draws[0].slots.vb;
    CHECK(streams[0].data->stride==1 && streams[0].size()==11);
    CHECK(!std::memcmp(streams[0].read().data(),"Mixed; Case",11));
    const float rows[]{1,-.5f,.25f,2};
    CHECK(streams[1].data->stride==8 && streams[1].size()==sizeof(rows));
    CHECK(!std::memcmp(streams[1].read().data(),rows,sizeof(rows)));
    CHECK(streams[2].size()==4 && streams[2].read()[2]==0x34 && streams[2].read()[3]==0x12);
    auto normal=std::make_shared<ef::Data>();
    normal->image=true;normal->format="dxgi83";normal->width=normal->height=128;normal->mips=5;
    in.hash=0x68686868;in.imageHashes[6]=0x12345677;
    in.resolve=[&](std::string_view name)->ef::View {
        if (name=="vb0") return {config,0,32,0};
        if (name!="ps-t6") return {};
        return {normal,0,0,ef::DrawSlots::source_slot(ef::DrawSlots::PixelViews,6),0,7703};
    };
    auto picked=vm.execute(in);
    CHECK(!picked.failed && picked.draws.size()==1 && value("discovered")==1 && value("same")==1);
    CHECK(value("outside")==1 && value("weights")==11);
    CHECK(value("keyA")>0 && value("keyB")>0 && value("keyA")!=value("keyB"));
    const auto &slots=picked.draws.front().slots;
    CHECK(slots.get(ef::DrawSlots::PixelViews,7).data==normal);
    CHECK(slots.get(ef::DrawSlots::PixelViews,6).data && slots.get(ef::DrawSlots::PixelViews,6).data->width==2);
    CHECK(slots.vb[2].data==config);
    // The same mapped allocation changes in between two game draws.
    // Only reads within one call and one instance may share the bytes.
    std::array<float,128> positions{};
    positions[12]=1;positions[76]=2;
    unsigned reads=0;
    auto mapped=std::make_shared<ef::Data>();
    mapped->mapped=[&] {
        ++reads;
        return std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(positions.data()),sizeof(positions));
    };
    in.hash=0x60686868;
    in.resolve=[&](std::string_view name)->ef::View {
        return name=="vs-cb0"?ef::View{mapped,0,sizeof(positions),32}:ef::View{};
    };
    CHECK(!vm.execute(in).failed && reads==2);
    const auto prior=value("startKey");
    CHECK(prior==value("againKey") && prior!=value("nextKey"));
    positions[12]=3;
    CHECK(!vm.execute(in).failed && reads==4 && prior!=value("startKey"));
    fs::create_directories("failure-case/Mods");
    std::ofstream("failure-case/Mods/draw.ini") << R"(namespace=State
[Constants]
global $skip=0
global persist $height=1
[ResourceNormal]
type=Buffer
data=R32_UINT 77
[ResourceNext]
type=Buffer
data=R32_UINT 22
[ResourceActive]
[CommandListCallback]
[CommandListGood]
$used=$used+1
[CommandListWrong]
$used=-1
[CustomShaderColour]
cs=tone.hlsl
dispatch=1,1,1
[CommandListScale]
$skip=1
$height=0.8
x93=20
ResourceActive=ref ResourceNext
CommandListCallback=ref CommandListWrong
run=CustomShaderColour
$skip=0
[TextureOverrideFirst]
hash=18181818
match_index_count=3
ResourceActive=ref ResourceNormal
CommandListCallback=ref CommandListGood
$height=0.75
x93=9
[TextureOverrideBroken]
hash=19191919
match_index_count=3
handling=skip
drawindexed=3,0,0
run=CommandListScale
[TextureOverrideSecond]
hash=20202020
match_index_count=3
if $skip==0 && $height==0.75 && x93==9 && @ResourceActive === @ResourceNormal
    run=CommandListCallback
    vb0=ref ResourceActive
    drawindexed=3,0,0
endif
[ResourceGame]
[ResourceTint]
type=RWTexture2D
width=128
height=128
[CustomShaderAdjust]
cs=tint.hlsl
ResourceTint=copy_desc ResourceGame
cs-t40=ref ResourceGame
cs-u5=ref ResourceTint
dispatch=8,8,1
cs-t40=null
cs-u5=null
[TextureOverrideAdjust]
hash=21212121
match_index_count=3
handling=skip
vb0=ref ResourceNormal
if !$built
    ResourceGame=ref ps-t0
    run=CustomShaderAdjust
    $built=1
endif
ps-t0=ref ResourceTint
drawindexed=3,0,0
)";
    vm.set_dispatch([](const auto &,ef::Compute &){return false;});
    vm.load("failure-case/Mods");
    in.hash=0x18181818;
    CHECK(!vm.execute(in).failed);
    in.hash=0x19191919;
    auto broken=vm.execute(in);
    CHECK(broken.failed && !broken.skip && broken.draws.empty());
    in.hash=0x20202020;
    auto next=vm.execute(in);
    CHECK(!next.failed && next.draws.size()==1 && vm.value("$\\state\\used")==1);
    CHECK(next.draws[0].slots.vb[0].read()[0]==77 && vm.stats().errors==1);
    bool readable=false;
    unsigned attempts=0;
    normal->gamePixels=[&](ef::ImagePixels *) {return readable;};
    in.resolve=[&](std::string_view name)->ef::View {
        return name=="ps-t0"?ef::View{normal,0,0,ef::DrawSlots::source_slot(ef::DrawSlots::PixelViews,0)}:ef::View{};
    };
    vm.set_dispatch([&](const auto &,ef::Compute &cs) {
        ++attempts;
        return cs.inputs[40].data==normal && readable;
    });
    in.hash=0x21212121;
    auto missing=vm.execute(in);
    CHECK(!missing.failed && missing.missingTexture && missing.draws.size()==1);
    CHECK(missing.draws[0].slots.vb[0].read()[0]==77 && !missing.draws[0].slots.get(ef::DrawSlots::PixelViews,0).data);
    CHECK(vm.value("$\\state\\built")==0 && attempts==0);
    for (int n=0;n<140;++n) CHECK(vm.execute(in).missingTexture && !attempts);
    readable=true;
    auto rebuilt=vm.execute(in);
    CHECK(!rebuilt.failed && !rebuilt.missingTexture && rebuilt.draws.size()==1);
    CHECK(rebuilt.draws[0].slots.get(ef::DrawSlots::PixelViews,0).data);
    CHECK(vm.value("$\\state\\built")==1 && !vm.execute(in).failed && attempts==1);
    fs::create_directories("text-case/Core/EFMI");
    fs::create_directories("text-case/Mods");
    std::ofstream("text-case/Core/EFMI/text.ini") << R"(namespace=TextChecks
[ResourceWords]
type=Buffer
data="ABCD"
[ResourceStyle]
type=StructuredBuffer
array=1
data=R32_FLOAT -1 1 1 -1   1 1 1 1   0 0 0 1  0 0  1 1  0 1
[ResourceRuns]
type=StructuredBuffer
stride=16
array=4
[ResourceFont]
filename=font.dds
[Present]
run=CustomShaderFormat
run=CustomShaderLabel
run=CustomShaderLabel
if ps-t100 === null && gs-t100 === null && cs-t113 === null && cs-u0 === null
    $restored=$restored+1
endif
[CustomShaderFormat]
cs=Shaders/TextPrinter.hlsl
cs-t113=ref ResourceWords
cs-u0=ref ResourceRuns
post cs-t113=null
post cs-u0=null
dispatch=1,1,1
[CustomShaderLabel]
max_executions_per_frame=1
vs=Shaders/TextPrinter.hlsl
gs=Shaders/TextPrinter.hlsl
ps=Shaders/TextPrinter.hlsl
cs=null
gs-t112=ref ResourceRuns
gs-t113=ref ResourceWords
gs-t114=ref ResourceStyle
ps-t100=ref ResourceFont
gs-t100=ref ResourceFont
local $bound=ps-t100 !== null
if $bound
    post ps-t100=null
    post gs-t100=null
    post $released=$released+1
endif
x0=800
y0=600
w0=192
draw=4096,0
)";
    vm.set_dispatch([](const auto &,ef::Compute &cs) {
        const auto text=cs.inputs[113].read();
        if (text.size()!=5 || text.back()!=0) return false;
        struct Line {unsigned first,length;float x,y;};
        const Line lines[]={{0,0,.5f,-.25f},{0,2,0,0},{2,3,0,-.125f}};
        std::memcpy(cs.uav[0].write().data(),lines,sizeof(lines));
        return true;
    });
    vm.load("text-case/Mods");
    CHECK(vm.compute_files().size()==1 && vm.compute_files()[0].filename()=="TextPrinter.hlsl");
    vm.present();
    const auto &label=vm.overlay();
    if (vm.stats().errors) std::cerr<<vm.diagnostics();
    CHECK(vm.stats().errors==0 && label.size()==2);
    CHECK(label[0].textInstances==3 && label[1].textInstances==3 && label[0].params[16]==1 && label[1].params[16]==0);
    CHECK(label[0].params[17]==0 && label[1].params[17]==0);
    CHECK(label[0].params[20]=='A' && label[1].params[20]=='C' && label[1].params[13]==.875f);
    CHECK(label[0].params[14]==2*(192.f/120.f)/800);
    CHECK(vm.value("$\\textchecks\\restored")==1 && vm.value("$\\textchecks\\released")==1);
    vm.present();
    CHECK(vm.stats().errors==0 && vm.overlay().size()==2 && vm.overlay()[0].image.data);
    CHECK(vm.value("$\\textchecks\\restored")==2 && vm.value("$\\textchecks\\released")==2);
    fs::path store="persist-case", native=store/"efmr-user.ini";
    fs::create_directories(store/"Mods");
    std::ofstream(store/"Mods/selection.ini") << R"(namespace=selection
[Constants]
global persist $outfit=0
[KeySwitch]
key=2
type=cycle
$outfit=1,2
)";
    std::ofstream(store/"d3dx_user.ini")<<"[Constants]\n$\\selection\\outfit = 1\n";
    std::ofstream(native)<<"[Constants]\n$\\dormant\\outfit = 5\n";
    std::ofstream(store/"Mods/other.ini")<<"[Constants]\n";
    vm.load(store/"Mods");
    CHECK(vm.value("$\\selection\\outfit")==1);
    ef::Frame pressed;
    pressed.pressed=[](auto n){return n=="2";};
    vm.present(pressed);
    CHECK(!vm.persist(store/"missing"/"values.ini"));
    CHECK(vm.persist(native));
    std::ofstream(store/"Mods/other.ini")<<"namespace=dormant\n[Constants]\nglobal persist $outfit=0\n";
    vm.load(store/"Mods");
    CHECK(vm.value("$\\selection\\outfit")==2 && vm.value("$\\dormant\\outfit")==5);
    vm.present(pressed);vm.present();vm.present(pressed);
    auto stamp=fs::last_write_time(native)-std::chrono::seconds(10);
    fs::last_write_time(native,stamp);
    CHECK(vm.persist(native));
    CHECK(fs::last_write_time(native)==stamp);
    vm.present();vm.present(pressed);
    CHECK(vm.persist(native));
    std::ofstream(store/"d3dx_user.ini")<<"[Constants]\n$\\selection\\outfit = 7\n";
    vm.load(store/"Mods");
    CHECK(vm.value("$\\selection\\outfit")==7 && vm.value("$\\dormant\\outfit")==5);
}
