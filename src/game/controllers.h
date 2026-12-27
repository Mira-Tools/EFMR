#pragma once
#include <iosfwd>

namespace ef {
struct NativeOptions;
namespace controllers {
void start(const NativeOptions &options,std::ostream &log);
void connect();
void report(std::ostream &log);
}
}
