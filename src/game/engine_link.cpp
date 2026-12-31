#include "engine_link.h"
#include <algorithm>
#include <ostream>
#include <thread>

namespace ef::engine {
const char *label(int state) {
    constexpr const char *names[]={"off","waiting for Unity","starting","unavailable","active"};
    return names[state];
}

Link::State Link::connect(uid::UnityApi &api,il2cpp::Fields &fields,Discover discover) {
    const auto game=GetModuleHandleW(L"GameAssembly.dll");
    if (!game) return Pending;
    missing.clear();
    if (!api.bind(game) || !fields.bind(game)) {
        missing="il2cpp exports";
        return Unavailable;
    }
    const auto domain=api.domain_get();
    const auto main=il2cpp::game_thread();
    if (!domain || !main) return Pending;
    const auto thread=api.thread_attach(domain);
    if (!thread) return Unavailable;
    mainThread.store(main);
    Binder binder(api,fields,game,domain,missing);
    const bool found=discover(binder);
    api.thread_detach(thread);
    return found?Ready:Unavailable;
}

void Link::on_frame(uid::UnityApi &api,il2cpp::Fields &fields,Discover discover) {
    if (state.load()!=Pending || !wanted) return;
    const auto now=GetTickCount64();
    if (!nextAttempt) {nextAttempt=now+3000;return;}
    if (now<nextAttempt) return;
    if (attempts==6) {state.store(Unavailable);return;}
    nextAttempt=now+(1000ull<<attempts++);
    state.store(Connecting);
    try {
        std::thread([this,&api,&fields,discover] {
            try {state.store(connect(api,fields,discover));}
            catch (...) {state.store(Unavailable);}
        }).detach();
    } catch (...) {state.store(Unavailable);}
}

void Notes::add(std::string line) {
    std::lock_guard lock(guard);
    // A game that keeps finding new ones must not grow the log for ever.
    if (seen.size()>=256 || std::find(seen.begin(),seen.end(),line)!=seen.end()) return;
    seen.push_back(line);
    pending.push_back(std::move(line));
}
void Notes::clear() {
    std::lock_guard lock(guard);
    seen.clear();
}
void Notes::write(std::ostream &log) {
    std::vector<std::string> lines;
    {
        std::lock_guard lock(guard);
        lines.swap(pending);
    }
    for (const auto &line:lines) log<<line<<'\n';
}
}
