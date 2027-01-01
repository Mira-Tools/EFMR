#include "draw_edits.h"
#include "fragment.h"
#include "sample_graph.h"
#include <map>

namespace ef {
namespace {
using shader::SampleGraph;
using Words=std::span<const u32>;
using Code=std::vector<u32>;
constexpr u32 head(u32 op,size_t count) {return u32(count)<<16|op;}

// Rows of the uniform block, as in DrawEdits::rows.
enum Row : u32 { UV0,Diffuse,Lightmap,Normal,Glow,Cutout,Plane,Edge,RowCount };

// Additions to a compiled module. Its own instructions keep their order and
// their IDs, apart from single operands that are pointed elsewhere.
class Module {
    Words words;
    size_t entry{},types{},functions{};
    u32 next;
    u32 scalar{},boolean{},nothing{},procedure{};
    std::array<u32,5> vectors{};
    std::map<std::pair<u32,u32>,u32> pointers; // storage class and type
    Code decorations,globals,interface,tail;
    std::multimap<size_t,Code> inserts;        // in front of this word
    std::map<size_t,u32> operands;
    u32 block{},blockPointer{},integer{};
    std::array<u32,RowCount> rowIndex{};
    void add(Code &to,u32 op,std::initializer_list<u32> args) {
        to.push_back(head(op,args.size()+1));
        to.insert(to.end(),args);
    }
public:
    SampleGraph graph;
    u32 main{};
    size_t body{};                // first instruction of the entry point that is not a variable
    std::vector<size_t> returns;  // of the entry point
    bool early{};                 // depth is written in front of the program
    std::vector<u32> typeOf;      // result type of each ID
    explicit Module(Words w):words(w),next(w.size()>3?w[3]:0) {}

    template<class Visitor> bool parse(SpvExecutionModel model,Visitor visit) {
        if (!fragment_header(words) || words[3]>=kDefaultMaxIdBound-4096) return false;
        typeOf.assign(words[3],0);
        bool inside=false,locals=false;
        const bool ok=graph.parse(words,[&](const spv_parsed_instruction_t &ins) {
            const auto p=ins.words;
            const auto at=size_t(graph.cursor-ins.num_words);
            const u32 op=ins.opcode,n=ins.num_words;
            if (ins.result_id && ins.type_id) typeOf[ins.result_id]=ins.type_id;
            if (op==SpvOpEntryPoint) {entry=at;main=p[2];}
            if (op==SpvOpExecutionMode && n>=3 && p[2]==SpvExecutionModeEarlyFragmentTests) early=true;
            if (!types && op>=SpvOpTypeVoid && op<=SpvOpTypeForwardPointer) types=at;
            if (!functions) switch (op) {
            case SpvOpTypeVoid:nothing=p[1];break;
            case SpvOpTypeBool:boolean=p[1];break;
            case SpvOpTypeInt:if (p[2]==32) integer=p[1];break;
            case SpvOpTypeFloat:if (p[2]==32) scalar=p[1];break;
            case SpvOpTypeVector:if (p[2]==scalar && scalar && p[3]<=4) vectors[p[3]]=p[1];break;
            case SpvOpTypePointer:pointers.try_emplace({p[2],p[3]},p[1]);break;
            case SpvOpTypeFunction:if (n==3 && p[2]==nothing) procedure=p[1];break;
            default:break;
            }
            if (op==SpvOpFunction) {
                if (!functions) functions=at;
                inside=locals=p[2]==main;
            } else if (inside && locals && op!=SpvOpLabel && op!=SpvOpVariable && op!=SpvOpLine && op!=SpvOpNoLine) {
                body=at;
                locals=false;
            }
            if (inside && op==SpvOpReturn) returns.push_back(at);
            if (op==SpvOpFunctionEnd) inside=false;
            visit(ins,at);
        },model);
        return ok && entry && types>entry && functions>types && body;
    }

