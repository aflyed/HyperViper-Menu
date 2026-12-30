// Dumps every mod, option and about text as JSON lines for tools/gen_lang.py.
// Build it with the test stubs (from quest-mod/):
//   g++ -std=c++20 -O1 -pthread -Dmain=hv_tests_main -Itests/stubs -Isrc -Isrc/imgui -c tests/tests.cpp -o /tmp/tests_renamed.o
//   g++ -std=c++20 -O1 -pthread -Itests/stubs -Isrc -Isrc/imgui tools/lang_dump.cpp /tmp/tests_renamed.o \
//       src/mod.cpp src/mods.cpp src/rig.cpp src/sound.cpp src/soundboard.cpp src/stream.cpp \
//       src/imgui_menu.cpp src/about.cpp src/lang.cpp \
//       src/imgui/imgui.cpp src/imgui/imgui_draw.cpp src/imgui/imgui_tables.cpp src/imgui/imgui_widgets.cpp \
//       /tmp/logstub.cpp -o /tmp/dump-lang
//   /tmp/dump-lang > /tmp/lang_strings.jsonl
#include <cstdio>
#include <string>

#include "about.hpp"
#include "mods.hpp"

static void esc(std::string const& s) {
    std::putchar('"');
    for (unsigned char c : s) {
        if (c == '"') std::printf("\\\"");
        else if (c == '\\') std::printf("\\\\");
        else if (c == '\n') std::printf("\\n");
        else if (c < 0x20) std::printf("\\u%04x", c);
        else std::putchar(c);
    }
    std::putchar('"');
}

int main() {
    for (auto& c : categories()) {
        std::printf("{\"type\":\"category\",\"text\":");
        esc(c.name);
        std::printf("}\n");
        for (auto& m : c.mods) {
            std::printf("{\"type\":\"mod\",\"text\":");
            esc(m.name);
            std::printf(",\"kind\":%d,\"options\":[", static_cast<int>(m.kind));
            for (size_t i = 0; i < m.options.size(); i++) {
                if (i) std::putchar(',');
                esc(m.options[i]);
            }
            std::printf("]}\n");
            auto a = aboutMod(m);
            std::printf("{\"type\":\"about\",\"text\":");
            esc(a.what);
            std::printf("}\n");
            std::printf("{\"type\":\"about\",\"text\":");
            esc(a.how);
            std::printf("}\n");
        }
    }
    return 0;
}
