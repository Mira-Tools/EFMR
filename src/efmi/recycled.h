#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <memory>
#include <new>

namespace ef {
// Packets, binding lists and resource descriptions live for one draw or a few
// frames and come in the same sizes each time. Keep their blocks on the thread
// that frees them. The process heap is shared with the game and the driver.
namespace recycled {
constexpr size_t step=64,smallest=1024,largest=64u<<10;
constexpr size_t classes=smallest/step+std::bit_width(largest/smallest)-1;
constexpr size_t index(size_t bytes) {
    return bytes<=smallest?(std::max<size_t>(bytes,1)-1)/step:
        smallest/step+std::bit_width((bytes-1)/smallest)-1;
}
constexpr size_t capacity(size_t index) {
    return index<smallest/step?(index+1)*step:smallest<<(index-smallest/step+1);
}
struct Cache {
    struct Node {Node *next;};
    struct List {Node *head;size_t count;};
    static constexpr size_t budget=128u<<10;
    std::array<List,classes> lists{};
    bool closed{};
    ~Cache() {
        closed=true;
        for (auto &list:lists) while (auto *node=list.head) {
            list.head=node->next;
            ::operator delete(node);
        }
    }
};
inline thread_local Cache cache;

inline void *take(size_t bytes) {
    if (bytes>largest) return ::operator new(bytes);
    const auto i=index(bytes);
    auto &list=cache.lists[i];
    if (auto *node=list.head) {
        list.head=node->next;
        --list.count;
        return node;
    }
    return ::operator new(capacity(i));
}
inline void give(void *p,size_t bytes) noexcept {
    if (bytes<=largest) {
        const auto i=index(bytes);
        auto &held=cache;
        auto &list=held.lists[i];
        if (!held.closed && list.count<std::max<size_t>(2,Cache::budget/capacity(i))) {
            list.head=new(p) Cache::Node{list.head};
            ++list.count;
            return;
        }
    }
    ::operator delete(p);
}
static_assert(index(1)==0 && index(64)==0 && index(65)==1 && index(1024)==15 && index(1025)==16 &&
              index(2048)==16 && index(2049)==17 && index(largest)==classes-1);
static_assert(capacity(15)==1024 && capacity(16)==2048 && capacity(classes-1)==largest);
}

template<class T>
struct Recycled {
    using value_type=T;
    static_assert(alignof(T)<=__STDCPP_DEFAULT_NEW_ALIGNMENT__);
    Recycled()=default;
    template<class U> Recycled(const Recycled<U> &) noexcept {}
    T *allocate(size_t n) {return static_cast<T *>(recycled::take(n*sizeof(T)));}
    void deallocate(T *p,size_t n) noexcept {recycled::give(p,n*sizeof(T));}
    template<class U> bool operator==(const Recycled<U> &) const noexcept {return true;}
};
} // namespace ef