    u32 id() {return next++;}
    u32 f32() {
        if (!scalar) add(globals,SpvOpTypeFloat,{scalar=id(),32});
        return scalar;
    }
    u32 vec(u32 n) {
        auto &type=vectors[n];
        if (!type) {const auto lane=f32();add(globals,SpvOpTypeVector,{type=id(),lane,n});}
        return type;
    }
    u32 pointer(u32 storage,u32 type) {
        auto &p=pointers[{storage,type}];
        if (!p) add(globals,SpvOpTypePointer,{p=id(),storage,type});
        return p;
    }
    u32 constant(float v) {
        const auto type=f32(),c=id();
        add(globals,SpvOpConstant,{type,c,std::bit_cast<u32>(v)});
        return c;
    }
    u32 variable(u32 storage,u32 type,bool listed) {
        const auto p=pointer(storage,type),v=id();
        add(globals,SpvOpVariable,{p,v,storage});
        if (listed || words[1]>=0x10400) interface.push_back(v);
        return v;
    }
    void decorate(u32 target,std::initializer_list<u32> what) {
        decorations.push_back(head(SpvOpDecorate,what.size()+2));
        decorations.push_back(target);
        decorations.insert(decorations.end(),what);
    }
    // A second variable on the block of the material variant. Only reads
    // alias each other there.
    void uniforms(u32 set,u32 offset) {
        const auto row=vec(4);
        const auto type=id();
        globals.push_back(head(SpvOpTypeStruct,RowCount+2));
        globals.push_back(type);
        globals.insert(globals.end(),RowCount,row);
        block=variable(SpvStorageClassUniform,type,false);
        blockPointer=pointer(SpvStorageClassUniform,row);
        decorate(type,{SpvDecorationBlock});
        for (u32 i=0;i<RowCount;++i) add(decorations,SpvOpMemberDecorate,{type,i,SpvDecorationOffset,offset+16*i});
        decorate(block,{SpvDecorationDescriptorSet,set});
        decorate(block,{SpvDecorationBinding,0});
    }
    u32 row(Code &to,Row which) {
        auto &index=rowIndex[which];
        if (!index) {
            if (!integer) add(globals,SpvOpTypeInt,{integer=id(),32,0});
            add(globals,SpvOpConstant,{integer,index=id(),which});
        }
        const auto at=id(),value=id();
        add(to,SpvOpAccessChain,{blockPointer,at,block,index});
        add(to,SpvOpLoad,{vec(4),value,at});
        return value;
    }
    // Coordinates times the scale plus the offset of a row.
    u32 moved(Code &to,u32 uv,Row which) {
        const auto p=row(to,which),scale=scaled(to,uv,p),offset=id(),out=id();
        add(to,SpvOpVectorShuffle,{vec(2),offset,p,p,2,3});
        add(to,SpvOpFAdd,{vec(2),out,scale,offset});
        return out;
    }
    u32 scaled(Code &to,u32 uv,u32 row) {
        const auto scale=id(),out=id();
        add(to,SpvOpVectorShuffle,{vec(2),scale,row,row,0,1});
        add(to,SpvOpFMul,{vec(2),out,uv,scale});
        return out;
    }
    template<class... A> void emit(Code &to,u32 op,A... args) {add(to,op,{u32(args)...});}
    void insert(size_t at,Code code) {inserts.emplace(at,std::move(code));}
    void operand(size_t at,u32 value) {operands[at]=value;}
    u32 word(size_t at) const {return words[at];}
    size_t end() const {return words.size();}

