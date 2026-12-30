#pragma once
#include "efmi/rules.h"
#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vulkan/vulkan.h>

namespace ef {
// Cache validated SPIR-V before any game-specific graphics link. The
// driver's pipeline cache remains independent of this compiler cache.
class ShaderModules {
    using Digest=std::array<unsigned char,32>;
    std::filesystem::path folder;
    std::atomic_uint64_t hits{},compiled{};
    std::mutex writer;
    uint64_t used{},capacity{};
    bool graphics{};
    size_t stagedBytes{};
    std::map<Digest,std::vector<u32>> staged;
    void save(const std::filesystem::path &file,const Digest &key,const std::vector<u32> &words) noexcept;
public:
    enum class Group {Compute,Graphics};
    void open(const std::filesystem::path &base,uint64_t budget=256ull<<20,Group group=Group::Compute) noexcept;
    std::vector<u32> compile(std::string_view source,std::string &error,
                             VkShaderStageFlagBits stage=VK_SHADER_STAGE_COMPUTE_BIT,bool invertY=false);
    // Graphics compiles happen during a draw. Publish them on the driver's
    // existing checkpoint worker, or after joining it at device shutdown.
    bool pending();
    void flush() noexcept;
    uint64_t take_hits() {return hits.exchange(0);}
    uint64_t take_compiled() {return compiled.exchange(0);}
};
}
