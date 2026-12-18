// Settings pages as one column of option rows (see option_rows.h). Each row measures itself first (its name and value
// wrap, so nothing is cut short on a phone), then draws. The old right-hand description pane is gone: the full
// description opens under the row instead (a tap on the row's text, or the controller's / keyboard's selected row).
#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

#include "imgui.h"
#include "imgui_internal.h"  // (SetKeyOwner, NavCursorVisible)

#include "option_rows.h"
#include <string.h>
extern "C" const char *menu_clipboard(void);  // (menu.mm: the system clipboard's text)
#include "osk.h"
#include "theme_draw.h"

static float g_scale = 1;

// the menu theme's accent / caption colours (runtime/ui/menu.mm)
extern "C" uint32_t menu_accent(int a);
extern "C" uint32_t menu_muted(void);
extern "C" uint32_t menu_on_colour(void);  // a switch that is on (the theme's selected-tab colour)
extern "C" float menu_row_round(void);   // the theme's row corner radius / outline width (px at 1080 p)
extern "C" float menu_row_border(void);
extern "C" float menu_row_notch(void);   // > 0: the NES theme (stepped pixel corners, pointer, pixel arrows) instead of rounded rows
#define kGold menu_accent(255)
static bool g_next_disabled;
void opt_disable_next(void) { g_next_disabled = true; }
static int g_indent;
static bool g_focus_req, g_take_first;  // (opt_focus_first: requested / this page's first row takes it)
void opt_focus_first(bool on) { g_focus_req = on; }
static bool g_held;  // the last row's left / right has been held a while (steppers go faster)
static bool g_touch;
static float g_min_row;  // px: the least row height (touch: 44 pt)
void opt_touch(bool on, float min_row_px) { g_touch = on, g_min_row = on ? min_row_px : 0; }
void opt_indent(int step) { g_indent = g_indent + step < 0 ? 0 : g_indent + step; }
static std::string g_next_hint, g_next_tag;
void opt_hint(const char *hint) { g_next_hint = hint ? hint : ""; }
void opt_tag(const char *tag) { g_next_tag = tag ? tag : ""; }
static ImGuiID g_help_id;  // the row whose description was opened by a tap / click (one at a time)
static ImGuiID g_page_id;

const char *opt_first_sentence(const char *desc, char *out, size_t cap, size_t max) {
    if (!desc || !*desc || cap < 2) return NULL;
    size_t n = 0;
    for (const char *p = desc; *p; p++) {
        if (*p == '\n') break;
        // (a sentence ends at ". " before a capital, never after "Bros" / "e.g" / "etc": "Super Mario Bros. style")
        if (*p == '.' && (p[1] == 0 || p[1] == '\n' || (p[1] == ' ' && isupper((unsigned char)p[2])))) {
            size_t k = (size_t)(p - desc);
            if ((k >= 4 && !strncmp(p - 4, "Bros", 4)) || (k >= 3 && !strncmp(p - 3, "e.g", 3)) ||
                (k >= 3 && !strncmp(p - 3, "etc", 3)))
                continue;
            n = k + 1;
            break;
        }
    }
    if (!n) n = strlen(desc) <= max ? strlen(desc) : 0;
    if (!n || n > max || n >= cap) return NULL;
    memcpy(out, desc, n);
    out[n] = 0;
    return out;
}

void opt_begin(const char *id, float scale) {
    g_scale = scale;
    g_take_first = g_focus_req;
    g_focus_req = false;
    if (g_take_first) ImGui::NavMoveRequestCancel();  // (this frame's Down goes to the first row instead)
    g_indent = 0;
    g_next_hint.clear(), g_next_tag.clear();
    ImGui::PushID(id);
    ImGuiID page = ImGui::GetID("##rows");
    if (page != g_page_id) g_page_id = page, g_help_id = 0;  // (another page: no description left open)
    ImGui::BeginChild("##rows", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NavFlattened);
    menu_scroll_child();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, (g_touch ? 8 : 5) * scale));
}

