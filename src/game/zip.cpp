#include "zip.h"
#include "efmi/binary_file.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <unordered_map>

namespace ef::zip {
namespace {
constexpr uint32_t endMark=0x06054b50,centralMark=0x02014b50,localMark=0x04034b50;
constexpr size_t maxDirectory=size_t(16)<<20,maxName=240;

template<class T> T get(const uint8_t *p) {T v;std::memcpy(&v,p,sizeof v);return v;}
bool seek(std::FILE *file,uint64_t at) {return !_fseeki64(file,int64_t(at),SEEK_SET);}
bool pull(std::FILE *file,uint64_t at,std::vector<uint8_t> &out) {
    return seek(file,at) && std::fread(out.data(),1,out.size(),file)==out.size();
}

// Takes bits from the low end of each byte, as deflate packs them.
struct Bits {
    const uint8_t *at,*end;
    uint64_t held{};
    unsigned count{};
    unsigned missing{}; // zeros handed out after the end
    void fill() {
        while (count<=56) {
            if (at<end) held|=uint64_t(*at++)<<count;
            else missing+=8;
            count+=8;
        }
    }
    uint32_t peek(unsigned n) {
        if (count<n) fill();
        return uint32_t(held&((uint64_t(1)<<n)-1));
    }
    void drop(unsigned n) {held>>=n;count-=n;}
    uint32_t take(unsigned n) {const auto v=peek(n);drop(n);return v;}
    // Whether more was taken than there is.
    bool overrun() const {return missing>count;}
};
// One lookup for each code. An entry is the symbol and the length of its code.
struct Codes {
    std::vector<uint16_t> table;
    unsigned bits{};
    // False for lengths that are no prefix code. A lone code may be short.
    bool build(const uint8_t *lengths,size_t n) {
        std::array<uint16_t,16> counts{},next{};
        for (size_t i=0;i<n;++i) ++counts[lengths[i]];
        counts[0]=0;
        bits=15;
        while (bits && !counts[bits]) --bits;
        if (!bits) {table.assign(1,0);return true;}
        unsigned left=1,used=0;
        uint16_t code=0;
        for (unsigned l=1;l<=bits;++l) {
            left<<=1;
            if (counts[l]>left) return false;
            left-=counts[l];
            used+=counts[l];
            code=uint16_t((code+counts[l-1])<<1);
            next[l]=code;
        }
        if (left && used!=1) return false;
        table.assign(size_t(1)<<bits,0);
        for (size_t s=0;s<n;++s) {
            const unsigned l=lengths[s];
            if (!l) continue;
            unsigned reversed=0;
            for (unsigned i=0,c=next[l]++;i<l;++i,c>>=1) reversed=reversed<<1|(c&1);
            for (size_t i=reversed;i<table.size();i+=size_t(1)<<l) table[i]=uint16_t(s<<4|l);
        }
        return true;
    }
    int decode(Bits &in) const {
        const auto e=table[in.peek(bits)];
        if (!(e&15)) return -1;
        in.drop(e&15);
        return e>>4;
    }
};
constexpr std::array<uint16_t,29> lengthBase{3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
constexpr std::array<uint8_t,29> lengthExtra{0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
constexpr std::array<uint16_t,30> distanceBase{1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};

bool code_lengths(Bits &in,Codes &literals,Codes &distances) {
    constexpr std::array<uint8_t,19> order{16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    const size_t lits=in.take(5)+257,dists=in.take(5)+1,meta=in.take(4)+4;
    if (lits>286 || dists>30) return false;
    std::array<uint8_t,19> small{};
    for (size_t i=0;i<meta;++i) small[order[i]]=uint8_t(in.take(3));
    Codes codes;
    if (!codes.build(small.data(),small.size())) return false;
    std::array<uint8_t,316> lengths{};
    for (size_t i=0;i<lits+dists;) {
        const int s=codes.decode(in);
        if (s<0 || in.overrun()) return false;
        if (s<16) {lengths[i++]=uint8_t(s);continue;}
        if (s==16 && !i) return false;
        const uint8_t value=s==16?lengths[i-1]:0;
        size_t n=s==16?3+in.take(2):s==17?3+in.take(3):11+in.take(7);
        if (i+n>lits+dists) return false;
        while (n--) lengths[i++]=value;
    }
    return lengths[256] && literals.build(lengths.data(),lits) && distances.build(lengths.data()+lits,dists);
}
}

uint32_t crc32(const uint8_t *data,size_t size) {
    static const auto table=[] {
        std::array<uint32_t,256> t{};
        for (uint32_t i=0;i<256;++i) {
            uint32_t v=i;
            for (int k=0;k<8;++k) v=v&1?v>>1^0xedb88320u:v>>1;
            t[i]=v;
        }
        return t;
    }();
    uint32_t v=~0u;
    for (size_t i=0;i<size;++i) v=table[(v^data[i])&255]^v>>8;
    return ~v;
}

bool inflate(const uint8_t *data,size_t size,std::vector<uint8_t> &out,bool partial) {
    Bits in{data,data+size};
    size_t at=0;
    const size_t full=out.size();
    for (bool last=false;!last;) {
        last=in.take(1);
        const auto kind=in.take(2);
        if (in.overrun() || kind==3) return false;
        if (!kind) {
            in.drop(in.count&7);
            const auto n=in.take(16),inverse=in.take(16);
            if ((n^inverse)!=0xffff || in.overrun()) return false;
            for (uint32_t i=0;i<n;++i) {
                if (at==full) return partial;
                out[at++]=uint8_t(in.take(8));
            }
            if (in.overrun()) return false;
            continue;
        }
        Codes literals,distances;
        if (kind==2) {
            if (!code_lengths(in,literals,distances)) return false;
        } else {
            std::array<uint8_t,288> fixed{};
            for (size_t i=0;i<288;++i) fixed[i]=i<144?8:i<256?9:i<280?7:8;
            std::array<uint8_t,32> even{};
            even.fill(5);
            if (!literals.build(fixed.data(),288) || !distances.build(even.data(),32)) return false;
        }
        for (;;) {
            const int s=literals.decode(in);
            if (s<0 || in.overrun()) return false;
            if (s==256) break;
            if (s<256) {
                if (at==full) return partial;
                out[at++]=uint8_t(s);
                continue;
            }
            if (s>285) return false;
            size_t n=lengthBase[size_t(s)-257]+in.take(lengthExtra[size_t(s)-257]);
            const int d=distances.decode(in);
            if (d<0 || d>29) return false;
            const size_t back=distanceBase[size_t(d)]+in.take(d<4?0:unsigned(d)/2-1);
            if (back>at || in.overrun()) return false;
            if (n>full-at) {
                if (!partial) return false;
                n=full-at;
            }
            for (;n;--n,++at) out[at]=out[at-back];
            if (partial && at==full) return true;
        }
    }
    if (at==full) return true;
    if (!partial) return false;
    out.resize(at);
    return true;
}

bool plain_path(std::string_view name) {
    if (name.empty() || name.size()>maxName) return false;
    for (size_t start=0;;) {
        const auto end=name.find('/',start);
        const auto part=name.substr(start,end==name.npos?end:end-start);
        if (part.empty() || part=="." || part=="..") return false;
        for (unsigned char c:part) if (c<0x20 || c==0x7f || c=='\\' || c==':') return false;
        if (end==name.npos) return true;
        start=end+1;
    }
}
const Entry *Archive::find(std::string_view name) const {
    const auto it=std::find_if(entries.begin(),entries.end(),[&](const Entry &e) {return e.name==name;});
    return it==entries.end()?nullptr:&*it;
}

Archive read(const std::filesystem::path &path) {
    Archive out;
    const auto bad=[&](const char *why) {out.entries.clear();out.error=why;return out;};
    const auto file=open_binary(path);
    if (!file) return bad("cannot be opened");
    if (_fseeki64(file.get(),0,SEEK_END)) return bad("cannot be read");
    const auto length=uint64_t(_ftelli64(file.get()));
    if (length>maxArchive) return bad("larger than 2 GiB");
    if (length<22) return bad("no ZIP archive");
    std::vector<uint8_t> tail(size_t(std::min<uint64_t>(length,22+65535)));
    if (!pull(file.get(),length-tail.size(),tail)) return bad("cannot be read");
    size_t end=tail.size()-22;
    // The record ends with a comment of any length, which runs to the end.
    while (get<uint32_t>(&tail[end])!=endMark || end+22+get<uint16_t>(&tail[end+20])!=tail.size())
        if (!end--) return bad("no ZIP archive");
    const auto *e=&tail[end];
    const auto count=get<uint16_t>(e+10);
    const auto size=get<uint32_t>(e+12),offset=get<uint32_t>(e+16);
    if (get<uint16_t>(e+4) || get<uint16_t>(e+6) || get<uint16_t>(e+8)!=count) return bad("split into several files");
    if (count==0xffff || size==~0u || offset==~0u) return bad("ZIP64 is not supported");
    if (count>maxEntries || size>maxDirectory) return bad("too many files");
    if (uint64_t(offset)+size>length-tail.size()+end) return bad("damaged directory");
    std::vector<uint8_t> directory(size);
    if (!pull(file.get(),offset,directory)) return bad("damaged directory");
    std::unordered_map<std::string,size_t> seen;
    size_t at=0;
    for (unsigned i=0;i<count;++i) {
        if (directory.size()-at<46 || get<uint32_t>(&directory[at])!=centralMark) return bad("damaged directory");
        const auto *c=&directory[at];
        const size_t name=get<uint16_t>(c+28),whole=46+name+get<uint16_t>(c+30)+get<uint16_t>(c+32);
        if (directory.size()-at<whole) return bad("damaged directory");
        at+=whole;
        Entry entry;
        entry.name.assign(reinterpret_cast<const char *>(c+46),name);
        if (entry.name.ends_with('/')) continue;
        entry.method=get<uint16_t>(c+10);
        entry.crc=get<uint32_t>(c+16);
        entry.packed=get<uint32_t>(c+20);
        entry.size=get<uint32_t>(c+24);
        entry.header=get<uint32_t>(c+42);
        const auto flags=get<uint16_t>(c+8);
        const auto attributes=get<uint32_t>(c+38);
        // Unix keeps the kind of a file in the upper half. Links are refused.
        const auto kind=attributes>>16&0xf000;
        const bool link=(kind && kind!=0x8000) || (!kind && (attributes&0x400));
        entry.usable=!(flags&1) && (entry.method==0 || entry.method==8) && !link && plain_path(entry.name) &&
            entry.packed!=~0u && entry.size!=~0u && entry.header+30+name+uint64_t(entry.packed)<=offset;
        auto folded=entry.name;
        for (auto &ch:folded) if (ch>='A' && ch<='Z') ch+=32;
        // Of two files with one name nobody can tell which is meant.
        const auto [it,fresh]=seen.emplace(std::move(folded),out.entries.size());
        if (!fresh) entry.usable=out.entries[it->second].usable=false;
        out.entries.push_back(std::move(entry));
    }
    return out;
}

bool extract(const std::filesystem::path &path,const Entry &entry,std::vector<uint8_t> &out,size_t head) {
    if (!entry.usable) return false;
    const auto file=open_binary(path);
    std::vector<uint8_t> local(30);
    if (!file || !pull(file.get(),entry.header,local) || get<uint32_t>(&local[0])!=localMark ||
        get<uint16_t>(&local[8])!=entry.method) return false;
    const uint64_t data=entry.header+30+get<uint16_t>(&local[26])+get<uint16_t>(&local[28]);
    const size_t wanted=head?std::min<size_t>(head,entry.size):entry.size;
    if (!entry.method) {
        if (entry.packed!=entry.size) return false;
        out.resize(wanted);
        if (!pull(file.get(),data,out)) return false;
    } else {
        // The tables in front of the first symbols take some hundred bytes.
        std::vector<uint8_t> packed(head?std::min<size_t>(entry.packed,head+1024):entry.packed);
        out.resize(wanted);
        if (!pull(file.get(),data,packed) || !inflate(packed.data(),packed.size(),out,head!=0)) return false;
        if (out.size()!=wanted) return false;
    }
    return head || crc32(out.data(),out.size())==entry.crc;
}
}
