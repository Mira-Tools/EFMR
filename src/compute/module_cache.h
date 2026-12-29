#pragma once
#include "efmi/rules.h"
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

namespace ef {
// Cache only validated, normalized compute programs. The driver owns an
// independent pipeline cache. Entries are derived from expanded source.
class ComputeModules {
    std::filesystem::path folder;
    std::atomic_uint64_t hits{};
    std::mutex writer;
    uint64_t used{},capacity{};
public:
    void open(const std::filesystem::path &base,uint64_t budget=256ull<<20) noexcept;
    std::vector<u32> compile(std::string_view source,std::string &error);
    uint64_t take_hits() {return hits.exchange(0);}
};
}