void opt_section(const char *title) {
    std::string t = title;
    for (char &c : t) c = (char)toupper((unsigned char)c);
    if (ImGui::GetCursorPosY() > ImGui::GetStyle().WindowPadding.y + 1) ImGui::Dummy(ImVec2(0, 10 * g_scale));
    if (t.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, menu_muted());
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(t.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------- one row
enum Kind { K_SWITCH, K_CHOICE, K_VALUE, K_BUTTON, K_RADIO, K_TEXT };
struct RowIn {
    const char *label;
    std::string value;  // K_CHOICE: the value shown; K_VALUE / K_TEXT: the value (may be empty)
    bool changed;       // not the default: the value brighter
    const char *desc;
    Kind kind;
    bool on;                           // K_SWITCH: its state; K_RADIO: selected
    const char *const *names = NULL;   // K_CHOICE: the values (segments when they fit; NULL: arrows always)
    int n = 0, cur = 0;
    bool dim_value = false;            // K_TEXT: the value is the field's placeholder
};
enum { STEP_ACTIVATE = 2, STEP_SEGMENT = 100 };  // (row: -1 / +1 left / right, 2 activate, 100 + i segment i)

static ImVec2 text_size(float size, const char *t, float wrap) {
    return ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, wrap > 0 ? wrap : 0, t);
}
static void text(ImDrawList *dl, float size, ImVec2 p, ImU32 col, const char *t, float wrap) {
    dl->AddText(ImGui::GetFont(), size, p, col, t, NULL, wrap > 0 ? wrap : 0);
}

static int row(const RowIn &in) {
    ImGui::PushID(in.label);
    const bool nes = menu_row_notch() > 0;
    if (g_indent) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + g_indent * 28 * g_scale);  // (an option of the row above)
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float fs = ImGui::GetFontSize(), hs = fs * (nes ? 0.85f : 0.8f), w = ImGui::GetContentRegionAvail().x;
    const float pad = fs * 0.55f, vpad = fs * (g_touch ? 0.42f : 0.32f), inner = w - 2 * pad, gap = fs * 0.6f;
    const ImGuiID id = ImGui::GetID("##row");
    std::string hint = g_next_hint, tag = g_next_tag;
    g_next_hint.clear(), g_next_tag.clear();
    bool off = g_next_disabled;  // (greyed out: still selectable, so its description shows, but it can't change)
    g_next_disabled = false;
    if (hint.empty() && in.desc) {
        char b[200];
        if (opt_first_sentence(in.desc, b, sizeof b, 110)) hint = b;
    }
    // the full description opens on a tap / click on the row's text, or on the controller's / keyboard's row
    bool foc_prev = ImGui::GetFocusID() == id && ImGui::GetCurrentContext()->NavCursorVisible;
    bool more = in.desc && *in.desc && hint != in.desc;
    static const char *help_test = getenv("LARECOMP_OPT_HELP");  // (test: this row's description open)
    bool help = more && (g_help_id == id || foc_prev || (help_test && !strcmp(help_test, in.label)));

    // ---- measure: the control (inline beside the name, or stacked on its own line under it), name, hint, help
    const char *v = in.value.c_str();
    float vw = *v ? text_size(fs, v, 0).x : 0;
    float cw = 0, ch = fs * 1.15f;  // the control's size
    bool segs = false, arrows = false, stack = false;
    float aw = nes ? 5 * fmaxf(2.0f, floorf(fs * 0.15f)) : fs * 0.42f;
    float seg_w[8] = {0};
    switch (in.kind) {
    case K_SWITCH: cw = fs * 2.1f, ch = fs * 1.15f; break;
    case K_RADIO: cw = fs * 0.9f; break;
    case K_BUTTON: cw = fs * 0.6f; break;
    case K_VALUE: case K_TEXT: cw = vw + (in.kind == K_TEXT || vw == 0 ? 0 : 0); break;
    case K_CHOICE: {
        if (in.names && in.n >= 2 && in.n <= 4) {
            float tot = 0;
            for (int i = 0; i < in.n; i++) tot += seg_w[i] = text_size(hs, in.names[i], 0).x + fs * 1.1f;
            if (tot <= inner) segs = true, cw = tot, ch = fs * 1.45f;
        }
        if (!segs) arrows = true, cw = vw + 2 * (aw + gap), ch = fs * 1.15f;
        break;
    }
    }
    float label_full = text_size(fs, in.label, 0).x;
    float min_label = fminf(label_full, fs * 7.0f);
    if (in.kind != K_SWITCH && in.kind != K_RADIO && in.kind != K_BUTTON && cw > 0 && inner - cw - gap < min_label)
        stack = true;
    if (stack && arrows && cw > inner) cw = inner;  // (a value wider than the row: wrapped between the arrows)
    float lw = stack || cw == 0 ? inner : inner - cw - gap;
    ImVec2 ls = text_size(fs, in.label, lw);
    float vwrap = arrows ? fmaxf(fs * 3, cw - 2 * (aw + gap)) : stack ? inner : 0;
    float vh = (in.kind == K_VALUE || in.kind == K_TEXT || arrows) && *v ? text_size(fs, v, vwrap > 0 ? vwrap + 1 : 0).y : fs;
    if (arrows || in.kind == K_VALUE || in.kind == K_TEXT) ch = fmaxf(ch, vh);
    float top = stack ? ls.y : fmaxf(ls.y, ch);
    float tag_w = tag.empty() ? 0 : text_size(hs * 0.9f, tag.c_str(), 0).x + hs * 0.8f;
    float hint_h = 0;
    std::string hint_line = hint;
    if (!tag.empty() || !hint.empty()) hint_h = fmaxf(hs, text_size(hs, hint_line.c_str(), inner - tag_w).y);
    float help_h = help ? text_size(hs, in.desc, inner).y : 0;
    float content = top + (stack ? fs * 0.25f + ch : 0) + (hint_h > 0 ? fs * 0.15f + hint_h : 0) +
                    (help ? fs * 0.35f + help_h : 0);
    float h = content + 2 * vpad;
    float min_h = fmaxf(g_min_row, fs * (g_touch || nes ? 2.2f : 1.75f));
    if (h < min_h) h = min_h;
    float y0 = p.y + (h - content) * 0.5f;  // (short content centred in a tall row)

    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));  // (the row's own border shows the selection)
    bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    if (g_take_first) {  // (opt_focus_first)
        g_take_first = false;
        ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
        ImGui::SetNavCursorVisible(true);
        ImGui::SetScrollHereY(0);
    }
    bool hov = ImGui::IsItemHovered(), foc = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
    if (foc && !foc_prev && more) ImGui::SetScrollHereY(0.35f);  // (its description, opening below it, stays in view)

    // ---- the control's place
    float right = p.x + w - pad;
    float cy = stack ? y0 + top + fs * 0.25f + ch * 0.5f : y0 + top * 0.5f;
    float cx1 = right, cx0 = stack ? (arrows || segs ? p.x + pad : right - cw) : right - cw;
    if (stack && arrows) cx1 = cx0 + cw;
    ImVec2 c0(cx0, cy - ch * 0.5f), c1(cx1, cy + ch * 0.5f);

    int step = 0;
    if (clicked) {
        ImVec2 m = ImGui::GetIO().MousePos;
        bool from_pointer = !ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown) && !ImGui::IsKeyPressed(ImGuiKey_Enter) &&
                            !ImGui::IsKeyPressed(ImGuiKey_Space) && !ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) &&
                            ImGui::GetCurrentContext()->NavActivateId != id;
        float slack = g_touch ? fs * 0.6f : fs * 0.25f;  // (a fingertip: a little wider than the control)
        bool on_control = m.x >= c0.x - slack && m.x <= c1.x + slack && m.y >= p.y && m.y <= p.y + h &&
                          (!stack || m.y >= c0.y - slack);
        bool whole = in.kind == K_BUTTON || in.kind == K_RADIO || in.kind == K_TEXT ||
                     (in.kind == K_VALUE && !more);
        if (!from_pointer || whole || on_control) {
            if (!off) step = STEP_ACTIVATE;
            if (from_pointer && on_control && segs && !off) {  // which segment
                float x = c0.x;
                step = 0;
                for (int i = 0; i < in.n; i++) {
                    if (m.x >= x - (i == 0 ? slack : 0) && m.x < x + seg_w[i] + (i == in.n - 1 ? slack : 0)) step = STEP_SEGMENT + i;
                    x += seg_w[i];
                }
            } else if (from_pointer && on_control && arrows && !off) {  // ◀ / ▶ step; the value itself goes on
                if (m.x <= c0.x + aw + gap) step = -1;
                else if (m.x >= c1.x - aw - gap) step = 1;
            }
            if (in.kind == K_VALUE && from_pointer && more) g_help_id = g_help_id == id ? 0 : id;
        } else if (more) {
            g_help_id = g_help_id == id ? 0 : id;  // the text: its description opens / closes
        }
    }
    g_held = false;
    if (foc && !off) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft) ||
            ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
            step = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight) ||
            ImGui::IsKeyPressed(ImGuiKey_RightArrow))
            step = 1;
        for (ImGuiKey k : {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft,
                           ImGuiKey_GamepadLStickRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow})
            if (ImGui::GetKeyData(k)->DownDuration > 1.0f) g_held = true;
        // left / right belong to the row (navigation would otherwise try to move sideways)
        for (ImGuiKey k : {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow})
            ImGui::SetKeyOwner(k, ImGui::GetItemID());
    }

    // ---- draw
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float r = menu_row_round() * g_scale;
    const bool lit = (hov || foc) && !off;
    ImU32 fill = hov || foc ? IM_COL32(255, 255, 255, 22) : IM_COL32(0, 0, 0, 40);
    ImU32 edge = hov || foc ? (off ? menu_accent(120) : kGold) : IM_COL32(255, 255, 255, off ? 18 : 38);
    float bw = (hov || foc ? 2.0f * menu_row_border() : menu_row_border()) * (menu_row_border() > 1 ? g_scale : 1);
    const float ap = fmaxf(2.0f, floorf(fs * 0.15f));  // (a pixel of the NES pointer / arrows)
    if (nes) {  // NES.css's buttons: stepped corners, an inset shadow along the bottom and right, blue when pointed at
        ImU32 nfill = off ? NES_RGB(27, 30, 34) : lit ? NES_BLUE : NES_RGB(47, 52, 58);
        ImU32 nshadow = off ? NES_RGB(20, 22, 25) : lit ? NES_BLUE_D : NES_RGB(26, 29, 32);
        ImU32 nedge = off ? NES_RGB(58, 63, 70) : lit ? NES_WHITE : NES_RGB(92, 97, 107);
        nes_box(dl, p, ImVec2(p.x + w, p.y + h), nfill, nedge, 3 * g_scale, nshadow);
    } else {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), fill, r);
        dl->AddRect(p, ImVec2(p.x + w, p.y + h), edge, r, 0, bw);
    }
    const ImU32 dim = IM_COL32(110, 110, 102, 255);
    ImU32 label_col = off ? dim : nes ? NES_WHITE : IM_COL32(240, 236, 224, 255);
    ImU32 val_col = off ? dim : nes ? (lit || in.changed ? NES_WHITE : NES_GREY)
                                    : in.changed ? IM_COL32(255, 255, 255, 255) : IM_COL32(205, 205, 195, 255);
    ImU32 hint_col = off ? dim : nes ? NES_GREY : menu_muted();
    float lx = p.x + pad, ly = y0 + (stack ? 0 : (top - ls.y) * 0.5f);
    text(dl, fs, ImVec2(lx, ly), label_col, in.label, lw);

    switch (in.kind) {
    case K_SWITCH: {
        float sw = cw, sh = ch, x = right - sw, y = cy - sh * 0.5f, rad = sh * 0.5f;
        ImU32 track = off ? IM_COL32(60, 60, 56, 255) : in.on ? menu_on_colour() : IM_COL32(70, 76, 72, 255);
        float k = in.on ? 1.0f : 0.0f, kr = rad - fs * 0.12f, kx = x + rad + k * (sw - 2 * rad);
        if (nes) {
            nes_box(dl, ImVec2(x, y), ImVec2(x + sw, y + sh), in.on && !off ? NES_GREEN_D : NES_RGB(21, 24, 27),
                    off ? NES_RGB(110, 110, 102) : NES_WHITE, 2 * g_scale);
            float s = sh - 8 * g_scale;
            float bx = in.on ? x + sw - 4 * g_scale - s : x + 4 * g_scale;
            dl->AddRectFilled(ImVec2(bx, y + 4 * g_scale), ImVec2(bx + s, y + 4 * g_scale + s), off ? NES_GREY : NES_WHITE);
        } else {
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + sw, y + sh), track, rad);
            dl->AddCircleFilled(ImVec2(kx, cy), kr, off ? IM_COL32(140, 140, 132, 255) : IM_COL32(250, 248, 240, 255));
        }
        break;
    }
    case K_RADIO: {
        float rr = fs * 0.32f, x = right - rr, y = cy;
        ImU32 col = off ? IM_COL32(150, 150, 140, 255) : in.on ? kGold : IM_COL32(205, 205, 195, 255);
        if (nes) {
            float u = 2 * g_scale, sz = rr * 2.6f;
            nes_box(dl, ImVec2(x - sz * 0.5f, y - sz * 0.5f), ImVec2(x + sz * 0.5f, y + sz * 0.5f), NES_RGB(21, 24, 27),
                    off ? NES_RGB(110, 110, 102) : NES_WHITE, u);
            if (in.on) {
                float m = floorf(sz * 0.28f);
                dl->AddRectFilled(ImVec2(floorf(x - sz * 0.5f + m), floorf(y - sz * 0.5f + m)),
                                  ImVec2(floorf(x + sz * 0.5f - m), floorf(y + sz * 0.5f - m)), off ? NES_RGB(110, 110, 102) : NES_GREEN);
            }
        } else {
            dl->AddCircle(ImVec2(x, y), rr, col, 0, 2.0f);
            if (in.on) dl->AddCircleFilled(ImVec2(x, y), rr * 0.55f, col);
        }
        break;
    }
    case K_BUTTON: {  // ›
        float s = fs * 0.22f, x = right - s, y = cy;
        ImU32 col = off ? dim : lit ? kGold : IM_COL32(190, 190, 180, 255);
        dl->AddLine(ImVec2(x - s, y - s * 1.6f), ImVec2(x + s * 0.4f, y), col, fmaxf(2.0f, fs * 0.08f));
        dl->AddLine(ImVec2(x + s * 0.4f, y), ImVec2(x - s, y + s * 1.6f), col, fmaxf(2.0f, fs * 0.08f));
        break;
    }
    case K_VALUE: case K_TEXT:
        if (*v) {
            float wrapw = stack ? inner : 0;
            ImVec2 s = text_size(fs, v, wrapw);
            float x = stack ? p.x + pad : right - s.x;
            text(dl, fs, ImVec2(x, cy - s.y * 0.5f), in.dim_value ? hint_col : val_col, v, wrapw);
        }
        break;
    case K_CHOICE:
        if (segs) {  // a rounded track; the chosen segment filled in the accent
            float x = c0.x, y = c0.y, sh = ch;
            ImU32 track = nes ? NES_RGB(21, 24, 27) : IM_COL32(0, 0, 0, 70);
            if (nes) nes_box(dl, ImVec2(x, y), ImVec2(x + cw, y + sh), track, off ? NES_RGB(110, 110, 102) : NES_GREY, 2 * g_scale);
            else dl->AddRectFilled(ImVec2(x, y), ImVec2(x + cw, y + sh), track, sh * 0.5f);
            for (int i = 0; i < in.n; i++) {
                bool sel = i == in.cur;
                if (sel) {
                    ImU32 sf = off ? IM_COL32(110, 110, 102, 255) : nes ? NES_BLUE : kGold;
                    if (nes) dl->AddRectFilled(ImVec2(x + 3 * g_scale, y + 3 * g_scale), ImVec2(x + seg_w[i] - 3 * g_scale, y + sh - 3 * g_scale), sf);
                    else dl->AddRectFilled(ImVec2(x + 2, y + 2), ImVec2(x + seg_w[i] - 2, y + sh - 2), sf, (sh - 4) * 0.5f);
                }
                ImVec2 ts = text_size(hs, in.names[i], 0);
                ImU32 tc = sel ? (nes ? NES_WHITE : IM_COL32(28, 26, 20, 255)) : off ? dim : IM_COL32(220, 216, 205, 255);
                text(dl, hs, ImVec2(x + (seg_w[i] - ts.x) * 0.5f, y + (sh - ts.y) * 0.5f), tc, in.names[i], 0);
                x += seg_w[i];
            }
        } else {  // ◀ value ▶, drawn (the fonts have no arrow glyphs)
            float lx0 = c0.x, rx = c1.x - aw;
            ImU32 ac = off ? IM_COL32(110, 110, 100, 255) : nes ? (lit ? NES_WHITE : NES_GREY) : lit ? kGold : IM_COL32(170, 170, 160, 255);
            if (nes) {
                const ImU32 pc[] = {ac};
                nes_icon(dl, ImVec2(lx0, cy - 4.5f * ap), kNesArrow, ap, pc, true);
                nes_icon(dl, ImVec2(rx, cy - 4.5f * ap), kNesArrow, ap, pc);
            } else {
                dl->AddTriangleFilled(ImVec2(lx0, cy), ImVec2(lx0 + aw, cy - aw * 0.75f), ImVec2(lx0 + aw, cy + aw * 0.75f), ac);
                dl->AddTriangleFilled(ImVec2(rx + aw, cy), ImVec2(rx, cy - aw * 0.75f), ImVec2(rx, cy + aw * 0.75f), ac);
            }
            float room = cw - 2 * (aw + gap);
            ImVec2 s = text_size(fs, v, room + 1);
            text(dl, fs, ImVec2(lx0 + aw + gap + (room - s.x) * 0.5f, cy - s.y * 0.5f), val_col, v, room + 1);
        }
        break;
    }
    // the hint (with the tag in front), then the description when it is open
    float y = y0 + top + (stack ? fs * 0.25f + ch : 0);
    if (hint_h > 0) {
        y += fs * 0.15f;
        float x = p.x + pad;
        if (!tag.empty()) {
            float ts = hs * 0.9f;
            ImVec2 t = text_size(ts, tag.c_str(), 0);
            float th = hs * 1.05f, ty = y + (hs - th) * 0.5f + hs * 0.08f;
            dl->AddRectFilled(ImVec2(x, ty), ImVec2(x + t.x + hs * 0.5f, ty + th), off ? IM_COL32(110, 110, 102, 255) : kGold,
                              nes ? 0 : th * 0.3f);
            text(dl, ts, ImVec2(x + hs * 0.25f, ty + (th - t.y) * 0.5f), IM_COL32(28, 26, 20, 255), tag.c_str(), 0);
            x += tag_w;
        }
        text(dl, hs, ImVec2(x, y), hint_col, hint_line.c_str(), inner - tag_w);
        y += hint_h;
    }
    if (help) {
        y += fs * 0.35f;
        text(dl, hs, ImVec2(p.x + pad, y), nes ? NES_WHITE : IM_COL32(226, 222, 210, 255), in.desc, inner);
    }
    ImGui::PopID();
    return step;
}

