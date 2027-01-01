#include "compiler.h"
#include <algorithm>
#include <cmath>

namespace ef::script {
void Compiler::load_sound(const File &file,const Section &section) {
    ScriptSound sound;
    sound.source=file.path;
    sound.section=section.name;
    std::unordered_set<string> keys;
    const auto scalar=[](const string &text,float low,float high) {
        float value{};
        const auto end=text.data()+text.size();
        const auto [at,error]=std::from_chars(text.data(),end,value);
        if (error!=std::errc{} || at!=end || !(value>=low && value<=high)) throw Fault{"invalid sound number"};
        return value;
    };
    const auto flag=[](const string &text) {
        const auto value=lower(text);
        if (value!="on" && value!="off") throw Fault{"expected on or off for a sound"};
        return value=="on";
    };
    const auto add=[&](const string &name) {
        auto path=asset(root,file.dir,name);
        if (name.empty() || path.empty()) throw Fault{"invalid sound file"};
        sound.files.push_back(std::move(path));
    };
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate sound setting"};
        if (key=="file") add(value);
        else if (key=="files") for (const auto &name:split(value)) add(name);
        else if (key=="pick") {
            const auto text=lower(value);
            if (text=="no_repeat") sound.pick=ScriptSound::NoRepeat;
            else if (text=="random") sound.pick=ScriptSound::Random;
            else if (text=="in_order") sound.pick=ScriptSound::InOrder;
            else throw Fault{"unknown sound pick"};
        } else if (key=="bus") {
            const auto text=lower(value);
            if (text=="sfx") sound.bus=ScriptSound::Effects;
            else if (text=="voice") sound.bus=ScriptSound::Voice;
            else if (text=="bgm") sound.bus=ScriptSound::Music;
            else throw Fault{"unknown sound bus"};
        } else if (key=="volume") sound.volume=scalar(value,0,4);
        else if (key=="pitch") {
            const auto parts=split(value);
            if (parts.empty() || parts.size()>2) throw Fault{"invalid sound pitch"};
            sound.pitch={scalar(parts.front(),.25f,4),scalar(parts.back(),.25f,4)};
        } else if (key=="loop") sound.loop=flag(value);
        else if (key=="spatial") sound.spatial=flag(value);
        else if (key=="duck_music") sound.duck=flag(value);
        else if (key=="model" || key=="bone") {
            // Names go to the engine as they are written.
            if (value.size()>128 || value.find_first_of("/\"")!=string::npos) throw Fault{"invalid sound "+key};
            (key=="model"?sound.model:sound.bone)=value;
        } else if (key=="min_distance") sound.closest=scalar(value,0,1000);
        else if (key=="max_distance") sound.farthest=scalar(value,.1f,1000);
        else if (key=="cooldown") sound.cooldown=scalar(value,0,3600);
        else if (key=="fade") sound.fade=scalar(value,0,10);
        else throw Fault{"unknown sound setting"};
    }
    if (keys.contains("file")==keys.contains("files") || sound.files.size()>64) throw Fault{"expected one file or a list of files"};
    if (sound.closest>=sound.farthest) throw Fault{"sound max_distance must exceed min_distance"};
    if (!sound.spatial && (keys.contains("model") || keys.contains("bone") || keys.contains("min_distance") || keys.contains("max_distance")))
        throw Fault{"sound place requires spatial"};
    if (!program.soundIds.emplace(resolve(section.name),u32(program.sounds.size())).second) throw Fault{"duplicate sound"};
    program.stats.features.sound=true;
    program.sounds.push_back(std::move(sound));
}

Instruction Compiler::sound_command(bool stop,const string &value) {
    if (!value.starts_with("nativesound")) throw Fault{"expected a NativeSound section"};
    program.stats.features.sound=true;
    const auto id=resolve(value);
    program.soundCommands.push_back(id);
    return {Op::Sound,id,u32(stop)};
}
// Only this package's own sections satisfy its commands.
void Compiler::check_sounds() const {
    for (const auto id:program.soundCommands)
        if (!program.soundIds.contains(id)) throw Fault{"missing sound declaration"};
}
} // namespace ef::script
