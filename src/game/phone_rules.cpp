#include "phone_rules.h"
#include "script/scripts.h"
#include <ostream>

namespace ef::phone {
void Shortcut::configure(const Scripts &scripts,std::ostream &log) {
    held=true;
    const auto &o=scripts.options();
    shown=o.phoneLayout;
    key=o.phoneKey;
    if (!enabled()) return;
    const bool taken=o.reloadKey==key || scripts.uses_single_key(key) || o.hudKey==key || o.modsKey==key || o.outlineKey==key || o.perfKey==key;
    log<<"Phone layout shortcut "<<(taken?"conflict":"toggle")<<" key="<<key<<'\n';
    if (taken) key.clear();
}

bool Shortcut::sample(const Frame &input) {
    if (!enabled()) return false;
    // Require a fresh press after focus returns.
    if (!input.focused || !input.pressed) {held=true;return false;}
    const bool down=input.pressed(key);
    // One chord, so modifiers count as they were when the key went down.
    const bool flip=down && !held && input.pressed(key+" no_modifiers");
    if (flip) shown=!shown;
    held=down;
    return flip;
}
}
