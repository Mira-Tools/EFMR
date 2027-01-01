#include "performance.h"
#include "pmx.h"
#include <algorithm>
#include <stdexcept>

namespace ef::motion {
namespace {
std::string file_name(const std::filesystem::path &path) {
    const auto name=path.filename().u8string();
    return {reinterpret_cast<const char *>(name.data()),name.size()};
}
template<class T> std::unique_ptr<const T> read_with(T (*load)(const std::filesystem::path &),const std::filesystem::path &path) {
    try {return std::make_unique<const T>(load(path));}
    catch (const std::exception &e) {throw std::runtime_error(file_name(path)+": "+e.what());}
}
std::unique_ptr<const Vmd> read(const std::filesystem::path &path) {return read_with(read_vmd,path);}
}
std::shared_ptr<const Performance> load_performance(const Set &set) {
    auto p=std::make_shared<Performance>();
    p->set=set;
    const auto note=[&](const std::string &text) {p->note+=(p->note.empty()?"":", ")+text;};
    if (!set.note.empty()) note(set.note);
    // The usual skeleton plays any motion, so a model may fail.
    if (!set.model.empty()) try {
        p->skeleton=read_pmx(set.model);
        note("skeleton of "+file_name(set.model)+" with "+std::to_string(p->skeleton.bones.size())+" bones");
    } catch (const std::exception &e) {note(file_name(set.model)+" left out: "+e.what());}
    if (p->skeleton.bones.empty()) p->skeleton=standard_skeleton();
    if (converted(set.camera)) {
        p->bakedCamera=read_with(read_baked,set.camera);
        if (p->bakedCamera->camera.empty()) throw std::runtime_error(file_name(set.camera)+": no camera in the file");
    } else if (!set.camera.empty()) p->cameraFile=read(set.camera);
    for (size_t i=0;i<set.motions.size();++i) {
        if (converted(set.motions[i])) {
            Performance::Dancer d;
            d.baked=read_with(read_baked,set.motions[i]);
            if (d.baked->bodies.empty()) throw std::runtime_error(file_name(set.motions[i])+": no motion in the file");
            p->dancers.push_back(std::move(d));
            continue;
        }
        auto motion=read(set.motions[i]);
        if (motion->bones.empty() && motion->morphs.empty()) {
            // Names do not always tell a camera file from a motion.
            if (!p->cameraFile && !motion->camera.empty()) p->cameraFile=std::move(motion);
            continue;
        }
        Performance::Dancer d;
        d.motion=std::move(motion);
        if (i<set.faces.size() && !set.faces[i].empty()) d.face=read(set.faces[i]);
        d.solver=std::make_unique<const Solver>(p->skeleton,*d.motion);
        p->dancers.push_back(std::move(d));
    }
    if (p->bakedCamera) p->camera=&p->bakedCamera->camera;
    else if (p->cameraFile && !p->cameraFile->camera.empty()) p->camera=&p->cameraFile->camera;
    else if (!p->dancers.empty() && p->dancers[0].motion && !p->dancers[0].motion->camera.empty()) p->camera=&p->dancers[0].motion->camera;
    if (p->dancers.empty() && !p->camera) throw std::runtime_error("no motion and no camera in the files");
    uint32_t last{};
    double longest{};
    for (const auto &d:p->dancers) {
        if (d.motion) last=std::max({last,d.motion->last,d.face?d.face->last:0u});
        else for (const auto &body:d.baked->bodies) longest=std::max({longest,body.length,body.face.seconds()});
    }
    if (p->camera) last=std::max(last,p->camera->keys.back().frame);
    p->length=std::max(longest,last/frameRate);
    if (!p->dancers.empty() && p->dancers[0].solver)
        if (const auto &unused=p->dancers[0].solver->unused;!unused.empty())
            note(std::to_string(unused.size())+" bone tracks without a counterpart");
    return p;
}
}
