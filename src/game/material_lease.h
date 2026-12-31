#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// Engine-free part of the engine materials: which values one private copy
// of a material holds, and what it goes back to.
namespace ef::materials {
using Value=std::array<float,4>;
// One property that some rule wants, by its index in the module's table.
struct Want {size_t key;Value value;};

class Lease {
    struct Held {
        size_t key;
        Value original,written;
        bool wentOff,wanted;
    };
    std::vector<Held> held;
public:
    bool empty() const {return held.empty();}
    size_t size() const {return held.size();}
    // Brings the material to the wanted values. Of two wishes for one
    // property the first counts. read(key,value) returns false for a
    // property the material does not have. write(key,value) stores one.
    // `pass` tells the keys whose state cannot be read: they go back to on
    // if they were ever switched off here, else to off.
    template<class Read,class Write,class Pass>
    void apply(const std::vector<Want> &wants,Read read,Write write,Pass pass) {
        for (auto &h:held) h.wanted=false;
        for (const auto &want:wants) {
            auto h=std::find_if(held.begin(),held.end(),[&](const auto &x){return x.key==want.key;});
            if (h!=held.end() && h->wanted) continue;
            const bool off=!want.value[0];
            if (h==held.end()) {
                Value original{};
                if (pass(want.key)) original[0]=off;
                else if (!read(want.key,original)) continue;
                held.push_back({want.key,original,original,off,true});
                h=held.end()-1;
                if (!pass(want.key) && original==want.value) continue;
            } else {
                h->wanted=true;
                h->wentOff|=off;
                if (h->written==want.value) continue;
            }
            write(want.key,want.value);
            h->written=want.value;
        }
        std::erase_if(held,[&](const Held &h) {
            if (h.wanted) return false;
            auto original=h.original;
            if (pass(h.key)) original[0]=h.wentOff;
            if (original!=h.written) write(h.key,original);
            return true;
        });
    }
};
}
