#pragma once
#include "il2cpp.h"
#include <cstring>
#include <type_traits>

// Binding of game methods for modules that call many of them. A Method
// carries its MethodInfo along, which generated entries take last.
namespace ef::il2cpp {
template<class F> struct Method;
template<class R,class... A> struct Method<R(A...)> {
    Object info{};
    R (*entry)(A...,const void *){};
    explicit operator bool() const {return entry!=nullptr;}
    R operator()(A... a) const {return entry(a...,info);}
};

struct Binder {
    uid::UnityApi api;
    Fields fields;
    HMODULE game{};
    Weak (*gchandle_new)(Object,bool){};
    Object (*class_get_type)(Object){};
    Object (*type_get_object)(Object){};
    Object (*object_get_class)(Object){};
    Object (*class_from_type)(Object){};
    // Object.m_CachedPtr, null once Unity destroyed the native side.
    size_t cachedPtr=SIZE_MAX;
    // What a required and an optional part of the module lack.
    std::string missing,note;

    // The exports only. Fails before the game code is loaded.
    bool open(HMODULE module);
    // On an attached thread. The assemblies are there once Unity runs.
    bool scan(Object domain);
    Object type(const char *ns,const char *name) const;
    // System.Type of a class, kept alive for the process.
    Object type_object(Object klass);
    template<class F> bool need(Method<F> &m,Object klass,const char *label,const char *name,int result,
                                std::initializer_list<Param> params,bool isStatic=false) {
        return bind(m,klass,label,name,result,params,isStatic,missing);
    }
    template<class F> bool want(Method<F> &m,Object klass,const char *label,const char *name,int result,
                                std::initializer_list<Param> params,bool isStatic=false) {
        return bind(m,klass,label,name,result,params,isStatic,note);
    }
    size_t offset(Object klass,const char *label,const char *name,std::string &list);
    // A static field, read with read_static.
    Object statics(Object klass,const char *label,const char *name,std::string &list);
    Object read_static(Object field) const;
    bool alive(Object o) const {return o && field(o,cachedPtr)!=nullptr;}
    static Object field(Object o,size_t at) {
        Object value{};
        std::memcpy(&value,static_cast<char *>(o)+at,sizeof(value));
        return value;
    }
    static void add(std::string &list,const std::string &item) {list+=(list.empty()?"":",")+item;}
private:
    Object *assemblies{};
    size_t count{};
    template<class F> bool bind(Method<F> &m,Object klass,const char *label,const char *name,int result,
                                std::initializer_list<Param> params,bool isStatic,std::string &list) {
        m.info=klass?find(api,klass,name,result,params,isStatic):nullptr;
        m.entry=m.info?reinterpret_cast<decltype(m.entry)>(entry(m.info,game)):nullptr;
        if (!m.entry) add(list,std::string(label)+'.'+name);
        return m.entry!=nullptr;
    }
};

// Il2CppArray of references or structs: the length, then the elements.
struct Array {
    static constexpr size_t lengthAt=0x18,dataAt=0x20;
    static size_t size(Object array) {
        size_t n{};
        if (array) std::memcpy(&n,static_cast<char *>(array)+lengthAt,sizeof(n));
        return n;
    }
    template<class T> static const T *data(Object array) {
        return reinterpret_cast<const T *>(static_cast<char *>(array)+dataAt);
    }
};
}
