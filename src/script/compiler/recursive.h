#pragma once
#include "entries.h"
#include "script/packs.h"
#include <string_view>
#include <functional>
#include <stop_token>

namespace ef::script {
struct File;
class Exclusions {
    struct Pattern;
    std::vector<std::shared_ptr<Pattern>> patterns;
public:
    void add(const std::string &pattern);
    bool matches(std::string_view basename) const;
};

// Manifests in the folders of `off` are not read. Its keys are lower-case paths.
Entries scan_directory(const Entries::Path &directory,bool native,const Exclusions &exclude,
                       const std::set<std::wstring> &off={});
void order_recursive(std::vector<Entries::Path> &paths);

// All recursive roots in one script load share the main INI's exclusions.
// Explicit includes are resolved separately by the compiler.
class RecursiveIncludes {
    using Path=Entries::Path;
    Path root,modsFolder;
    std::vector<Path> visited;
    // The user's choices for the session. Folders switched off, in lower case.
    const PackChoices choices;
    std::set<std::wstring> off;
    // Folders that hold a script, for the number of files they were read from.
    std::set<std::wstring> scriptFolders;
    size_t folderFiles{};
    std::map<std::wstring,unsigned> known;
    void scan(Path directory);
    unsigned pack_of(const Path &file);
public:
    std::vector<Pack> packs;
    Exclusions exclude;
    Entries entries;
    Path userConfig;
    std::vector<std::string> invalidConditions;
    std::shared_ptr<const File> main; // d3dx.ini
    explicit RecursiveIncludes(const Path &mods,const PackChoices &choices={});
    void add(const Path &base,const std::string &relative);
    void walk(const std::function<void(const File &)> &visit,std::stop_token stop={});
};
} // namespace ef::script
