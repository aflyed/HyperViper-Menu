// SPDX-License-Identifier: GPL-3.0-or-later
#include "imgui_menu.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"
#include "lang.hpp"
#include "menu_state.hpp"

namespace {
ImFont *normal = nullptr, *big = nullptr;

ImU32 color(ImVec4 c) { return ImGui::ColorConvertFloat4ToU32(c); }
ImVec4 vec(Color c, float a = 1) { return {c.r, c.g, c.b, a}; }
ImVec4 blend(ImVec4 a, ImVec4 b, float t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t}; }
constexpr ImVec4 kBlack{0, 0, 0, 1}, kGrey{0.35f, 0.35f, 0.35f, 1};
struct Look { ImVec4 top, bottom, off, on, text, dim; float round = 14; } look;

void gradient(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec4 from, ImVec4 to, float round, bool down = false) {
    int start = d->VtxBuffer.Size;
    d->AddRectFilled(a, b, IM_COL32_WHITE, round);
    for (int i = start; i < d->VtxBuffer.Size; i++) {
        auto& v = d->VtxBuffer[i];
        float t = down ? (v.pos.y - a.y) / (b.y - a.y) : (v.pos.x - a.x) / (b.x - a.x);
        ImVec4 c = blend(from, to, std::clamp(t, 0.0f, 1.0f));
        c.w *= static_cast<float>(v.col >> IM_COL32_A_SHIFT) / 255;  // keeps the soft edge
        v.col = color(c);
    }
}
void centered(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec4 c, char const* text) {
    auto size = ImGui::CalcTextSize(text);
    d->AddText({(a.x + b.x - size.x) / 2, (a.y + b.y - size.y) / 2}, color(c), text);
}
bool button(char const* name, ImVec2 size, ImVec4 base, char const* id) {
    ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + size.x, a.y + size.y};
    bool clicked = ImGui::InvisibleButton(id, size);
    if (ImGui::IsItemHovered()) base = blend(base, look.text, 0.2f);
    gradient(ImGui::GetWindowDrawList(), a, b, base, blend(base, kBlack, 0.3f), 14);
    centered(ImGui::GetWindowDrawList(), a, b, look.text, name);
    return clicked;
}

bool tab(char const* name, bool open) {
    auto* d = ImGui::GetWindowDrawList();
    ImVec2 a = ImGui::GetCursorScreenPos(), size{ImGui::GetContentRegionAvail().x, 38};
    bool clicked = ImGui::InvisibleButton("tab", size), over = ImGui::IsItemHovered();
    ImVec2 b{a.x + size.x, a.y + size.y};
    if (open) gradient(d, a, b, look.on, blend(look.on, kBlack, 0.4f), 13);
    else if (over) d->AddRectFilled(a, b, color(blend(look.off, look.text, 0.15f)), 13);
    d->AddText({a.x + 16, a.y + (size.y - ImGui::GetFontSize()) / 2}, color(open || over ? look.text : look.dim), name);
    return clicked;
}

// One part of a mod's own page. The text wraps to the width of the page.
void part(char const* heading, std::string const& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, blend(look.on, look.text, 0.45f));
    ImGui::SetCursorPosX(20);
    ImGui::TextUnformatted(heading);
    ImGui::PopStyleColor();
    ImGui::SetCursorPosX(20);
    ImGui::PushTextWrapPos(ImGui::GetWindowWidth() - 24);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Dummy({1, 14});
}

