#pragma once
#include "ink_parts.h"
#include "live_scene.h"
#include <array>

namespace ef::ink {
using live::Call;
using live::Object;
using live::Weak;

// Beyond.Resource.StringPathHash and FAssetProxyHandle, value types of 8
// and 20 bytes. The second comes back through a hidden pointer, as for the
// same C++ struct.
struct Hash {int64_t value;};
struct AssetHandle {
    int32_t handleObject,assetProxy,assetObject;
    uint8_t handleType,logChannel;
    int32_t mainVersion;
};
static_assert(sizeof(Hash)==8 && sizeof(AssetHandle)==20);

// The administrators of menus and display scenes. Their instances get the
// materials of the ink world model, part by part, right before the game
// collects them for its effects. The prefab itself is never changed, and
// every array that was replaced is kept for the way back.
// Main thread only, except for the binding and the counters.
struct Interface {
    live::Access scene;
    live::Renderers renderers;
    live::Displays displays;
    live::Helpers helpers;
    Object objectType{};
    Call<AssetHandle(Hash,Object,uint8_t)> load;
    Call<Object(AssetHandle *)> get;
    Call<bool(AssetHandle *)> done,error;
    Call<void(AssetHandle *)> dispose;
    Call<Object(Object)> transform;
    Weak (*keep)(Object,bool){};
    engine::Notes *notes{};

    // One world prefab as the source of materials.
    struct Donor {
        enum State { None, Loading, Ready, Failed } state=None;
        AssetHandle handle{};
        uint64_t since{};
        std::vector<Source> sources;
        // Strong handles of the material arrays, one per source.
        std::vector<Weak> materials;
    };
    struct Dressed {
        Weak renderer{};
        Object seen{};
        // Strong handles of the arrays before and now.
        Weak original{},worn{};
    };
    std::array<Donor,2> donors;
    std::vector<Dressed> dressed;
    // Displays that were collected anew for the current setting.
    std::vector<Weak> settled;
    bool wanted{};
    uint64_t nextScan{};
    std::atomic<unsigned> worn{};
    std::atomic<uint64_t> replaced{},failures{};

    bool bind(live::Binder &b,models::Listener awake,models::Listener collect);
    // `has` tells whether the game has the prefab of a target.
    using Has=bool (*)(size_t target);
    void tick(bool on,uint64_t now,Has has);
    // A display that was just created.
    void awake(Object display);
    // Before a helper collects its renderers.
    void collecting(Object helper);
    // After a reload: failed loads are tried once more.
    void retry();
private:
    std::optional<size_t> administrator(Object display) const;
    void fetch(size_t who,uint64_t now,Has has);
    bool read(Donor &d,Object prefab);
    void release(Donor &d,Donor::State next);
    void apply(Object root,size_t who);
    void undress(Dressed &d);
    bool same(Object a,Object b) const;
};
}