    // A function without arguments. The body ends its blocks itself.
    u32 function(const Code &code) {
        if (!nothing) add(globals,SpvOpTypeVoid,{nothing=id()});
        if (!procedure) add(globals,SpvOpTypeFunction,{procedure=id(),nothing});
        const auto f=id();
        add(tail,SpvOpFunction,{nothing,f,SpvFunctionControlMaskNone,procedure});
        add(tail,SpvOpLabel,{id()});
        tail.insert(tail.end(),code.begin(),code.end());
        tail.push_back(head(SpvOpFunctionEnd,1));
        return f;
    }
    void call(size_t at,u32 function) {insert(at,{head(SpvOpFunctionCall,4),nothing,id(),function});}
    // Inside of a function body: end it here unless the condition holds.
    void keep_if(Code &to,u32 condition) {
        const auto kill=id(),keep=id();
        add(to,SpvOpSelectionMerge,{keep,SpvSelectionControlMaskNone});
        add(to,SpvOpBranchConditional,{condition,keep,kill});
        add(to,SpvOpLabel,{kill});
        to.push_back(head(SpvOpKill,1));
        add(to,SpvOpLabel,{keep});
    }
    u32 flag() {
        if (!boolean) add(globals,SpvOpTypeBool,{boolean=id()});
        return boolean;
    }
    static void finish(Code &to) {to.push_back(head(SpvOpReturn,1));}

