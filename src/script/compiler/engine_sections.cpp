#include "compiler.h"
#include <algorithm>
#include <charconv>
#include <cmath>

namespace ef::script {
namespace {
// Names go to the engine as they are written, so keep their case.
bool object_name(SV name) {
    return !name.empty() && name.size()<=128 &&
        std::none_of(name.begin(),name.end(),[](unsigned char c){return c<' ' || c=='/' || c=='"';});
}
bool node_path(SV path) {
    if (path.empty() || path.size()>1024) return false;
    size_t depth=0;
    for (;;) {
        const auto end=path.find('/');
        if (!object_name(path.substr(0,end)) || ++depth>64) return false;
        if (end==SV::npos) return true;
        path.remove_prefix(end+1);
    }
}
}

void Compiler::load_engine_node(const File &file,const Section &section) {
    EngineNode rule{file.path,section.name};
    NodeInputs inputs;
    std::unordered_set<string> keys;
    auto components=[&](const string &value,auto &out) {
        const auto parts=split(lower(value));
        if (parts.size()!=out.size()) throw Fault{"wrong number of node components"};
        for (size_t i=0;i<out.size();++i) if (!(out[i]=expression(parts[i]))) throw Fault{"empty node component"};
    };
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate node setting"};
        if (key=="model" || key=="child") {
            if (!object_name(value)) throw Fault{"invalid node "+key};
            (key=="model"?rule.model:rule.child)=value;
        } else if (key=="anchor" || key=="node") {
            if (!node_path(value)) throw Fault{"invalid node path"};
            rule.prop=key=="anchor";
            rule.path=value;
        } else if (key=="offset") components(value,inputs.offset);
        else if (key=="rotate") components(value,inputs.rotation);
        else if (key=="active") inputs.active=expression(lower(value));
        else throw Fault{"unknown node setting"};
    }
    if (rule.model.empty() || keys.contains("anchor")==keys.contains("node")) throw Fault{"expected one model and one anchor or node"};
    if (!rule.child.empty() && !rule.prop) throw Fault{"node child requires anchor"};
    if (!inputs.offset[0] && !inputs.rotation[0]) throw Fault{"node requires offset or rotate"};
    if (std::count_if(program.engine.nodes.begin(),program.engine.nodes.end(),[&](const auto &other) {
        return other.source==rule.source && other.model==rule.model;
    })>=64) throw Fault{"too many nodes for one model"};
    program.stats.features.engineNodes=true;
    program.engine.nodes.push_back(std::move(rule));
    program.engine.nodeValues.emplace_back();
    program.nodeInputs.push_back(inputs);
}