// ---------------------------------------------------------------- the row kinds
bool opt_toggle(const char *label, bool *v, bool def, const char *desc) {
    RowIn in = {label, "", *v != def, desc, K_SWITCH, *v};
    int s = row(in);
    if (!s || ((s == -1 && !*v) || (s == 1 && *v))) return false;  // (left: off, right: on; A / tap flips)
    *v = !*v;
    return true;
}

bool opt_choice(const char *label, int *v, const char *const *names, int n, int def, const char *desc, bool wrap) {
    // (*v < 0: none of them yet - no segment lit, "Choose..." between the arrows; a step picks the first / last)
    int cur = *v >= 0 && *v < n ? *v : *v < 0 ? -1 : 0;
    RowIn in = {label, cur >= 0 ? names[cur] : "Choose...", cur != def, desc, K_CHOICE, false, names, n, cur};
    int step = row(in);
    if (!step) return false;
    int nv;
    if (step >= STEP_SEGMENT) nv = step - STEP_SEGMENT;
    else if (cur < 0) nv = step == -1 ? n - 1 : 0;
    else {
        nv = cur + (step == STEP_ACTIVATE ? 1 : step);
        nv = wrap || step == STEP_ACTIVATE ? (nv + n) % n : nv < 0 ? 0 : nv >= n ? n - 1 : nv;
    }
    if (nv == cur) return false;
    *v = nv;
    return true;
}

