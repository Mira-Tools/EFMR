#include "voice_fixture.h"
#include "game/json.h"
#include <iostream>

using namespace ef;
using namespace ef::voices;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
namespace {
// 1028 bytes of a WEM head and words, packed with codes of their own.
constexpr std::string_view packed=
    "6d53bb4e03410c5c44e72fa05c892665025f4041a4b429a05ee00811e122c191622bfe8b860f430ae7d9b5d7be70d225def58cc7af5baf96cbdff310ee6fee6e9fdf86781142381ecfc2d7"
    "7708b3cbe09ea734a49f119b7377e8fa6197facd67da74f3c5d5f561bf7dece821f5afb03e5ef6efc36edb7782812b32926f735624ee110e9ca84c18797c08167ec0501abfcde75262178b"
    "29a4c9802eb838e59b9471c1098091b3dc33c689e140724230a296ef3faa38717e51afaa0cb5f69526b11aff93edb6b5ab3abaea3242a4287c4b69c0d26dcb92119d56e82753645b952501"
    "d4a4039a2444713244b2e3aa35972d5099e8322d25b56ca8e25996341a016025391c96afb07cf5a38fb47479edb0c5ae233ad9fda2d4445d7899ab027d4b5acf45d0ba753bfc724db15a99"
    "1a76e2a49b1df59bc29cea82cf177f";
fixture::Bytes unhex(std::string_view s) {
    fixture::Bytes out;
    for (size_t i=0;i+1<s.size();i+=2) out.push_back(uint8_t(std::stoi(std::string(s.substr(i,2)),nullptr,16)));
    return out;
}
int archives(const fs::path &root) {
    const auto deflated=unhex(packed);
    std::vector<uint8_t> out(1028);
    CHECK(deflated.size()==315 && zip::inflate(deflated.data(),deflated.size(),out) && zip::crc32(out.data(),out.size())==0xfb146a18);
    CHECK(wem_encoding(out.data(),256)==Vorbis);
    // The same, but only its start, and with a size that is wrong.
    std::vector<uint8_t> head(100),more(1029),less(1027);
    CHECK(zip::inflate(deflated.data(),200,head,true) && std::equal(head.begin(),head.end(),out.begin()));
    CHECK(!zip::inflate(deflated.data(),deflated.size(),more) && !zip::inflate(deflated.data(),deflated.size(),less));
    for (size_t n=0;n<deflated.size();++n) {
        std::vector<uint8_t> cut(1028);
        CHECK(!zip::inflate(deflated.data(),n,cut));
    }
    // No damage may read or write beyond the buffers.
    for (size_t i=0;i<deflated.size()*8;++i) {
        auto bad=deflated;
        bad[i/8]^=uint8_t(1<<i%8);
        std::vector<uint8_t> any(1028);
        zip::inflate(bad.data(),bad.size(),any);
    }
    const uint8_t stored[]={1,3,0,0xfc,0xff,'a','b','c'},fixed[]={0x4b,0x4c,0x4a,0x4e,0x84,0x21,0};
    std::vector<uint8_t> three(3),twelve(12);
    CHECK(zip::inflate(stored,sizeof stored,three) && three==fixture::bytes("abc"));
    CHECK(zip::inflate(fixed,sizeof fixed,twelve) && twelve==fixture::bytes("abcabcabcabc"));

    for (const char *good:{"a","audio/a b.wem","a/b/c..d","\xe5\xa3\xb0.wem"}) CHECK(zip::plain_path(good));
    for (const char *bad:{"","/a","a//b","../a","a/../b","a/..","./a","C:/a","a\\b","a:b","a/","a\nb"}) CHECK(!zip::plain_path(bad));

    const auto path=root/"a.zip";
    fixture::zip(path,{{"dir/",{}},{"dir/one.txt",fixture::bytes("one")},{"two",deflated,8,1028,0xfb146a18},{"../up",fixture::bytes("x")},
        {"link",fixture::bytes("x"),0,0,0,0,0xa1ff0000},{"locked",fixture::bytes("x"),0,0,0,1},{"odd",fixture::bytes("x"),12,1,1},
        {"Same",fixture::bytes("x")},{"same",fixture::bytes("y")},{"wrong",fixture::bytes("x"),0,0,99}},"a comment","extra");
    const auto a=zip::read(path);
    CHECK(a.error.empty() && a.entries.size()==9);
    CHECK(a.find("dir/one.txt") && a.find("dir/one.txt")->usable && a.find("two")->usable && !a.find("dir/") && !a.find("Dir/one.txt"));
    for (const char *name:{"../up","link","locked","odd","Same","same"}) CHECK(!a.find(name)->usable);
    std::vector<uint8_t> data;
    CHECK(zip::extract(path,*a.find("dir/one.txt"),data) && data==fixture::bytes("one"));
    CHECK(zip::extract(path,*a.find("two"),data) && data==out && zip::extract(path,*a.find("two"),data,64) && data.size()==64);
    CHECK(!zip::extract(path,*a.find("wrong"),data) && !zip::extract(path,*a.find("link"),data));
    // Every way to cut it short ends with a reason.
    std::ifstream in(path,std::ios::binary);
    const std::string whole((std::istreambuf_iterator<char>(in)),{});
    for (size_t n=0;n<whole.size();n+=whole.size()/61) {
        std::ofstream(root/"cut.zip",std::ios::binary).write(whole.data(),std::streamsize(n));
        CHECK(!zip::read(root/"cut.zip").error.empty());
    }
    CHECK(zip::read(root/"none.zip").error=="cannot be opened");
    return 0;
}
int documents() {
    const auto v=json::parse("\xef\xbb\xbf {\"a\" : [1,-2.5e1,true,null],\"b\":\"\\u00e9\\ud83d\\ude00\\n\",\"c\":{}} ");
    CHECK(v && v->type==json::Value::Object && v->get("a")->items.size()==4 && v->get("a")->items[1].number==-25);
    CHECK(v->string("b")=="\xc3\xa9\xf0\x9f\x98\x80\n" && v->string("a").empty() && v->get("c")->items.empty() && !v->get("d"));
    for (const char *bad:{"","{","[1,]","{\"a\":1,}","{\"a\":1,\"a\":2}","01","+1","1.","nan","\"a","\"\\x\"","\"\\ud800\"","{a:1}","[1] 2","tru","\"\t\""}) CHECK(!json::parse(bad));
    CHECK(!json::parse(std::string(40,'[')+std::string(40,']')) && json::parse("-0.5")->number==-.5);
    return 0;
}
int packages(const fs::path &root) {
    const auto path=root/"one.bevoice";
    const auto deflated=unhex(packed);
    const auto good=fixture::wem(400);
    fixture::zip(path,{{"manifest.json",fixture::bytes(fixture::manifest("x.one",{
            {"chr_a","chr_a_hit","audio/a.wem"},{"chr_a","chr_a_talk","audio/b.wem","9.25"},
            {"chr_a","chr_a_hit","audio/a.wem"},{"chr_a","chr_a_gone","audio/none.wem"},{"chr_a","chr_a_up","../a.wem"},
            {"chr_a","chr_a_text","text.wem"},{"chr_a","chr_a_zero","audio/a.wem","0"},{"chr_a","bad name","audio/a.wem"},{"chr_a","chr_a_long","audio/a.wem","700"},
            {"chr_b","chr_b_hit","audio/a.wem"},{"chr_b","chr_b_word","audio/a.wem","\"1\""}}))},
        {"audio/a.wem",good},{"audio/b.wem",deflated,8,1028,0xfb146a18},{"text.wem",fixture::Bytes(60,'t')}});
    const auto p=read_pack(path,true);
    CHECK(p->error.empty() && p->file=="one.bevoice" && p->id=="x.one" && p->name=="Name" && p->version=="1" && p->author=="A" && p->entries==11);
    CHECK(p->recordings.size()==3 && p->skipped==8 && p->problems.size()==8);
    CHECK(p->recordings[0].voice=="chr_a_hit" && p->recordings[0].encoding==Vorbis && p->recordings[0].seconds==1.5f && p->recordings[1].seconds==9.25f);
    CHECK(p->recordings[0].id!=p->recordings[1].id && p->recordings[0].id!=p->recordings[2].id);
    CHECK(p->problems[0]=="entry 3 chr_a_hit: the line is there twice" && p->problems[1]=="entry 4 chr_a_gone: the file is not in the package");
    std::error_code e;
    CHECK(p->same(path,e));
    const auto meta=read_pack(path,false);
    CHECK(meta->error.empty() && meta->entries==11 && meta->recordings.empty());
    // Another recording under the same name has another number.
    fixture::zip(path,{{"manifest.json",fixture::bytes(fixture::manifest("x.one",{{"chr_a","chr_a_hit","audio/a.wem"}}))},{"audio/a.wem",fixture::wem(400,0xffff,9)}});
    CHECK(read_pack(path,true)->recordings[0].id!=p->recordings[0].id && !p->same(path,e));

    const auto error=[&](std::string_view text,bool whole=true) {
        fixture::zip(root/"bad.bevoice",{{"manifest.json",fixture::bytes(text)},{"a.wem",fixture::wem(60)}});
        return read_pack(root/"bad.bevoice",whole)->error;
    };
    CHECK(error("[]")=="manifest.json is no JSON object" && error("{}")=="no voice package");
    CHECK(error("{\"kind\":\"betterendfield-voice-pack\",\"schemaVersion\":2}")=="written for another version of the format");
    CHECK(error("{\"kind\":\"betterendfield-voice-pack\",\"schemaVersion\":1}")=="no id, name or version in manifest.json");
    CHECK(error(fixture::manifest("x",{}))=="no entries in manifest.json" && error(fixture::manifest("x",{{"a","b","c"}}))=="none of the entries can be used");
    fixture::zip(root/"bad.bevoice",{{"other.json",{}}});
    CHECK(read_pack(root/"bad.bevoice",true)->error=="no manifest.json" && read_pack(root/"none.bevoice",true)->error=="not found");

    constexpr struct {uint16_t tag;uint32_t encoding;} kinds[]={{1,PCM},{0xfffe,PCM},{0x8311,ADPCM},{0xffff,Vorbis},{0x3041,OpusWem},{0x55,0}};
    for (const auto &[tag,encoding]:kinds) {
        const auto w=fixture::wem(60,tag);
        CHECK(wem_encoding(w.data(),w.size())==encoding);
    }
    CHECK(!wem_encoding(good.data(),20) && !wem_encoding(good.data(),0));
    fs::create_directories(root/"Folder.bevoice");
    CHECK(pack_files(root)==(std::vector<std::string>{"bad.bevoice","one.bevoice"}) && pack_files(root/"none").empty());
    return 0;
}
int priorities(const fs::path &root) {
    const auto make=[&](const char *name,const std::vector<fixture::Entry> &entries) {
        fixture::zip(root/name,{{"manifest.json",fixture::bytes(fixture::manifest(name,entries))},{"a.wem",fixture::wem(60)}});
        return read_pack(root/name,true);
    };
    const auto first=make("first.bevoice",{{"chr_a","chr_a_hit","a.wem","1"},{"chr_a","chr_a_odd","a.wem"}});
    const auto second=make("second.bevoice",{{"chr_a","chr_a_talk","a.wem","2"},{"chr_a","chr_a_hit","a.wem","3"},{"chr_a","chr_a_cry","a.wem","4"}});
    Matching m({first,second});
    // The cry is the same event as the hit, and the odd line is unknown.
    std::map<std::string,Known> game{{"chr_a_hit",{Known::Event,77,"",1}},{"chr_a_cry",{Known::Event,77,"",2}},
        {"chr_a_talk",{Known::File,0,"v1/characters/chr_a/chr_a_talk.wem",3}}};
    while (const auto *r=m.next()) m.answer(game[r->voice]);
    const auto t=m.finish();
    CHECK(t->counts==(std::vector<Table::Count>{{1,1},{3,1}}) && !t->empty());
    CHECK(t->events.size()==1 && t->events.at(77).pack==first && t->voices.size()==2 && t->voices.at(1).recording->seconds==1 && t->voices.at(3).recording->seconds==2);
    CHECK(t->file(L"Voice/Japanese/v1/characters/chr_a/chr_a_talk.wem").pack==second && t->file(L"voice\\chinese\\V1\\characters\\chr_a\\chr_a_talk"));
    CHECK(!t->file(L"voice/chinese/v1/characters/chr_b/chr_a_talk.wem") && !t->file(L"v1/characters/chr_a/chr_a_talk.wem") && !t->file(L"") && !t->file(L"voice/\x58f0.wem"));
    CHECK(Matching{}.next()==nullptr && Matching{}.finish()->empty());
    return 0;
}
}
int main() {
    const auto root=fs::absolute("voice-pack-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root);
    if (archives(root) || documents() || packages(root) || priorities(root)) return 1;
    std::cout<<"voice package checks passed\n";
}