void Compiler::load_bone_rule(const File &file,const Section &section) {
    using Rule=motion::BoneRule;
    constexpr float half=180;
    EngineBoneRule out{file.path,section.name};
    auto &rule=out.rule;
    BoneRuleInputs inputs;
    std::unordered_set<string> keys;
    const auto constant=[](const string &text,float low,float high) {
        float value{};
        const auto end=text.data()+text.size();
        const auto [at,error]=std::from_chars(text.data(),end,value);
        if (error!=std::errc{} || at!=end || !(value>=low && value<=high)) throw Fault{"invalid bone rule number"};
        return value;
    };
    const auto direction=[&](const string &value) {
        const auto parts=split(value);
        if (parts.size()!=3) throw Fault{"expected three components for a bone rule"};
        const motion::Vec3 v{constant(parts[0],-1000,1000),constant(parts[1],-1000,1000),constant(parts[2],-1000,1000)};
        const float length=std::sqrt(camera::dot(v,v));
        if (!(length>1e-3f)) throw Fault{"bone rule axis without length"};
        return v*(1/length);
    };
    std::array<float,2> limit{-half,half};
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate bone rule setting"};
        if (key=="model" || key=="source" || key=="target") {
            if (!object_name(value)) throw Fault{"invalid bone rule "+key};
            (key=="model"?out.model:key=="source"?rule.source:rule.target)=value;
        } else if (key=="twist" || key=="swing") {
            rule.measure=key=="twist"?Rule::Twist:Rule::Swing;
            rule.axis=direction(value);
        } else if (key=="along") rule.along=direction(value);
        else if (key=="turn") rule.turn=direction(value);
        else if (key=="factor") {
            const float f=constant(value,-10,10);
            rule.curve={{-half,-half*f},{half,half*f}};
        } else if (key=="curve") {
            for (const auto &point:split(value)) {
                const auto colon=point.find(':');
                if (colon==string::npos) throw Fault{"expected input:output in a bone rule curve"};
                rule.curve.push_back({constant(trim(point.substr(0,colon)),-half,half),constant(trim(point.substr(colon+1)),-half,half)});
            }
            if (rule.curve.empty() || rule.curve.size()>32 ||
                std::adjacent_find(rule.curve.begin(),rule.curve.end(),[](const auto &a,const auto &b) {return !(a[0]<b[0]);})!=rule.curve.end())
                throw Fault{"bone rule curve must ascend"};
        } else if (key=="limit") {
            const auto parts=split(value);
            if (parts.size()!=2) throw Fault{"expected the lowest and highest turn"};
            limit={constant(parts[0],-half,half),constant(parts[1],-half,half)};
            if (limit[0]>limit[1]) throw Fault{"invalid bone rule limit"};
        } else if (key=="strength") inputs.strength=expression(lower(value));
        else if (key=="active") inputs.active=expression(lower(value));
        else throw Fault{"unknown bone rule setting"};
    }
    if (out.model.empty() || rule.source.empty() || rule.target.empty() || !keys.contains("turn"))
        throw Fault{"expected model, source, target and turn for a bone rule"};
    if (keys.contains("twist")==keys.contains("swing") || keys.contains("factor")==keys.contains("curve"))
        throw Fault{"expected twist or swing and factor or curve for a bone rule"};
    if (keys.contains("along") && rule.measure!=Rule::Swing) throw Fault{"along requires swing"};
    if (keys.contains("limit")) {
        // The straight line of a factor bends where it meets a limit.
        if (!keys.contains("factor")) throw Fault{"limit requires factor"};
        const float f=rule.curve[1][1]/half;
        std::vector<std::array<float,2>> curve;
        for (const float in:{-half,f>0?limit[0]/f:limit[1]/f,f>0?limit[1]/f:limit[0]/f,half})
            if (std::abs(in)<=half && (curve.empty() || in>curve.back()[0])) curve.push_back({in,std::clamp(in*f,limit[0],limit[1])});
        rule.curve=std::move(curve);
    }
    if (std::count_if(program.engine.boneRules.begin(),program.engine.boneRules.end(),[&](const auto &other) {
        return other.source==out.source && other.model==out.model;
    })>=64) throw Fault{"too many bone rules for one model"};
    program.stats.features.boneRules=true;
    program.engine.boneRules.push_back(std::move(out));
    program.engine.boneRuleValues.emplace_back();
    program.boneRuleInputs.push_back(inputs);
}