bool opt_slider(const char *label, float *v, float lo, float hi, float step, float def, const char *fmt, const char *desc) {
    char buf[32];
    snprintf(buf, sizeof buf, fmt, *v);
    RowIn in = {label, buf, fabsf(*v - def) > step * 0.01f, desc, K_CHOICE};
    int s = row(in);
    if (!s || s >= STEP_SEGMENT) return false;
    float eps = step * 0.01f, n = roundf(*v / step) * step + (s == 2 ? step : s * step);
    if (s == 2 && n > hi + eps) n = lo;  // (A / click past the top wraps to the bottom; left / right stop at the ends)
    *v = n < lo ? lo : n > hi ? hi : n;
    return true;
}

bool opt_int(const char *label, int *v, int lo, int hi, int step, int def, const char *fmt, const char *desc,
             const char *lo_name) {
    char buf[48];
    if (lo_name && *v == lo) snprintf(buf, sizeof buf, "%s", lo_name);
    else snprintf(buf, sizeof buf, fmt, *v);
    RowIn in = {label, buf, *v != def, desc, K_CHOICE};
    int s = row(in);
    if (!s || s >= STEP_SEGMENT) return false;
    int d = s == 2 ? step : s * step * (g_held && hi - lo > 40 * step ? 10 : 1);
    int n = *v + d;
    if (s == 2 && n > hi) n = lo;  // (A / click past the top wraps; left / right stop at the ends)
    n = n < lo ? lo : n > hi ? hi : n;
    if (n == *v) return false;
    *v = n;
    return true;
}

