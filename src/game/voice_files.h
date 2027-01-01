#pragma once
#include "voice_bank.h"
#include "voice_lines.h"
#include <windows.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

// The file device that the game gives to Wwise 2023.1. It finds files by
// number, or recordings by name, in the packages of every language that is
// open, and takes them apart while it reads. This steps in where a file is
// looked up, so the game's own device reads everything and the engine
// handles each version like any other.
namespace ef::voices::device {
// The parts of the engine's structures that matter here.
#pragma pack(push,4)
struct Flags {
    uint32_t company{},codec{},extra{},unused{};
    void *data{};
    uint8_t localised{},automatic{};
};
struct File {
    int64_t size{};
    uint64_t block{};       // where it starts, in blocks
    HANDLE handle{};
    uint32_t device{};
    uint32_t pad{},offset{},number{};
    uint8_t packed{};       // taken apart after reading
    uint8_t pad2[7]{};
    void *package{};
    uint32_t blockSize{};
};
struct Open {
    const wchar_t *name{};
    uint32_t number{};
    Flags *flags{};
    uint32_t mode{};        // 0 to read
    void (*done)(Open *,int){};
    void *cookie{};
    File *file{};
};
struct Transfer {
    uint64_t position{};
    uint32_t size{},requested{};
    void *data{};
    void (*done)(Transfer *,int){};
    void *cookie{},*user{};
};
struct Item {File *file{};uint64_t heuristics{};Transfer *transfer{};};
#pragma pack(pop)
static_assert(offsetof(Flags,localised)==0x18 && offsetof(Open,flags)==0xc && offsetof(Open,mode)==0x14 && offsetof(Open,done)==0x18 &&
    offsetof(Open,file)==0x28 && offsetof(File,handle)==0x10 && offsetof(File,device)==0x18 && offsetof(File,packed)==0x28 &&
    offsetof(File,package)==0x30 && offsetof(File,blockSize)==0x38 && offsetof(Transfer,data)==0x10 && offsetof(Transfer,done)==0x18 &&
    sizeof(Transfer)==0x30 && sizeof(Item)==0x18);
enum Result : int {Success=1,NotFound=0x42};
struct Name {wchar_t text[64];uint16_t id;};
static_assert(sizeof(Name)==0x82);
// The device itself: two tables of functions, and the languages of all
// packages with the one that localised files are looked up in.
struct Object {
    void **files,**hook;
    std::byte base[0x20];
    uint32_t device;        // its number in the engine
    std::byte more[0x3c];
    CRITICAL_SECTION lock;  // held while a file is looked up
    std::byte packages[0x48];
    Name *names;
    uint32_t count;
    uint16_t current;
};
static_assert(offsetof(Object,device)==0x30 && offsetof(Object,lock)==0x70 && offsetof(Object,names)==0xe0 && offsetof(Object,current)==0xec);
enum Slot : unsigned {Create=2,Find=7,FileSlots=8,Close=1,Read=6,HookSlots=10};
using CreateFile_=File *(*)(Object *,const File *);
using FindFile=int (*)(Object *,Open *,File **);
using CloseFile_=int (*)(void *,File *);
using ReadFiles=void (*)(void *,uint32_t,Item *);

// Finds the device through the import that loads a package into it. Empty if
// the engine is not the one this was written for; `missing` tells why.
Object *locate(const void *import,std::string &missing);

class Device {
public:
    explicit Device(Lines &l):lines(l) {}
    // Steps in. Main thread, while the device exists. `names` are the
    // folders of the languages, of which `current` is in use.
    bool attach(Object *object,const std::array<std::string,LanguageCount> &names,int current,std::string &missing);
    // Whether the engine has a bank for an event, in the language in use.
    bool contains(uint32_t event);
    // Lets go of recordings that were prepared and never asked for.
    void tidy();
    bool attached() const {return object.load(std::memory_order_acquire)!=nullptr;}
    uint64_t failures() const {return failed.load(std::memory_order_relaxed);}
private:
    struct Scan {
        BankReader bank;
        uint64_t start{},size{};
        uint32_t custom{};
        std::string line;       // and its package, for the log
    };
    struct Pending {
        void (*done)(Transfer *,int);
        void *cookie;
        const File *file;
        std::shared_ptr<Scan> scan;
    };
    Lines &lines;
    std::atomic<Object *> object{};
    std::array<std::wstring,LanguageCount> folders;
    std::array<void *,16> files{},hook{}; // with the functions below
    CreateFile_ create{};
    FindFile find{};
    CloseFile_ close{};
    ReadFiles read{};
    std::mutex guard;
    std::unordered_map<const File *,std::shared_ptr<Scan>> scans;
    std::atomic<size_t> reading{};
    std::unordered_map<uint32_t,HANDLE> ready; // recordings that are next
    std::atomic<uint64_t> failed{};

    uint16_t id(const Object *o,int language) const;
    int in(Object *o,int language,Open *open,File **out);
    int give(Object *o,const Supply &supply,File **out);
    HANDLE unpack(const Supply &supply);
    int bank(Object *o,Open *open,File **out,Reading asked);
    int look(Object *o,Open *open,File **out);
    void watch(const Item &item);
    void forget(const File *file,const Scan *scan);
    static int found(Object *o,Open *open,File **out);
    static int closed(void *o,File *file);
    static void started(void *o,uint32_t n,Item *items);
    static void finished(Transfer *transfer,int result);
    static std::atomic<Device *> here;
};
}