    Code merge() const {
        Code out;
        out.reserve(words.size()+decorations.size()+globals.size()+tail.size()+256);
        size_t cursor=0;
        auto copy=[&](size_t to) {
            out.insert(out.end(),words.begin()+cursor,words.begin()+to);
            cursor=to;
        };
        auto patched=Code(words.begin(),words.end());
        copy(entry);
        const auto at=out.size();
        copy(entry+(words[entry]>>16));
        out.insert(out.end(),interface.begin(),interface.end());
        out[at]+=u32(interface.size())<<16;
        copy(types);
        out.insert(out.end(),decorations.begin(),decorations.end());
        copy(functions);
        out.insert(out.end(),globals.begin(),globals.end());
        // Function bodies carry the redirected operands.
        for (const auto &[where,value]:operands) patched[where]=value;
        for (auto it=inserts.begin();it!=inserts.end();++it) {
            out.insert(out.end(),patched.begin()+cursor,patched.begin()+it->first);
            cursor=it->first;
            out.insert(out.end(),it->second.begin(),it->second.end());
        }
        out.insert(out.end(),patched.begin()+cursor,patched.end());
        out.insert(out.end(),tail.begin(),tail.end());
        out[3]=next;
        return out;
    }
};

// What the program reads, collected before any code is added: the function
// decides which map's transform a read of UV0 also gets.
struct Reads {
    struct Load {size_t at;u32 words,function;int component;}; // -1: the whole varying
    struct Sample {size_t at;int texture;};
    std::vector<Load> loads;
    std::vector<Sample> samples;
    std::map<u32,unsigned> maps;      // function to bit 0 glow, bit 1 cutout
    std::map<u32,int> chains;         // pointers into UV0
    u32 uv{},width{},handled{};
    bool failed{};
};

int texture_of(const SampleGraph &graph,u32 variable,const FragmentEdits &edit) {
    if (!graph.op(variable,SpvOpVariable)) return -1;
    const auto &v=graph.ids[variable];
    if (v.set==UINT32_MAX) return -1;
    for (size_t i=0;i<edit.textures.size();++i)
        if (edit.textures[i].set==v.set && edit.textures[i].binding==v.binding) return int(i);
    return -1;
}
// The variable behind a sampled image, or zero for a path not followed.
u32 image_of(const SampleGraph &graph,u32 id) {
    if (const auto pair=graph.op(id,SpvOpSampledImage)) id=pair[3];
    const auto load=graph.op(id,SpvOpLoad);
    return load?load[3]:0;
}

bool collect(Module &m,const FragmentEdits &edit,Reads &r) {
    auto &graph=m.graph;
    std::vector<u32> located;
    u32 function=0;
    std::array<bool,3> sampled{};
    const bool ok=m.parse(SpvExecutionModelFragment,[&](const spv_parsed_instruction_t &ins,size_t at) {
        const auto p=ins.words;
        const u32 op=ins.opcode,n=ins.num_words;
        if (op==SpvOpDecorate && n==4 && p[2]==SpvDecorationLocation && !p[3]) located.push_back(p[1]);
        if (op==SpvOpVariable && n>=4 && p[3]==SpvStorageClassInput &&
            std::find(located.begin(),located.end(),p[2])!=located.end()) {
            const auto pointer=graph.op(p[1],SpvOpTypePointer);
            const auto vector=pointer?graph.op(pointer[3],SpvOpTypeVector):nullptr;
            const auto lane=vector?graph.op(vector[2],SpvOpTypeFloat):nullptr;
            if (lane && lane[2]==32 && (vector[3]==2 || vector[3]==4)) {r.uv=p[2];r.width=vector[3];}
        }
        if (op==SpvOpFunction) function=p[2];
        if (!function) return;
        if (op==SpvOpLoad) {
            const auto &v=graph.ids[p[3]];
            if (v.set==edit.set && v.binding==1) r.maps[function]|=1;
            if (v.set==edit.set && v.binding==2) r.maps[function]|=2;
            if (r.uv && p[3]==r.uv) {r.loads.push_back({at,n,function,-1});++r.handled;}
            else if (const auto chain=r.chains.find(p[3]);chain!=r.chains.end()) {
                r.loads.push_back({at,n,function,chain->second});
                ++r.handled;
            }
        }
        if ((op==SpvOpAccessChain || op==SpvOpInBoundsAccessChain) && r.uv && p[3]==r.uv) {
            const auto index=n==5?graph.op(p[4],SpvOpConstant):nullptr;
            if (!index || index[3]>=r.width) r.failed=true;
            else r.chains[p[2]]=int(index[3]);
            ++r.handled;
        }
        if ((op>=SpvOpImageSampleImplicitLod && op<=SpvOpImageDrefGather) || op==SpvOpImageQueryLod) {
            const auto texture=texture_of(graph,image_of(graph,p[3]),edit);
            if (texture<0) return;
            const auto type=graph.op(m.typeOf[p[4]],SpvOpTypeVector);
            const bool plain=op==SpvOpImageSampleImplicitLod || op==SpvOpImageSampleExplicitLod ||
                op==SpvOpImageGather || op==SpvOpImageQueryLod;
            if (!plain || !type || type[3]!=2) {r.failed=true;return;}
            r.samples.push_back({at,texture});
            sampled[size_t(texture)]=true;
        }
    });
    if (!ok || r.failed) return false;
    for (size_t i=0;i<sampled.size();++i) if (edit.textures[i].set!=UINT32_MAX && !sampled[i]) return false;
    // A pointer handed to a function or an interpolation call is not followed.
    if (edit.uv0 || edit.glow || edit.cutout) {
        if (!r.uv) return false;
        u32 uses=graph.ids[r.uv].uses;
        for (const auto &[pointer,_]:r.chains) uses+=graph.ids[pointer].uses;
        if (uses!=r.handled) return false;
    }
    return true;
}

void move_loads(Module &m,const FragmentEdits &edit,const Reads &r) {
    for (const auto &load:r.loads) {
        std::vector<Row> rows;
        if (edit.uv0) rows.push_back(UV0);
        const auto found=r.maps.find(load.function);
        const auto maps=found==r.maps.end()?0u:found->second;
        // The coverage program of a shadow reads both maps. Its opacity
        // map belongs to the draw, not to an emission.
        if (maps&2) {if (edit.cutout) rows.push_back(Cutout);}
        else if ((maps&1) && edit.glow) rows.push_back(Glow);
        if (rows.empty() || load.component>1) continue;
        // The original ID names the moved value, so every use follows.
        const auto type=m.word(load.at+1),result=m.word(load.at+2),raw=m.id();
        m.operand(load.at+2,raw);
        Code code;
        if (load.component>=0) {
            auto value=raw;
            for (size_t i=0;i<rows.size();++i) {
                const auto p=m.row(code,rows[i]),scale=m.id(),offset=m.id(),product=m.id();
                m.emit(code,SpvOpCompositeExtract,type,scale,p,load.component);
                m.emit(code,SpvOpCompositeExtract,type,offset,p,load.component+2);
                m.emit(code,SpvOpFMul,type,product,value,scale);
                value=i+1==rows.size()?result:m.id();
                m.emit(code,SpvOpFAdd,type,value,product,offset);
            }
        } else {
            auto uv=raw;
            if (r.width==4) {
                uv=m.id();
                m.emit(code,SpvOpVectorShuffle,m.vec(2),uv,raw,raw,0,1);
            }
            for (const auto row:rows) uv=m.moved(code,uv,row);
            if (r.width==4) m.emit(code,SpvOpVectorShuffle,type,result,uv,raw,0,1,4,5);
            else m.emit(code,SpvOpCopyObject,type,result,uv);
        }
        m.insert(load.at+load.words,std::move(code));
    }
}

void move_samples(Module &m,const Reads &r) {
    for (const auto &s:r.samples) {
        const auto row=Row(Diffuse+s.texture);
        Code code;
        m.operand(s.at+4,m.moved(code,m.word(s.at+4),row));
        // Explicit derivatives describe the coordinates as they were.
        const auto count=m.word(s.at)>>16,op=m.word(s.at)&65535;
        const size_t operands=op==SpvOpImageGather?6:5;
        if (op!=SpvOpImageQueryLod && count>operands && (m.word(s.at+operands)&SpvImageOperandsGradMask)) {
            const auto mask=m.word(s.at+operands);
            const auto first=s.at+operands+1+((mask&SpvImageOperandsBiasMask)!=0)+((mask&SpvImageOperandsLodMask)!=0);
            const auto p=m.row(code,row);
            for (const auto at:{first,first+1}) m.operand(at,m.scaled(code,m.word(at),p));
        }
        m.insert(s.at,std::move(code));
    }
}

bool dissolve(Module &m,const FragmentEdits &edit) {
    // Depth that is already written cannot be taken back.
    if (m.early) return false;
    const auto position=m.variable(SpvStorageClassInput,m.vec(3),true);
    m.decorate(position,{SpvDecorationLocation,edit.location});
    // Distance to the front, along the direction of the sweep.
    const auto distance=[&](Code &code) {
        const auto at=m.id(),plane=m.row(code,Plane),normal=m.id(),front=m.id(),along=m.id(),out=m.id();
        m.emit(code,SpvOpLoad,m.vec(3),at,position);
        m.emit(code,SpvOpVectorShuffle,m.vec(3),normal,plane,plane,0,1,2);
        m.emit(code,SpvOpCompositeExtract,m.f32(),front,plane,3);
        m.emit(code,SpvOpDot,m.f32(),along,at,normal);
        m.emit(code,SpvOpFSub,m.f32(),out,along,front);
        return out;
    };
    const auto zero=m.constant(0);
    Code code;
    auto d=distance(code);
    auto inside=m.id();
    m.emit(code,SpvOpFOrdGreaterThanEqual,m.flag(),inside,d,zero);
    m.keep_if(code,inside);
    Module::finish(code);
    m.call(m.body,m.function(code));
    if (!edit.edge) return true;
    // Light is added to the first colour, strongest at the front.
    u32 color=0;
    std::vector<u32> located;
    for (size_t at=5;at<m.end();at+=m.word(at)>>16) {
        const auto op=m.word(at)&65535,n=m.word(at)>>16;
        if (op==SpvOpFunction) break;
        if (op==SpvOpDecorate && n==4 && m.word(at+2)==SpvDecorationLocation && !m.word(at+3)) located.push_back(m.word(at+1));
        if (op==SpvOpVariable && m.word(at+3)==SpvStorageClassOutput &&
            std::find(located.begin(),located.end(),m.word(at+2))!=located.end()) {
            const auto pointer=m.graph.op(m.word(at+1),SpvOpTypePointer);
            const auto vector=pointer?m.graph.op(pointer[3],SpvOpTypeVector):nullptr;
            const auto lane=vector?m.graph.op(vector[2],SpvOpTypeFloat):nullptr;
            if (lane && lane[2]==32 && vector[3]==4) color=m.word(at+2);
        }
    }
    if (!color || m.returns.empty()) return false;
    const auto one=m.constant(1);
    code.clear();
    d=distance(code);
    const auto light=m.row(code,Edge),width=m.id(),share=m.id(),rest=m.id(),lit=m.id(),level=m.id(),power=m.id(),
        rgba=m.id(),black=m.id(),old=m.id(),out=m.id();
    m.emit(code,SpvOpCompositeExtract,m.f32(),width,light,3);
    m.emit(code,SpvOpFDiv,m.f32(),share,d,width);
    m.emit(code,SpvOpFSub,m.f32(),rest,one,share);
    m.emit(code,SpvOpFOrdGreaterThan,m.flag(),lit,rest,zero);
    m.emit(code,SpvOpSelect,m.f32(),level,lit,rest,zero);
    m.emit(code,SpvOpFMul,m.f32(),power,level,level);
    m.emit(code,SpvOpCompositeInsert,m.vec(4),black,zero,light,3); // the game keeps its alpha
    m.emit(code,SpvOpVectorTimesScalar,m.vec(4),rgba,black,power);
    m.emit(code,SpvOpLoad,m.vec(4),old,color);
    m.emit(code,SpvOpFAdd,m.vec(4),out,old,rgba);
    m.emit(code,SpvOpStore,color,out);
    Module::finish(code);
    const auto f=m.function(code);
    for (const auto at:m.returns) m.call(at,f);
    return true;
}
}

std::vector<u32> edit_fragment(Words words,const FragmentEdits &edit,std::string &error) {
    Module m(words);
    Reads reads;
    if (!collect(m,edit,reads)) return {};
    m.uniforms(edit.set,edit.offset);
    if (edit.uv0 || edit.glow || edit.cutout) move_loads(m,edit,reads);
    move_samples(m,reads);
    if (edit.dissolve && !dissolve(m,edit)) return {};
    return validate_fragment(words,{m.merge(),1},error).words;
}

std::vector<u32> expose_position(Words words,u32 input,u32 output,std::string &error) {
    Module m(words);
    std::map<u32,u32> located;
    u32 source=0,width=0;
    bool taken=false;
    if (!m.parse(SpvExecutionModelVertex,[&](const spv_parsed_instruction_t &ins,size_t) {
        const auto p=ins.words;
        if (ins.opcode==SpvOpDecorate && ins.num_words==4 && p[2]==SpvDecorationLocation) located[p[1]]=p[3];
        if (ins.opcode!=SpvOpVariable || !located.contains(p[2])) return;
        if (p[3]==SpvStorageClassOutput && located[p[2]]==output) taken=true;
        if (p[3]!=SpvStorageClassInput || located[p[2]]!=input) return;
        const auto pointer=m.graph.op(p[1],SpvOpTypePointer);
        const auto vector=pointer?m.graph.op(pointer[3],SpvOpTypeVector):nullptr;
        const auto lane=vector?m.graph.op(vector[2],SpvOpTypeFloat):nullptr;
        if (lane && lane[2]==32 && vector[3]>=3) {source=p[2];width=vector[3];}
    }) || !source || taken) return {};
    const auto target=m.variable(SpvStorageClassOutput,m.vec(3),true),value=m.id();
    m.decorate(target,{SpvDecorationLocation,output});
    Code code;
    m.emit(code,SpvOpLoad,m.vec(width),value,source);
    auto point=value;
    if (width>3) {
        point=m.id();
        m.emit(code,SpvOpVectorShuffle,m.vec(3),point,value,value,0,1,2);
    }
    m.emit(code,SpvOpStore,target,point);
    m.insert(m.body,std::move(code));
    return validate_fragment(words,{m.merge(),1},error).words;
}

std::vector<u32> empty_fragment() {
    static const auto words=[] {
        std::vector<u32> out;
        spvtools::SpirvTools tool(SPV_ENV_VULKAN_1_0);
        if (!tool.Assemble(R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main"
OpExecutionMode %main OriginUpperLeft
%void = OpTypeVoid
%fn = OpTypeFunction %void
%main = OpFunction %void None %fn
%label = OpLabel
OpReturn
OpFunctionEnd
)",&out)) out.clear();
        return out;
    }();
    return words;
}
} // namespace ef