bool opt_button(const char *label, const char *desc) {
    RowIn in = {label, "", false, desc, K_BUTTON};
    return row(in) == STEP_ACTIVATE;
}

bool opt_radio(const char *label, bool selected, const char *desc) {
    RowIn in = {label, "", false, desc, K_RADIO, selected};
    return row(in) == STEP_ACTIVATE && !selected;
}

bool opt_action(const char *label, const char *value, const char *desc, bool upper) {
    (void)upper;
    RowIn in = {label, value ? value : "", false, desc, value && *value ? K_VALUE : K_BUTTON};
    if (in.kind == K_BUTTON && (!desc || !*desc)) in.kind = K_VALUE;  // (a line of status: no ›)
    return row(in) == STEP_ACTIVATE;
}

static ImGuiID g_text_editing;  // the text row turned into a field (one at a time)
bool opt_text_editing(const char *label) { return g_text_editing && g_text_editing == ImGui::GetID(label); }

bool opt_text(const char *label, char *buf, size_t cap, const char *hint, const char *desc) {
    ImGuiID &editing = g_text_editing;
    static int focus;        // frames left to give it the keyboard focus
    ImGuiID id = ImGui::GetID(label);
    if (editing != id) {
        RowIn in = {label, buf[0] ? buf : (hint ? hint : ""), false, desc, K_TEXT};
        in.dim_value = !buf[0];
        if (row(in) == STEP_ACTIVATE) editing = id, focus = 2;
        return false;
    }
    g_next_hint.clear(), g_next_tag.clear(), g_next_disabled = false;
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    // a Paste button beside the field: the clipboard's text in place of the field's (touch screens have no Cmd+V;
    // owner, 2026-10-30: an OpenCourse World token couldn't be pasted)
    const char *paste_label = "Paste";
    float pw = ImGui::CalcTextSize(paste_label).x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(-(pw + ImGui::GetStyle().ItemSpacing.x));
    if (focus > 0) ImGui::SetKeyboardFocusHere(), focus--;
    bool done = ui_input_text("##text", buf, cap, ImGuiInputTextFlags_EnterReturnsTrue, hint, label);
    bool active = ImGui::IsItemActive();
    ImGui::SameLine();
    bool paste = ImGui::Button(paste_label);
    bool paste_hot = ImGui::IsItemHovered() || ImGui::IsItemActive();  // (pressing it takes the focus off the field)
    if (paste) {
        const char *t = menu_clipboard();
        while (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r') t++;
        size_t n = strlen(t);
        while (n && (t[n - 1] == ' ' || t[n - 1] == '\t' || t[n - 1] == '\n' || t[n - 1] == '\r')) n--;
        if (n >= cap) n = cap - 1;
        memcpy(buf, t, n);
        buf[n] = 0;
        done = true;
    }
    if (desc && *desc) {
        ImGui::PushStyleColor(ImGuiCol_Text, menu_muted());
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    if (done || ui_input_text_cancelled() || (focus == 0 && !active && !paste_hot && !osk_is_open())) editing = 0;
    ImGui::PopID();
    return done;
}

void opt_end(void) {
    ImGui::PopStyleVar();
    if (const char *t = getenv("LARECOMP_OPT_SCROLL")) ImGui::SetScrollY(ImGui::GetScrollMaxY() * (float)atof(t));  // (test)
    ImGui::Dummy(ImVec2(0, 6 * g_scale));
    ImGui::EndChild();
    ImGui::PopID();
}
