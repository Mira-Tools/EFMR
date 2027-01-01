#include "compiler.h"
#include <algorithm>
#include <cmath>

namespace ef::script {
// A bone of the palette that carries a prop, declared by the layout as
// prop=<bone>,NativeProp....
void Compiler::prop_bone(SkeletonLayout &layout,const string &value) {
    const auto fields=split(lower(value));
    if (fields.size()!=2 || number(fields[0])<0 || !fields[1].starts_with("nativeprop")) throw Fault{"invalid prop bone"};
    layout.props.push_back({u32(number(fields[0])),resolve(fields[1])});
    program.stats.features.prop=true;
}
void Compiler::load_prop(const Section &section) {
    PropTrack prop;
    std::unordered_set<string> keys;
    const auto scalar=[](const string &text) {
        float value{};
        const auto end=text.data()+text.size();
        const auto [at,error]=std::from_chars(text.data(),end,value);
        if (error!=std::errc{} || at!=end || !std::isfinite(value)) throw Fault{"invalid prop number"};
        return value;
    };
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,raw]=pair_of(section.lines[i]);
        const auto value=lower(raw);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate prop setting"};
        if (key=="time") prop.time=expression(value);
        else if (key=="scale") prop.scale=expression(value);
        else if (key=="track") {
            if (!value.starts_with("resource")) throw Fault{"expected a track resource"};
            prop.keys=resolve(value);
        } else if (key=="parent."+std::to_string(prop.grips.size())) {
            const auto fields=split(value);
            if ((fields.size()!=2 && fields.size()!=9) || number(fields[1])<0) throw Fault{"invalid prop parent"};
            rig::PropTrack::Grip grip;
            grip.start=scalar(fields[0]);
            grip.bone=u32(number(fields[1]));
            if (fields.size()==9) {
                grip.position={scalar(fields[2]),scalar(fields[3]),scalar(fields[4])};
                const camera::Quat q{scalar(fields[5]),scalar(fields[6]),scalar(fields[7]),scalar(fields[8])};
                if (!(dot(q,q)>1e-6f)) throw Fault{"invalid prop parent"};
                grip.rotation=camera::normalize(q);
            }
            if (!prop.grips.empty() && !(prop.grips.back().start<grip.start)) throw Fault{"expected increasing prop times"};
            prop.grips.push_back(grip);
        } else throw Fault{"unknown prop setting"};
    }
    if (!prop.time || !prop.keys || prop.grips.empty()) throw Fault{"prop requires time, track and parent.0"};
    program.stats.features.prop=true;
    if (!program.props.emplace(resolve(section.name),std::move(prop)).second) throw Fault{"duplicate prop"};
}
void Compiler::check_props() const {
    for (const auto &[_,layout]:program.skeletons) {
        if (layout.props.empty()) continue;
        if (!layout.weights.empty()) throw Fault{"weighted skeleton cannot carry props"};
        std::vector<bool> used(layout.bones);
        for (const auto &part:layout.parts) for (u32 i=0;i<part.bones;++i) used[part.offset+i]=true;
        const auto body=used;
        for (const auto &[bone,id]:layout.props) {
            const auto prop=program.props.find(id);
            if (prop==program.props.end()) throw Fault{"missing prop declaration"};
            if (bone>=layout.bones || used[bone]) throw Fault{"prop bone must be free"};
            used[bone]=true;
            for (const auto &grip:prop->second.grips)
                if (grip.bone>=layout.bones || !body[grip.bone]) throw Fault{"prop parent must belong to a component"};
        }
    }
    for (const auto &[_,prop]:program.props) {
        const auto found=program.declarations.find(prop.keys);
        if (found==program.declarations.end()) throw Fault{"missing prop track"};
        const auto &d=found->second;
        const bool rows=d.stride && program.exprs[d.stride].op==Code::Num && program.exprs[d.stride].value==32;
        if (!rows || d.image || (d.path.empty() && d.initial.empty())) throw Fault{"expected a prop track with a stride of 32"};
        std::error_code ec;
        if (!d.path.empty()) if (const auto size=fs::file_size(d.path,ec);ec || !size || size%32) throw Fault{"invalid prop track size"};
    }
}
} // namespace ef::script