bool row(imgui_menu::Row const& m, bool asking) {
    using R = imgui_menu::Row;
    ImGui::PushID(m.id);
    auto* d = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x, h = 60;
    ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + h};
    bool clicked = ImGui::InvisibleButton("mod", {w, h}) && (m.usable || asking), over = ImGui::IsItemHovered() && (m.usable || asking);
    ImVec4 base = m.on ? blend(look.on, look.off, 0.35f) : look.off, ink = look.text;
    if (!m.usable) base = blend(base, kGrey, 0.7f), ink = blend(ink, kGrey, 0.35f);
    if (over) base = blend(base, look.text, 0.14f);
    gradient(d, a, b, base, blend(base, kBlack, 0.35f), look.round);
    float cy = a.y + h / 2, size = ImGui::GetFontSize();
    if (m.note.empty()) d->AddText({a.x + 20, cy - size / 2}, color(ink), m.name.c_str());
    else {
        d->AddText({a.x + 20, a.y + 5}, color(ink), m.name.c_str());
        d->AddText(normal, size * 0.7f, {a.x + 20, a.y + 35}, color(blend(ink, kBlack, 0.15f)), m.note.c_str());
    }
    if (m.kind == R::Toggle) {
        ImVec2 p{b.x - 82, cy - 16}, q{b.x - 18, cy + 16};
        // Slides over instead of jumping
        auto* kept = ImGui::GetStateStorage();
        float want = m.on ? 1.0f : 0.0f, t = kept->GetFloat(ImGui::GetID("slide"), want), step = ImGui::GetIO().DeltaTime * 8;
        t += std::clamp(want - t, -step, step);
        kept->SetFloat(ImGui::GetID("slide"), t);
        d->AddRectFilled(p, q, color(blend(blend(look.off, kBlack, 0.6f), blend(look.on, look.text, 0.25f), t)), 16);
        d->AddCircleFilled({p.x + 16 + t * (q.x - p.x - 32), cy}, 12, color(ink), 24);
    } else {
        std::string action = tr("Go");
        char const* text = m.kind == R::Action ? action.c_str() : m.value.c_str();
        float wide = std::max(86.0f, ImGui::CalcTextSize(text).x + 36);
        ImVec2 p{b.x - 18 - wide, cy - 19}, q{b.x - 18, cy + 19};
        gradient(d, p, q, m.usable ? look.on : kGrey, blend(m.usable ? look.on : kGrey, kBlack, 0.35f), 19);
        centered(d, p, q, ink, text);
    }
    ImGui::PopID();
    return clicked;
}

// The same keys as the other menu's keyboard. Returns the one that was pressed.
char keyboard() {
    char pressed = 0;
    ImVec2 from = ImGui::GetCursorPos();
    float w = ImGui::GetContentRegionAvail().x, scale = w / 0.4f;
    for (size_t i = 0; i < menu::kKeys.size(); i++) {
        auto k = menu::kKeys[i];
        float wide = k.width * scale, high = 50;
        ImGui::SetCursorPos({from.x + w / 2 - k.y * scale - wide / 2, from.y + (2 * menu::kKeyStep - k.z) / menu::kKeyStep * 58});
        std::string name = k.id == menu::kErase ? tr("Del") : k.id == menu::kEnter ? tr("Enter") : k.id == menu::kClear ? tr("Clear")
                         : k.id == menu::kClose ? tr("Close") : k.id == ' ' ? tr("Space") : std::string(1, k.id);
        ImGui::PushID(static_cast<int>(i));
        if (button(name.c_str(), {wide, high}, look.off, "key")) pressed = k.id;
        ImGui::PopID();
    }
    return pressed;
}

struct Corner { ImVec2 p, uv; ImVec4 c; };
Corner between(Corner const& a, Corner const& b, float t) {
    return {{a.p.x + (b.p.x - a.p.x) * t, a.p.y + (b.p.y - a.p.y) * t}, {a.uv.x + (b.uv.x - a.uv.x) * t, a.uv.y + (b.uv.y - a.uv.y) * t}, blend(a.c, b.c, t)};
}
// Cuts off the part of a shape past one edge. `side` of a point is how far inside it is.
template <class Side>
int cut(Corner const* in, int n, Corner* out, Side side) {
    int count = 0;
    for (int i = 0; i < n; i++) {
        auto &a = in[i], &b = in[(i + 1) % n];
        float x = side(a.p), y = side(b.p);
        if (x >= 0) out[count++] = a;
        if ((x >= 0) != (y >= 0)) out[count++] = between(a, b, x / (x - y));
    }
    return count;
}
}  // namespace

