#include "voice_files.h"
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <limits>

namespace ef::voices::device {
namespace {
constexpr size_t readyLimit=8;
// Banks of the user, of an event and of a bus.
constexpr uint32_t eventBank=0x1e;
constexpr bool is_bank(uint32_t codec) {return !codec || codec==eventBank || codec==0x1f;}

// Whether an address is in the sound engine and can be used this way.
bool inside(HMODULE module,const void *at,bool code,bool writable=false) {
    MEMORY_BASIC_INFORMATION info{};
    if (!at || !VirtualQuery(at,&info,sizeof info) || info.AllocationBase!=module || info.State!=MEM_COMMIT) return false;
    const auto p=info.Protect&0xff;
    const bool runs=p==PAGE_EXECUTE || p==PAGE_EXECUTE_READ || p==PAGE_EXECUTE_READWRITE || p==PAGE_EXECUTE_WRITECOPY;
    const bool writes=p==PAGE_READWRITE || p==PAGE_WRITECOPY || p==PAGE_EXECUTE_READWRITE || p==PAGE_EXECUTE_WRITECOPY;
    return code?runs:(writable?writes:!(info.Protect&(PAGE_NOACCESS|PAGE_GUARD)));
}
// The address that an instruction at `at` with its offset at `in` refers to.
const uint8_t *target(const uint8_t *at,size_t in) {
    int32_t offset;
    std::memcpy(&offset,at+in,4);
    return at+in+4+offset;
}
const uint8_t *search(const uint8_t *from,size_t size,std::initializer_list<uint8_t> bytes) {
    const auto it=std::search(from,from+size,bytes.begin(),bytes.end());
    return it==from+size?nullptr:it;
}
std::string label(const Supply &s) {return s.pack->file+" "+s.recording->voice;}
std::string mismatch(const std::string &line,uint32_t has,uint32_t needs) {
    return line+": encoded as "+std::string(encoding_name(has))+", but the game has "+std::string(encoding_name(needs));
}
HANDLE scratch() {
    wchar_t folder[MAX_PATH+1],path[MAX_PATH+1];
    if (!GetTempPathW(MAX_PATH,folder) || !GetTempFileNameW(folder,L"efv",0,path)) return INVALID_HANDLE_VALUE;
    // Gone with its last handle. The engine reads it with overlapped calls.
    const auto file=CreateFileW(path,GENERIC_READ|GENERIC_WRITE|DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_OVERLAPPED,nullptr);
    if (file==INVALID_HANDLE_VALUE) DeleteFileW(path);
    return file;
}
bool store(HANDLE file,const std::vector<uint8_t> &data) {
    OVERLAPPED at{};
    DWORD written{};
    at.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if (!at.hEvent) return false;
    const bool sent=WriteFile(file,data.data(),DWORD(data.size()),nullptr,&at) || GetLastError()==ERROR_IO_PENDING;
    const bool done=sent && GetOverlappedResult(file,&at,&written,TRUE) && written==data.size();
    CloseHandle(at.hEvent);
    return done;
}
}
std::atomic<Device *> Device::here{};

Object *locate(const void *import,std::string &missing) {
    const auto engine=GetModuleHandleW(L"AkSoundEngine.dll");
    const auto fail=[&](const char *what) -> Object * {missing=what;return nullptr;};
    if (!engine) return fail("AkSoundEngine.dll");
    // A generated import keeps the address of the function once it was used.
    const auto code=static_cast<const uint8_t *>(import);
    const auto load=code?search(code,0x20,{0x48,0x8b,0x05}):nullptr;
    const uint8_t *at{};
    if (load) std::memcpy(&at,target(load,3),sizeof at);
    if (!at) return fail("LoadFilePackage address");
    for (int hops=0;hops<3 && inside(engine,at,true) && *at==0xe9;++hops) at=target(at,1);
    if (!inside(engine,at,true)) return fail("LoadFilePackage address");
    // It hands the device over to the function that does the work.
    const auto lea=search(at,0x10,{0x48,0x8d,0x0d});
    const auto object=lea?reinterpret_cast<Object *>(const_cast<uint8_t *>(target(lea,3))):nullptr;
    if (!inside(engine,object,false,true) || !inside(engine,object->files,false) || !inside(engine,object->hook,false)) return fail("audio file device");
    for (unsigned i=0;i<FileSlots;++i) if (!inside(engine,object->files[i],true)) return fail("audio file device functions");
    for (unsigned i=0;i<HookSlots;++i) if (!inside(engine,object->hook[i],true)) return fail("audio file device functions");
    // The places in the structures, as the functions themselves use them.
    const auto has=[](void *f,size_t size,std::initializer_list<uint8_t> bytes) {return search(static_cast<const uint8_t *>(f),size,bytes)!=nullptr;};
    if (!has(object->files[Find],0x30,{0x83,0x7a,0x14,0x00}) || !has(object->files[Find],0x40,{0x48,0x8b,0x42,0x0c}) ||
        !has(object->files[Find],0x80,{0x48,0x8d,0x8f,0x98,0x00,0x00,0x00}) || !has(object->files[Create],0x20,{0xba,0x40,0x00,0x00,0x00}) ||
        !has(object->hook[Close],0x60,{0x48,0x8b,0x4f,0x30}) || !has(object->hook[Read],0x130,{0x48,0x8b,0x56,0x10}) ||
        !has(object->hook[Read],0x130,{0xff,0x56,0x18}) || !has(object->hook[Read],0x130,{0x48,0x83,0xc5,0x18})) return fail("audio file device layout");
    return object;
}

bool Device::attach(Object *o,const std::array<std::string,LanguageCount> &names,int current,std::string &missing) {
    if (attached()) return true;
    for (size_t i=0;i<names.size();++i) folders[i].assign(names[i].begin(),names[i].end());
    // The language in use has to be the one that everything is looked up in.
    if (!o->names || !o->count || o->count>64 || current<0 || current>=LanguageCount || !o->current || id(o,current)!=o->current) {
        missing="languages of the audio packages";
        return false;
    }
    std::copy_n(o->files,FileSlots,files.begin());
    std::copy_n(o->hook,HookSlots,hook.begin());
    create=reinterpret_cast<CreateFile_>(files[Create]);
    find=reinterpret_cast<FindFile>(files[Find]);
    close=reinterpret_cast<CloseFile_>(hook[Close]);
    read=reinterpret_cast<ReadFiles>(hook[Read]);
    files[Find]=reinterpret_cast<void *>(&found);
    hook[Close]=reinterpret_cast<void *>(&closed);
    hook[Read]=reinterpret_cast<void *>(&started);
    here.store(this,std::memory_order_release);
    // The engine reads from its own threads. Each of the functions works
    // with and without the others.
    InterlockedExchangePointer(reinterpret_cast<void **>(&o->hook),hook.data());
    InterlockedExchangePointer(reinterpret_cast<void **>(&o->files),files.data());
    object.store(o,std::memory_order_release);
    return true;
}

uint16_t Device::id(const Object *o,int language) const {
    if (language<0 || language>=LanguageCount) return 0;
    for (uint32_t i=0;i<o->count;++i)
        if (!_wcsnicmp(o->names[i].text,folders[size_t(language)].c_str(),std::size(o->names[i].text))) return o->names[i].id;
    return 0;
}
// The engine holds its lock while it looks for a file, and when it changes
// the language or the packages.
int Device::in(Object *o,int language,Open *open,File **out) {
    const auto wanted=id(o,language);
    if (!wanted) return NotFound;
    const auto before=std::exchange(o->current,wanted);
    const int result=find(o,open,out);
    o->current=before;
    return result;
}
HANDLE Device::unpack(const Supply &supply) {
    const auto &r=*supply.recording;
    std::vector<uint8_t> data;
    std::error_code error;
    const auto refuse=[&](const char *why) {
        lines.refuse(r.id,label(supply)+": "+why);
        failed.fetch_add(1,std::memory_order_relaxed);
        return INVALID_HANDLE_VALUE;
    };
    if (!supply.pack->same(supply.pack->path,error)) return refuse("the package changed, read it again with F10");
    if (!zip::extract(supply.pack->path,r.file,data)) return refuse("the file is damaged");
    const auto file=scratch();
    if (file==INVALID_HANDLE_VALUE) return refuse("no temporary file");
    if (store(file,data)) return file;
    CloseHandle(file);
    return refuse("the temporary file cannot be written");
}
bool Device::contains(uint32_t event) {
    auto *o=object.load(std::memory_order_acquire);
    if (!o) return false;
    Flags flags;
    flags.codec=eventBank;
    flags.localised=1;
    Open open;
    open.number=event;
    open.flags=&flags;
    File *file{};
    EnterCriticalSection(&o->lock);
    const bool there=find(o,&open,&file)==Success;
    LeaveCriticalSection(&o->lock);
    if (there && file) close(&o->hook,file);
    return there;
}
void Device::tidy() {
    std::lock_guard lock(guard);
    for (const auto &[_,handle]:ready) CloseHandle(handle);
    ready.clear();
}
int Device::give(Object *o,const Supply &supply,File **out) {
    const auto &r=*supply.recording;
    HANDLE handle=INVALID_HANDLE_VALUE;
    {
        std::lock_guard lock(guard);
        if (const auto it=ready.find(r.id);it!=ready.end()) {
            handle=it->second;
            ready.erase(it);
        }
    }
    if (handle==INVALID_HANDLE_VALUE) handle=unpack(supply);
    if (handle==INVALID_HANDLE_VALUE) return NotFound;
    // From the engine's own memory, which takes it back with the handle.
    auto *file=create(o,nullptr);
    if (!file) {
        CloseHandle(handle);
        return NotFound;
    }
    file->size=r.file.size;
    file->handle=handle;
    file->device=o->device;
    *out=file;
    lines.served();
    return Success;
}
int Device::bank(Object *o,Open *open,File **out,Reading asked) {
    auto use=asked;
    Supply supply;
    if (use.custom) {
        // Make sure of the recording before the bank refers to it.
        lines.opened(open->number,asked,false);
        supply=lines.recording(use.custom);
        const auto handle=supply?unpack(supply):INVALID_HANDLE_VALUE;
        if (handle==INVALID_HANDLE_VALUE) use.custom=0;
        else {
            std::lock_guard lock(guard);
            if (const auto it=ready.find(use.custom);it!=ready.end()) {CloseHandle(it->second);ready.erase(it);}
            if (ready.size()>=readyLimit) {CloseHandle(ready.begin()->second);ready.erase(ready.begin());}
            ready.emplace(use.custom,handle);
        }
    }
    const bool other=id(o,use.language) && id(o,use.language)!=o->current;
    int result=other?in(o,use.language,open,out):NotFound;
    const bool translated=result==Success;
    if (!translated) {
        // Without a version of its own in that language the line stays.
        result=find(o,open,out);
        for (int i=0;i<LanguageCount;++i) if (id(o,i)==o->current) use.language=int8_t(i);
    }
    if (result!=Success) return result;
    lines.opened(open->number,asked,translated);
    if (!*out || (!use.custom && !lines.curious())) return result;
    auto scan=std::make_shared<Scan>();
    scan->start=(*out)->block*(*out)->blockSize;
    scan->size=uint64_t((*out)->size);
    if (use.custom) {
        scan->bank.change={use.custom,supply.recording->file.size,supply.recording->encoding};
        scan->custom=use.custom;
        scan->line=label(supply);
    }
    scan->bank.found=[this,event=open->number,asked,use,scan=scan.get()](const BankSound &s) {
        const auto encoding=scan->bank.change.encoding;
        const bool changed=use.custom && s.encoding()==encoding;
        lines.sound(event,asked,use.language,s.object,changed?0:s.source);
        if (use.custom && !changed) lines.refuse(use.custom,mismatch(scan->line,encoding,s.encoding()));
    };
    std::lock_guard lock(guard);
    scans[*out]=std::move(scan);
    reading.store(scans.size(),std::memory_order_release);
    return result;
}
int Device::look(Object *o,Open *open,File **out) {
    const auto *flags=open->flags;
    if (open->mode || !flags || !out || !lines.active()) return find(o,open,out);
    if (flags->company==1) {
        if (open->name)
            if (const auto supply=lines.file(open->name)) {
                if (supply.recording->encoding!=flags->codec)
                    lines.refuse(supply.recording->id,mismatch(label(supply),supply.recording->encoding,flags->codec));
                else if (give(o,supply,out)==Success) return Success;
            }
    } else if (!flags->company && !open->name) {
        if (is_bank(flags->codec)) {
            if (flags->localised)
                if (const auto asked=lines.bank(open->number)) return bank(o,open,out,*asked);
        } else {
            if (const auto supply=lines.recording(open->number)) return give(o,supply,out);
            if (flags->localised)
                if (const int language=lines.language(open->number);language>=0)
                    if (in(o,language,open,out)==Success) return Success;
        }
    }
    const int result=find(o,open,out);
    if (result!=NotFound || !flags->localised || (!flags->company && is_bank(flags->codec))) return result;
    // A bank in another language refers to recordings that only that
    // language has. The number belongs to nothing else.
    for (const int language:lines.languages()) if (in(o,language,open,out)==Success) return Success;
    return result;
}
int Device::found(Object *o,Open *open,File **out) {
    auto &d=*here.load(std::memory_order_acquire);
    int result=NotFound;
    try {result=d.look(o,open,out);}
    catch (...) {
        d.failed.fetch_add(1,std::memory_order_relaxed);
        if (out) *out=nullptr;
        result=d.find(o,open,out);
    }
    return result;
}
// Of the file, or only this reading of it.
void Device::forget(const File *file,const Scan *scan) {
    if (!reading.load(std::memory_order_acquire)) return;
    std::lock_guard lock(guard);
    const auto it=scans.find(file);
    if (it==scans.end() || (scan && it->second.get()!=scan)) return;
    scans.erase(it);
    reading.store(scans.size(),std::memory_order_release);
}
int Device::closed(void *o,File *file) {
    auto &d=*here.load(std::memory_order_acquire);
    d.forget(file,nullptr);
    return d.close(o,file);
}
void Device::watch(const Item &item) {
    std::shared_ptr<Scan> scan;
    {
        std::lock_guard lock(guard);
        const auto it=scans.find(item.file);
        if (it==scans.end()) return;
        scan=it->second;
    }
    auto &t=*item.transfer;
    if (!t.done) return;
    auto *pending=new Pending{t.done,t.cookie,item.file,std::move(scan)};
    t.cookie=pending;
    t.done=&finished;
}
void Device::started(void *o,uint32_t n,Item *items) {
    auto &d=*here.load(std::memory_order_acquire);
    if (d.reading.load(std::memory_order_acquire))
        for (uint32_t i=0;i<n;++i) try {d.watch(items[i]);} catch (...) {d.failed.fetch_add(1,std::memory_order_relaxed);}
    d.read(o,n,items);
}
// The device took the piece apart by now. The engine sees it after this.
void Device::finished(Transfer *t,int result) {
    const std::unique_ptr<Pending> pending(static_cast<Pending *>(t->cookie));
    t->cookie=pending->cookie;
    t->done=pending->done;
    auto &d=*here.load(std::memory_order_acquire);
    auto &scan=*pending->scan;
    auto &bank=scan.bank;
    if (result==Success && t->data && t->position>=scan.start && t->position-scan.start<scan.size) try {
        const auto at=t->position-scan.start;
        const auto size=size_t(std::min<uint64_t>(t->size,scan.size-at));
        bank.feed(at,static_cast<uint8_t *>(t->data),size);
        if (bank.done() || bank.broken() || at+size==scan.size) {
            if (scan.custom && !bank.changed)
                d.lines.refuse(scan.custom,scan.line+(bank.broken()?": the sound bank of the line is unreadable":": the line has no recording"));
            if (bank.broken()) d.failed.fetch_add(1,std::memory_order_relaxed);
            d.forget(pending->file,&scan);
        }
    } catch (...) {d.failed.fetch_add(1,std::memory_order_relaxed);}
    t->done(t,result);
}
}
