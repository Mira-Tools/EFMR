#include "regex.h"
#include <algorithm>
#include <bitset>
#include <memory>
#include <vector>
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

namespace ef {
namespace {
constexpr size_t capacity=128;
using Regex=std::unique_ptr<pcre2_code,decltype(&pcre2_code_free)>;
struct Expression { std::string pattern; Regex re; };

// Pipeline variants frequently have identical declarations. A result is
// valid only for the exact expression and complete header, independent of
// which module, material or draw supplied it. Never retain assembly bodies.
struct Header {
    std::string text;
    std::bitset<capacity> known,hits;
};
struct Declarations {
    std::vector<Header> headers;
    size_t next{},last{};
    Header *lookup(const std::string &text) {
        if (text.size()>2048 || !(text.starts_with("vs_5_0\n") || text.starts_with("ps_5_0\n"))) return nullptr;
        if (!headers.empty() && headers[last].text==text) return &headers[last];
        for (size_t i=0;i<headers.size();++i) if (headers[i].text==text) {
            last=i;
            return &headers[i];
        }
        if (headers.size()<32) {
            headers.emplace_back();
            last=headers.size()-1;
        } else last=next++%headers.size();
        auto &entry=headers[last];
        entry.text=text;
        entry.known.reset();
        return &entry;
    }
};
}

bool apply_pattern(std::string &text,const std::string &pattern,const std::string &replacement) {
    if (pattern.empty()) return true;
    using MatchContext=std::unique_ptr<pcre2_match_context,decltype(&pcre2_match_context_free)>;
    // Small sets of long rules are cheaper to compare directly than to
    // hash on every call. Clear declaration bits before reusing their IDs.
    static thread_local std::vector<Expression> expressions;
    static thread_local Declarations declarations;
    auto found=std::find_if(expressions.begin(),expressions.end(),[&](const auto &e){return e.pattern==pattern;});
    if (found==expressions.end()) {
        if (expressions.size()>=capacity) {
            expressions.clear();
            declarations={};
        }
        int error=0;
        PCRE2_SIZE pos=0;
        const auto normalized="(*LF)"+pattern;
        Regex compiled(pcre2_compile(reinterpret_cast<PCRE2_SPTR>(normalized.data()),normalized.size(),
            PCRE2_MULTILINE,&error,&pos,nullptr),pcre2_code_free);
        expressions.push_back({pattern,std::move(compiled)});
        found=expressions.end()-1;
    }
    const auto &re=found->re;
    if (!re) return false;
    const auto id=size_t(found-expressions.begin());
    auto *cached=replacement.empty()?declarations.lookup(text):nullptr;
    if (cached && cached->known[id]) return cached->hits[id];
    MatchContext ctx(pcre2_match_context_create(nullptr),pcre2_match_context_free);
    if (!ctx) return false;
    pcre2_set_match_limit(ctx.get(),1000000);
    pcre2_set_depth_limit(ctx.get(),30000);
    if (replacement.empty()) {
        // A pattern without a replacement is a predicate. A zero return
        // means the captures did not fit, but the match still succeeded.
        std::unique_ptr<pcre2_match_data,decltype(&pcre2_match_data_free)> match(
            pcre2_match_data_create(1,nullptr),pcre2_match_data_free);
        if (!match) return false;
        const auto result=pcre2_match(re.get(),reinterpret_cast<PCRE2_SPTR>(text.data()),
            text.size(),0,0,match.get(),ctx.get());
        if (cached && (result>=0 || result==PCRE2_ERROR_NOMATCH)) {
            cached->known[id]=true;
            cached->hits[id]=result>=0;
        }
        return result>=0;
    }
    auto flags=PCRE2_SUBSTITUTE_EXTENDED|PCRE2_SUBSTITUTE_UNSET_EMPTY;
    std::string output(text.size()+3*replacement.size()+4096,'\0');
    size_t length=output.size();
    auto n=pcre2_substitute(re.get(),reinterpret_cast<PCRE2_SPTR>(text.data()),text.size(),0,flags,nullptr,ctx.get(),
        reinterpret_cast<PCRE2_SPTR>(replacement.data()),replacement.size(),reinterpret_cast<PCRE2_UCHAR *>(output.data()),&length);
    if (n<=0) return false;
    output.resize(length);text=std::move(output);
    return true;
}
} // namespace ef
