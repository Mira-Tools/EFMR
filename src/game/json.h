#pragma once
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A JSON document from a file that other people made.
namespace ef::json {
struct Value {
    enum Type : uint8_t {Null,Boolean,Number,String,Array,Object} type{};
    bool boolean{};
    double number{};
    std::string text;
    std::vector<Value> items;       // of an array, or the values of an object
    std::vector<std::string> names; // of an object
    const Value *get(std::string_view name) const {
        for (size_t i=0;i<names.size();++i) if (names[i]==name) return &items[i];
        return nullptr;
    }
    // Empty unless it is a string.
    std::string_view string(std::string_view name) const {
        const auto *v=get(name);
        return v && v->type==String?std::string_view(v->text):std::string_view{};
    }
};
namespace detail {
inline constexpr size_t maxNames=256; // of one object, each of which is there once
struct Reader {
    std::string_view in;
    size_t at{};
    void space() {while (at<in.size() && (in[at]==' ' || in[at]=='\t' || in[at]=='\n' || in[at]=='\r')) ++at;}
    bool take(char c) {
        if (at>=in.size() || in[at]!=c) return false;
        ++at;
        return true;
    }
    bool word(std::string_view w) {
        if (in.substr(at,w.size())!=w) return false;
        at+=w.size();
        return true;
    }
    bool unit(unsigned &out) {
        if (in.size()-at<4) return false;
        const auto r=std::from_chars(in.data()+at,in.data()+at+4,out,16);
        if (r.ec!=std::errc{} || r.ptr!=in.data()+at+4) return false;
        at+=4;
        return true;
    }
    bool string(std::string &out) {
        if (!take('"')) return false;
        while (at<in.size()) {
            const char c=in[at++];
            if (c=='"') return true;
            if (static_cast<unsigned char>(c)<0x20) return false;
            if (c!='\\') {out+=c;continue;}
            if (at>=in.size()) return false;
            constexpr std::string_view from="\"\\/bfnrt",to="\"\\/\b\f\n\r\t";
            const char e=in[at++];
            if (const auto i=from.find(e);i!=from.npos) {out+=to[i];continue;}
            unsigned code{},low{};
            if (e!='u' || !unit(code)) return false;
            if (code>=0xd800 && code<0xdc00) {
                if (!word("\\u") || !unit(low) || low<0xdc00 || low>0xdfff) return false;
                code=0x10000+((code-0xd800)<<10)+(low-0xdc00);
            } else if (code>=0xdc00 && code<0xe000) return false;
            if (code<0x80) out+=char(code);
            else {
                const unsigned n=code<0x800?1:code<0x10000?2:3;
                constexpr unsigned char lead[]={0,0xc0,0xe0,0xf0};
                out+=char(lead[n]|code>>6*n);
                for (unsigned k=n;k--;) out+=char(0x80|(code>>6*k&0x3f));
            }
        }
        return false;
    }
    bool number(double &out) {
        size_t i=at;
        const auto digit=[&](size_t k) {return k<in.size() && in[k]>='0' && in[k]<='9';};
        if (i<in.size() && in[i]=='-') ++i;
        if (!digit(i) || (in[i]=='0' && digit(i+1))) return false;
        const auto r=std::from_chars(in.data()+at,in.data()+in.size(),out);
        if (r.ec!=std::errc{} || !std::isfinite(out) || r.ptr[-1]=='.') return false;
        at=size_t(r.ptr-in.data());
        return true;
    }
    bool value(Value &out,unsigned depth) {
        if (depth>16) return false;
        space();
        if (at>=in.size()) return false;
        const char c=in[at];
        if (c=='{' || c=='[') {
            const bool object=c=='{';
            ++at;
            out.type=object?Value::Object:Value::Array;
            space();
            if (take(object?'}':']')) return true;
            do {
                if (object) {
                    std::string name;
                    space();
                    if (out.names.size()==maxNames || !string(name) || out.get(name)) return false;
                    space();
                    if (!take(':')) return false;
                    out.names.push_back(std::move(name));
                }
                if (!value(out.items.emplace_back(),depth+1)) return false;
                space();
            } while (take(','));
            return take(object?'}':']');
        }
        if (c=='"') {out.type=Value::String;return string(out.text);}
        if (word("null")) return true;
        if (word("true")) {out.type=Value::Boolean;out.boolean=true;return true;}
        if (word("false")) {out.type=Value::Boolean;return true;}
        out.type=Value::Number;
        return number(out.number);
    }
};
}
inline std::optional<Value> parse(std::string_view text) {
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    detail::Reader r{text};
    Value out;
    if (!r.value(out,0)) return {};
    r.space();
    return r.at==text.size()?std::optional(std::move(out)):std::nullopt;
}
}
