#pragma once
#include "efmi/binary_file.h"
#include <string>
#include <string_view>

namespace ef::script {
// INIs and the shared settings file contain many short lines. A view is
// valid until next(), and only a line spanning input blocks needs a copy.
// Joined entries already own immutable text, including their part breaks.
class TextLines {
    BinaryFile file;
    char block[16384];
    std::string_view bytes;
    std::string carry;
    bool done{},error{};
public:
    explicit TextLines(const std::filesystem::path &path,const std::string *joined=nullptr) {
        if (joined) {bytes=*joined;done=true;}
        else {
            file=open_binary(path);
            error=done=!file;
        }
    }
    bool next(std::string_view &line) {
        carry.clear();
        for (;;) {
            const auto end=bytes.find('\n');
            if (end!=bytes.npos || done) {
                if (bytes.empty() && carry.empty()) return false;
                line=bytes.substr(0,end);
                bytes.remove_prefix(line.size()+(end!=bytes.npos));
                if (!carry.empty()) {carry.append(line);line=carry;}
                if (line.ends_with('\r')) line.remove_suffix(1);
                return true;
            }
            carry.append(bytes);
            const auto count=std::fread(block,1,sizeof(block),file.get());
            bytes={block,count};
            // Retain Windows text-mode EOF behaviour, including at a block boundary.
            if (const auto eof=bytes.find('\x1a');eof!=bytes.npos) {
                bytes=bytes.substr(0,eof);
                done=true;
            }
            error=std::ferror(file.get())!=0;
            done|=error || count<sizeof(block);
        }
    }
    bool complete() const {return done && !error && bytes.empty();}
};
} // namespace ef::script