namespace imgui_menu {
Picture start() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = {kWidth, kHeight};
    io.MouseDragThreshold = 12;  // hands shake
    io.Fonts->Flags |= ImFontAtlasFlags_NoMouseCursors;
    ImFontConfig c;
    c.SizePixels = 27;
    normal = io.Fonts->AddFontDefaultVector(&c);
    c.SizePixels = 40;
    big = io.Fonts->AddFontDefaultVector(&c);
    Picture p{};
    io.Fonts->GetTexDataAsRGBA32(&p.pixels, &p.width, &p.height);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    auto& s = ImGui::GetStyle();
    s.WindowPadding = {0, 0};
    s.ItemSpacing = {8, 8};
    s.ScrollbarSize = 14;
    s.ScrollbarRounding = 7;
    s.GrabMinSize = 26;
    s.WindowBorderSize = s.ChildBorderSize = 0;
    s.Colors[ImGuiCol_WindowBg] = s.Colors[ImGuiCol_ChildBg] = s.Colors[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    return p;
}

Clicked draw(Pointer const& p, View const& view, float dt) {
    Clicked result;
    look = {vec(view.top), vec(view.bottom), vec(view.off), vec(view.on), vec(view.text), blend(vec(view.text), vec(view.off), 0.25f),
            view.design == 1 ? 6.0f : view.design == 2 ? 26.0f : view.design == 3 ? 8.0f : 14.0f};
    auto& colors = ImGui::GetStyle().Colors;
    colors[ImGuiCol_Text] = look.text;
    colors[ImGuiCol_ScrollbarGrab] = blend(look.on, kBlack, 0.2f);
    colors[ImGuiCol_ScrollbarGrabHovered] = colors[ImGuiCol_ScrollbarGrabActive] = look.on;
    auto& io = ImGui::GetIO();
    io.DeltaTime = std::max(dt, 0.001f);
    if (p.on) io.AddMousePosEvent(p.x, p.y);
    else io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    io.AddMouseButtonEvent(0, p.on && p.down);
    if (p.on && std::fabs(p.scroll) > 0.2f) io.AddMouseWheelEvent(0, p.scroll * dt * 14);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize({kWidth, kHeight});
    ImGui::Begin("HyperViper", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    auto* d = ImGui::GetWindowDrawList();
    float outer = look.round + 20;
    gradient(d, {0, 0}, {kWidth, kHeight}, look.top, look.bottom, outer, true);
    d->AddRectFilled({0, 0}, {272, kHeight}, IM_COL32(0, 0, 0, 90), outer, ImDrawFlags_RoundCornersLeft);
    d->AddRect({1.5f, 1.5f}, {kWidth - 1.5f, kHeight - 1.5f}, color(view.design == 3 ? look.on : blend(look.on, kBlack, 0.15f)), outer - 1, view.design == 3 ? 5.0f : 3);

    // Left: the pages
    ImGui::PushFont(big);
    d->AddText({34, 20}, color(look.text), "HyperViper");
    ImGui::PopFont();
    ImGui::SetCursorPos({16, 76});
    ImGui::BeginChild("tabs", {244, kHeight - 92.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{8, 4});
    for (int i = 0; i < static_cast<int>(view.tabs.size()); i++) {
        ImGui::PushID(i);
        if (tab(view.tabs[static_cast<size_t>(i)].c_str(), i == view.tab)) result.tab = i;
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();

    // Top right: the lobby
    d = ImGui::GetWindowDrawList();
    ImVec2 a{290, 18}, b{kWidth - 20.0f, 88};
    d->AddRectFilled(a, b, IM_COL32(0, 0, 0, 110), 18);
    d->AddCircleFilled({a.x + 30, a.y + 35}, 9, view.locked ? IM_COL32(255, 80, 90, 255) : IM_COL32(70, 230, 120, 255), 20);
    d->AddText({a.x + 52, a.y + 35 - ImGui::GetFontSize() / 2}, color(look.text), view.status.c_str());
    // Longer labels ("Illegal bestätigen") get a wider button instead of spilling out of it
    float illegalW = view.illegalLabel.empty() ? 0.0f : std::max(182.0f, ImGui::CalcTextSize(view.illegalLabel.c_str()).x + 28.0f);
    float hint = ImGui::CalcTextSize(view.hint.c_str()).x * 0.7f;
    if (!view.locked)
        d->AddText(normal, ImGui::GetFontSize() * 0.7f, {b.x - 214 - (illegalW > 0 ? illegalW + 8 : 0) - hint, a.y + 35 - ImGui::GetFontSize() * 0.35f},
                   color(look.dim), view.hint.c_str());
    if (view.canLeave) {
        ImGui::SetCursorPos({b.x - 194, a.y + 11});
        if (button(tr("Disconnect").c_str(), {182, 48}, look.off, "leave")) result.leave = true;
    }
    if (!view.illegalLabel.empty()) {
        ImVec4 base = view.illegalOn || view.illegalWarning ? ImVec4{0.79f, 0.12f, 0.12f, 1} : look.off;
        ImGui::SetCursorPos({b.x - 194 - illegalW - 8, a.y + 11});
        if (button(view.illegalLabel.c_str(), {illegalW, 48}, base, "illegal")) result.illegal = true;
    }

    // Right: the mods
    float y = 102, bottom = 18;
    if (view.searching) {
        ImGui::SetCursorPos({290, kHeight - 310.0f});
        ImGui::BeginChild("keys", {kWidth - 310.0f, 292}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        result.key = keyboard();
        ImGui::EndChild();
        d->AddRectFilled({290, y}, {kWidth - 20.0f, y + 54}, IM_COL32(0, 0, 0, 150), 14);
        std::string placeholder = tr("Search");
        d->AddText({310, y + 27 - ImGui::GetFontSize() / 2}, color(view.query.empty() ? look.dim : look.text),
                   view.query.empty() ? placeholder.c_str() : (view.query + (std::fmod(ImGui::GetTime(), 1.0) < 0.5 ? "|" : "")).c_str());
        y += 64, bottom = 322;
    }
    ImGui::SetCursorPos({290, y});
    if (!view.title.empty()) {  // its own page, so the list keeps its place for when you go back
        ImGui::BeginChild("about", {kWidth - 290 - 20.0f, kHeight - y - bottom});
        if (button(tr("< Back").c_str(), {150, 48}, look.off, "back")) result.back = true;
        ImGui::Dummy({1, 6});
        ImGui::PushFont(big);
        ImGui::TextWrapped("%s", view.title.c_str());
        ImGui::PopFont();
        ImGui::Dummy({1, 6});
        auto* under = ImGui::GetWindowDrawList();
        ImVec2 from = ImGui::GetCursorScreenPos();
        under->ChannelsSplit(2);
        under->ChannelsSetCurrent(1);
        ImGui::Dummy({1, 6});
        part(tr("What it does").c_str(), view.what);
        part(tr("How to use it").c_str(), view.how);
        under->ChannelsSetCurrent(0);
        under->AddRectFilled(from, {from.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y - 8}, IM_COL32(0, 0, 0, 120), 14);
        under->ChannelsMerge();
        for (size_t i = 0; i < view.rows.size(); i++)
            if (row(view.rows[i], false)) result.row = static_cast<int>(i);
    } else {
        ImGui::BeginChild("mods", {kWidth - 290 - 20.0f, kHeight - y - bottom});
        // A page that was just opened starts at the top
        static int shown = -1;
        static std::string found;
        if (shown != view.tab || found != view.query) ImGui::SetScrollY(0);
        shown = view.tab, found = view.query;
        for (size_t i = 0; i < view.rows.size(); i++)
            if (row(view.rows[i], view.asking)) result.row = static_cast<int>(i);
        if (view.rows.empty()) ImGui::TextUnformatted(view.empty.c_str());
    }
    ImGui::EndChild();
    if (p.on) {
        auto* front = ImGui::GetForegroundDrawList();
        front->AddCircleFilled({p.x, p.y}, p.down ? 7.0f : 9.0f, IM_COL32_WHITE, 20);
        front->AddCircle({p.x, p.y}, p.down ? 10.0f : 13.0f, color(look.on), 24, 3);
    }
    ImGui::End();
    ImGui::Render();
    return result;
}

void mesh(game::PanelMesh& out) {
    size_t corners = 0, points = 0;
    auto* data = ImGui::GetDrawData();
    // Unity can't cut triangles off at the edge of a scrolling page, so it's done here.
    auto put = [&](Corner const& c) {
        if (corners >= out.at.size()) {
            size_t n = std::max<size_t>(8192, out.at.size() * 2);
            out.at.resize(n), out.uv.resize(n), out.color.resize(n, Color{0, 0, 0, 0});
        }
        out.at[corners] = {c.p.x / kWidth - 0.5f, (kHeight * 0.5f - c.p.y) / kWidth, 0};
        out.uv[corners] = {c.uv.x, c.uv.y};
        out.color[corners] = {c.c.x, c.c.y, c.c.z, c.c.w};
        return static_cast<int>(corners++);
    };
    auto index = [&](int i) {
        if (points >= out.triangles.size()) out.triangles.resize(std::max<size_t>(12288, out.triangles.size() * 2));
        out.triangles[points++] = i;
    };
    std::vector<int> moved;
    for (auto* list : data->CmdLists)
        for (auto& cmd : list->CmdBuffer) {
            if (cmd.UserCallback) continue;
            ImVec4 r = cmd.ClipRect;
            moved.assign(static_cast<size_t>(list->VtxBuffer.Size), -1);
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                Corner c[3];
                int id[3];
                bool inside = true;
                for (unsigned k = 0; k < 3; k++) {
                    id[k] = static_cast<int>(cmd.VtxOffset + list->IdxBuffer[static_cast<int>(cmd.IdxOffset + i + k)]);
                    auto& v = list->VtxBuffer[id[k]];
                    c[k] = {v.pos, v.uv, ImGui::ColorConvertU32ToFloat4(v.col)};
                    inside = inside && v.pos.x >= r.x && v.pos.x <= r.z && v.pos.y >= r.y && v.pos.y <= r.w;
                }
                if (corners > 64000) return;  // Unity's limit for one shape is 65535
                if (inside) {
                    for (unsigned k = 0; k < 3; k++) {
                        int& m = moved[static_cast<size_t>(id[k])];
                        if (m < 0) m = put(c[k]);
                        index(m);
                    }
                    continue;
                }
                Corner one[8], two[8];
                int n = cut(c, 3, one, [&](ImVec2 p) { return p.x - r.x; });
                n = cut(one, n, two, [&](ImVec2 p) { return r.z - p.x; });
                n = cut(two, n, one, [&](ImVec2 p) { return p.y - r.y; });
                n = cut(one, n, two, [&](ImVec2 p) { return r.w - p.y; });
                if (n < 3) continue;
                int start = put(two[0]);
                for (int k = 1; k < n; k++) put(two[k]);
                for (int k = 1; k + 1 < n; k++) { index(start); index(start + k); index(start + k + 1); }
            }
        }
    // What is left over from a fuller page
    std::fill(out.triangles.begin() + static_cast<long>(points), out.triangles.end(), 0);
}

Picture const& letters() {
    static Picture picture = start();
    return picture;
}

void labelMesh(game::PanelMesh& out, std::vector<Label> const& items, Vec3 eye) {
    out.at.clear(), out.uv.clear(), out.color.clear(), out.triangles.clear();
    if (!normal || items.empty()) return;
    ImFontBaked* baked = normal->GetFontBaked(27.0f);  // the size `normal` was added with
    if (!baked) return;
    constexpr float kLine = 27.0f, kHeight = 0.075f;  // font pixels per line, world height of a line
    for (auto const& item : items) {
        Vec3 to = item.at - eye;
        if (item.text.empty() || length(to) < 0.05f) continue;
        Quat face = lookAlong(to);  // same as the world text labels: reads left to right, up is up
        Vec3 across = rotate(face, {1, 0, 0}), up = rotate(face, {0, 1, 0});
        float s = kHeight / kLine, width = 0;
        for (unsigned char c : item.text) width += baked->FindGlyph(static_cast<ImWchar>(c))->AdvanceX;
        float x = -width * s / 2, top = kHeight / 2;
        for (unsigned char c : item.text) {
            ImFontGlyph const* g = baked->FindGlyph(static_cast<ImWchar>(c));
            if (!g) continue;
            if (g->Visible) {  // spaces and missing glyphs have no pixels
                float l = x + g->X0 * s, r = x + g->X1 * s, t = top - g->Y0 * s, b = top - g->Y1 * s;
                auto corner = [&](float cx, float cy, float u, float v) {
                    out.at.push_back(item.at + across * cx + up * cy);
                    out.uv.push_back({u, v});
                    out.color.push_back(item.color);
                };
                int i = static_cast<int>(out.at.size());
                corner(l, t, g->U0, g->V0);
                corner(r, t, g->U1, g->V0);
                corner(r, b, g->U1, g->V1);
                corner(l, b, g->U0, g->V1);
                for (int k : {0, 1, 2, 0, 2, 3}) out.triangles.push_back(i + k);
            }
            x += g->AdvanceX * s;
        }
    }
}
}  // namespace imgui_menu
