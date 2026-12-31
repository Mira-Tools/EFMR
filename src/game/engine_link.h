#pragma once
#include "il2cpp.h"
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

// What the modules that act on live objects share: typed calls, a lookup
// that lists what a game version lacks, and the connection on a thread of
// its own.
namespace ef::engine {
using il2cpp::Object;
using il2cpp::Weak;

// One generated entry with its MethodInfo, which it expects last. Instance
// methods list their object as the first argument.
template<class> struct Call;
template<class R,class... A> struct Call<R(A...)> {
    Object info{};
    R (*fn)(A...,const void *){};
    explicit operator bool() const {return fn!=nullptr;}
    R operator()(A... args) const {return fn(args...,info);}
};

struct Binder {
    const uid::UnityApi &api;
    il2cpp::Fields &fields;
    HMODULE game;
    // Receives "Class.Member" for each requirement that is not met.
    std::string *missing;
    // Receives what only one part of a module lacks, through want or while
    // a Part exists.
    std::string *optional{};
    struct Part {
        Binder &b;
        std::string *needed;
        explicit Part(Binder &binder):b(binder),needed(binder.missing) {if (b.optional) b.missing=b.optional;}
        ~Part() {b.missing=needed;}
        Part(const Part &)=delete;
        Part &operator=(const Part &)=delete;
    };
    Object *assemblies{};
    size_t count{};

