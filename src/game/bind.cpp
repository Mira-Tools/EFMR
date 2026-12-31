#include "bind.h"

namespace ef::il2cpp {
bool Binder::open(HMODULE module) {
    game=module;
    const auto resolve=[&](auto &fn,const char *name) {
        fn=reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(module,name));
        return fn!=nullptr;
    };
    if (api.bind(module) && fields.bind(module) && resolve(gchandle_new,"il2cpp_gchandle_new") &&
        resolve(class_get_type,"il2cpp_class_get_type") && resolve(type_get_object,"il2cpp_type_get_object") &&
        resolve(object_get_class,"il2cpp_object_get_class") && resolve(class_from_type,"il2cpp_class_from_type")) return true;
    missing="il2cpp exports";
    return false;
}
bool Binder::scan(Object domain) {
    missing.clear();
    note.clear();
    assemblies=api.domain_get_assemblies(domain,&count);
    if (!assemblies || !count) return false;
    cachedPtr=offset(type("UnityEngine","Object"),"Object","m_CachedPtr",missing);
    return true;
}
Object Binder::type(const char *ns,const char *name) const {
    for (size_t i=0;i<count;++i)
        if (const auto image=api.assembly_get_image(assemblies[i]))
            if (const auto klass=api.class_from_name(image,ns,name)) return klass;
    return nullptr;
}
Object Binder::type_object(Object klass) {
    const auto object=klass?type_get_object(class_get_type(klass)):nullptr;
    if (object) gchandle_new(object,false);
    return object;
}
size_t Binder::offset(Object klass,const char *label,const char *name,std::string &list) {
    const auto found=klass?fields.class_get_field_from_name(klass,name):nullptr;
    if (!found) {
        add(list,std::string(label)+'.'+name);
        return SIZE_MAX;
    }
    return fields.field_get_offset(found);
}
Object Binder::statics(Object klass,const char *label,const char *name,std::string &list) {
    const auto found=klass?fields.class_get_field_from_name(klass,name):nullptr;
    if (!found) add(list,std::string(label)+'.'+name);
    return found;
}
Object Binder::read_static(Object field) const {
    Object value{};
    if (field) fields.field_static_get_value(field,&value);
    return value;
}
}
