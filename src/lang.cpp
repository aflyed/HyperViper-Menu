// SPDX-License-Identifier: GPL-3.0-or-later
#include "lang.hpp"

#include <unordered_map>

#include "mods.hpp"

namespace {
struct Entry { char const* en; char const* de; char const* es; };
#include "lang_table.inc"

using Table = std::unordered_map<std::string_view, Entry const*>;
Table const& table() {
    static Table const all = [] {
        Table t;
        for (auto const& e : kTranslations) t.emplace(e.en, &e);
        return t;
    }();
    return all;
}
}  // namespace

bool hasTranslation(std::string_view en) { return table().contains(en); }

std::string tr(std::string_view en, std::initializer_list<std::string_view> args) {
    std::string_view text = en;
    if (menuSettings.language == 1 || menuSettings.language == 2) {
        auto found = table().find(en);
        if (found != table().end()) {
            char const* pick = menuSettings.language == 1 ? found->second->de : found->second->es;
            if (pick && *pick) text = pick;
        }
    }
    if (args.size() == 0) return std::string(text);
    std::string out;
    size_t from = 0;
    auto arg = args.begin();
    while (arg != args.end()) {
        size_t at = text.find("%s", from);
        if (at == std::string_view::npos) break;
        out.append(text.substr(from, at - from));
        out.append(*arg++);
        from = at + 2;
    }
    out.append(text.substr(from));
    return out;
}