    Binder(const uid::UnityApi &api,il2cpp::Fields &fields,HMODULE game,Object domain,std::string &missing)
        :api(api),fields(fields),game(game),missing(&missing) {assemblies=api.domain_get_assemblies(domain,&count);}
    void lack(const std::string &item) {*missing+=(missing->empty()?"":",")+item;}
    Object type(const char *ns,const char *name) {
        for (size_t i=0;assemblies && i<count;++i)
            if (const auto image=api.assembly_get_image(assemblies[i]))
                if (const auto klass=api.class_from_name(image,ns,name)) return klass;
        lack(name);
        return nullptr;
    }
    // The class itself is already listed if it was not found.
    template<class F> bool call(Call<F> &out,Object klass,const char *name,int result,
                                std::initializer_list<il2cpp::Param> params,bool isStatic=false) {
        if (!klass) return false;
        out.info=il2cpp::find(api,klass,name,result,params,isStatic);
        out.fn=reinterpret_cast<decltype(out.fn)>(il2cpp::entry(out.info,game));
        if (!out.fn) lack(std::string(name)+(out.info?" entry":""));
        return out.fn!=nullptr;
    }
    template<class F> bool want(Call<F> &out,Object klass,const char *name,int result,
                                std::initializer_list<il2cpp::Param> params,bool isStatic=false) {
        const Part part(*this);
        return call(out,klass,name,result,params,isStatic);
    }
    // A static field, read with Live::read_static.
    Object statics(Object klass,const char *name) {
        const auto field=klass?fields.class_get_field_from_name(klass,name):nullptr;
        if (klass && !field) lack(name);
        return field;
    }
    size_t offset(Object klass,const char *name) {
        const auto field=klass?fields.class_get_field_from_name(klass,name):nullptr;
        if (field) return fields.field_get_offset(field);
        if (klass) lack(name);
        return SIZE_MAX;
    }
    template<class F> bool exported(F &out,const char *name) {
        out=reinterpret_cast<F>(GetProcAddress(game,name));
        if (!out) lack(name);
        return out!=nullptr;
    }
    // System.Type of a class. It serves for the rest of the process.
    Object type_object(Object klass) {
        Object (*type)(Object){};
        Object (*object)(Object){};
        Weak (*keep)(Object,bool){};
        if (!klass || !exported(type,"il2cpp_class_get_type") || !exported(object,"il2cpp_type_get_object") ||
            !exported(keep,"il2cpp_gchandle_new")) return nullptr;
        const auto out=object(type(klass));
        if (out) keep(out,false);
        return out;
    }
};

inline Object field(Object o,size_t offset) {
    Object value{};
    if (o) std::memcpy(&value,static_cast<char *>(o)+offset,sizeof(value));
    return value;
}

// Il2CppArray of references or structs: the length, then the elements.
inline size_t length(Object array) {
    size_t n{};
    if (array) std::memcpy(&n,static_cast<char *>(array)+0x18,sizeof(n));
    return n;
}
template<class T> const T *elements(Object array) {
    return reinterpret_cast<const T *>(static_cast<char *>(array)+0x20);
}

// What a module needs to hold on to live objects.
struct Live {
    uid::UnityApi api;
    il2cpp::Fields fields;
    // A strong handle for any thread that is attached to the domain.
    Weak (*keep)(Object,bool){};
    Object (*object_class)(Object){};
    // Object.m_CachedPtr, null once Unity destroyed the native side.
    size_t cachedPtr=SIZE_MAX;
    HMODULE module{};
    void bind(Binder &b) {
        module=b.game;
        b.exported(keep,"il2cpp_gchandle_new");
        b.exported(object_class,"il2cpp_object_get_class");
        cachedPtr=b.offset(b.type("UnityEngine","Object"),"m_CachedPtr");
    }
    bool alive(Object o) const {return o && field(o,cachedPtr)!=nullptr;}
    // Names of bones and controls are ASCII. Anything else reads as '?'.
    std::string text(Object string) const {
        std::string out;
        const int n=string?api.string_length(string):0;
        const auto chars=n>0?api.string_chars(string):nullptr;
        for (int i=0;i<n;++i) out+=chars[i]<0x80?char(chars[i]):'?';
        return out;
    }
    // Adds the references of a System.Collections.Generic.List.
    void append(Object list,std::vector<Object> &out) const {
        if (!list) return;
        const auto klass=object_class(list);
        const auto items=fields.class_get_field_from_name(klass,"_items"),size=fields.class_get_field_from_name(klass,"_size");
        if (!items || !size) return;
        const auto array=field(list,fields.field_get_offset(items));
        int32_t count{};
        std::memcpy(&count,static_cast<char *>(list)+fields.field_get_offset(size),sizeof(count));
        for (int32_t i=0;i<count && size_t(i)<length(array);++i)
            if (const auto o=elements<Object>(array)[i]) out.push_back(o);
    }
    Object read_static(Object slot) const {
        Object value{};
        if (slot) fields.field_static_get_value(slot,&value);
        return value;
    }
};

// Connects once something is wanted, a few seconds into the game, and
// retries with backoff until the managed code is there.
struct Link {
    enum State : int { Idle, Pending, Connecting, Unavailable, Ready };
    std::atomic<int> state{Idle};
    std::atomic<DWORD> mainThread{};
    // Written by the connecting thread before it publishes the state.
    std::string missing;
    // Render thread only.
    bool wanted{};
    unsigned attempts{};
    uint64_t nextAttempt{};

    bool on_main() const {return mainThread.load(std::memory_order_relaxed)==GetCurrentThreadId();}
    bool ready() const {return state.load()==Ready;}
    // Whether the connecting thread has finished writing.
    bool settled() const {const int s=state.load();return s==Ready || s==Unavailable;}
    void request(bool want) {
        wanted=want;
        const int s=state.load();
        if (want && (s==Idle || s==Unavailable)) {
            attempts=0;
            nextAttempt=0;
            state.store(Pending);
        } else if (!want && s==Pending) state.store(Idle);
    }
    // Connects once more, for entries that were not wanted before.
    void again() {
        if (!ready()) return;
        attempts=0;
        nextAttempt=1;
        state.store(Pending);
    }
    // Binds and hooks for `discover`, which returns whether the module can
    // work. It runs attached to the managed domain.
    using Discover=bool (*)(Binder &);
    void on_frame(uid::UnityApi &api,il2cpp::Fields &fields,Discover discover);
private:
    State connect(uid::UnityApi &api,il2cpp::Fields &fields,Discover discover);
};
const char *label(int state);

// Findings of the main thread for the log, which belongs to the render
// thread. Each distinct line is kept once.
class Notes {
    std::mutex guard;
    std::vector<std::string> pending,seen;
public:
    void add(std::string line);
    void clear();
    void write(std::ostream &log);
};
}