void Compiler::load_engine_material(const File &file,const Section &section) {
    using Property=EngineMaterial::Property;
    // The setting and how many of it one section may hold.
    constexpr struct {SV key;Property::Kind kind;std::ptrdiff_t most;} settings[]={
        {"float",Property::Float,32},{"color",Property::Color,16},{"vector",Property::Vector,8},
        {"keyword",Property::Keyword,32},{"pass",Property::Pass,16},{"queue",Property::Queue,1}};
    auto allowed=[](SV name,Property::Kind kind) {
        const bool property=kind!=Property::Keyword && kind!=Property::Pass;
        return name.size()>=2 && name.size()<=96 && (!property || name[0]=='_') &&
            std::all_of(name.begin(),name.end(),[&](char c) {
                return c=='_' || (c>='A' && c<='Z') || (c>='0' && c<='9') || (kind!=Property::Keyword && c>='a' && c<='z');
            });
    };
    EngineMaterial rule{file.path,section.name};
    MaterialInputs inputs;
    std::unordered_set<string> keys;
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto setting=pair_of(section.lines[i]);
        const auto &key=setting.first,&value=setting.second;
        if (value.empty()) throw Fault{"missing material setting"};
        const auto known=std::find_if(std::begin(settings),std::end(settings),[&](const auto &s){return s.key==key;});
        if (key=="mesh") {
            if (!object_name(value) || rule.meshes.size()>=8) throw Fault{"invalid material mesh"};
            rule.meshes.push_back(value);
        } else if (known==std::end(settings)) {
            if (!keys.insert(key).second) throw Fault{"duplicate material setting"};
            if (key=="slot") {
                const auto slot=number(value);
                if (slot<0 || slot>=32) throw Fault{"invalid material slot"};
                rule.slot=unsigned(slot);
            } else if (key=="active") inputs.active=expression(lower(value));
            else throw Fault{"unknown material setting"};
        } else {
            auto parts=split(value);
            Property property{known->kind,{}};
            if (property.kind!=Property::Queue) {
                property.name=parts.front();
                if (!allowed(property.name,property.kind)) throw Fault{"invalid material property"};
                parts.erase(parts.begin());
            }
            if (parts.size()!=property.components()) throw Fault{"wrong number of material values"};
            if (std::count_if(rule.properties.begin(),rule.properties.end(),[&](const auto &p){return p.kind==property.kind;})>=known->most)
                throw Fault{"too many material properties"};
            // One name has one value, also as a colour and a vector.
            if (std::any_of(rule.properties.begin(),rule.properties.end(),[&](const auto &p) {
                    return p.name==property.name && (p.kind==property.kind || (!p.switches() && !property.switches()));
                })) throw Fault{"duplicate material property"};
            std::array<Id,4> values{};
            for (size_t k=0;k<parts.size();++k)
                if (!(values[k]=expression(lower(parts[k])))) throw Fault{"empty material value"};
            rule.properties.push_back(std::move(property));
            inputs.values.push_back(values);
        }
    }
    if (rule.meshes.empty() || rule.properties.empty()) throw Fault{"expected a material mesh and a property"};
    program.stats.features.engineMaterials=true;
    program.engine.materials.push_back(std::move(rule));
    program.engine.materialValues.push_back({false,std::vector<std::array<float,4>>(inputs.values.size())});
    program.materialInputs.push_back(std::move(inputs));
}

void Compiler::load_engine_effect(const File &file,const Section &section) {
    EngineEffect rule{file.path,section.name};
    EffectInputs inputs;
    std::unordered_set<string> keys;
    const auto flag=[](const string &text) {
        const auto value=lower(text);
        if (value!="on" && value!="off") throw Fault{"expected on or off for an effect"};
        return value=="on";
    };
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate effect setting"};
        if (key=="effect") {
            // The name of a prefab of the game. Paths and files of a package
            // never reach the game's loader.
            if (value.size()>128 || !std::all_of(value.begin(),value.end(),[](char c) {
                    return c=='_' || c=='-' || (c>='0' && c<='9') || (c>='a' && c<='z') || (c>='A' && c<='Z');
                })) throw Fault{"invalid effect name"};
            rule.effect=value;
        } else if (key=="model" || key=="bone") {
            if (!object_name(value)) throw Fault{"invalid effect "+key};
            (key=="model"?rule.model:rule.bone)=value;
        } else if (key=="offset") {
            const auto parts=split(lower(value));
            if (parts.size()!=3) throw Fault{"wrong number of effect components"};
            for (size_t k=0;k<3;++k) if (!(inputs.offset[k]=expression(parts[k]))) throw Fault{"empty effect component"};
        } else if (key=="active") inputs.active=expression(lower(value));
        else if (key=="rotate") rule.rotation=flag(value);
        else if (key=="repeat") rule.repeat=flag(value);
        else throw Fault{"unknown effect setting"};
    }
    // An effect that always plays is a mistake more often than a wish.
    if (rule.effect.empty() || !inputs.active) throw Fault{"effect requires a name and active"};
    if (std::count_if(program.engine.effects.begin(),program.engine.effects.end(),
            [&](const auto &other) {return other.source==rule.source;})>=32) throw Fault{"too many effects"};
    program.stats.features.engineEffects=true;
    program.engine.effects.push_back(std::move(rule));
    program.engine.effectValues.emplace_back();
    program.effectInputs.push_back(inputs);
}
} // namespace ef::script
