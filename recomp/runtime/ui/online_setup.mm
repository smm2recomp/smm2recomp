// The "Online service" page (runtime/game_rows.h; the game fills it in: games/smm2/mods/online_setup.c), drawn by
// the overlay menu (menu.mm) in place of its tabs: once at a start while the game says the choice is still to make
// (owner, 2026-12-08: a new player's default course source, TGRCode, had stopped answering - #131), and from the
// Online tab's first row. Option rows, so the mouse, the keyboard, a controller and touch all work it.
//
// Each service is a radio row with one plain sentence under it, its live state (Nextendo: signed in or not), and its
// own settings while it is picked: the Nextendo Network sign-in (online_rows.mm), OpenCourse World's domain and token,
// a course server's address and token (the game's rows, mods_page.mm game_rows_draw); then the game's optional
// offline course pack, "Offline courses (optional)" (mods_page.mm course_pack_rows). (TGRCode's archive, offered
// here at first, is hidden since the same day - DECISIONS.md "TGRCode hidden"; a player who uses it sees it under
// "Keep what I have".) "Use ..." saves the choice;
// a backend change then wants the game restarted (the same action as the Online tab's). "Later" closes it until the
// next start, "Don't ask again" for good; closing the menu is "Later".
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "option_rows.h"
#include "../game_rows.h"
extern "C" {
#include "../net/netcfg.h"
}

extern "C" void online_account_rows(void);    // online_rows.mm: the Nextendo account's sign-in / sign out
extern "C" void rt_request_reboot(int kind);  // runtime/main.c
extern "C" uint32_t menu_muted(void);         // menu.mm
bool game_rows_draw(const GameModRow *r, int n, int set);  // mods_page.mm
void course_pack_rows(bool page);                          // ... the offline course pack's
void game_rows_forget(int set);

static int g_pick = -2;     // the service picked (-1 "Keep what I have", 0.. a choice; -2: none yet)
static bool g_at_start;     // opened at the start (Later / Don't ask again), not from the Online tab (Back)
static bool g_done;         // chosen, or Later / Don't ask again: closing is nothing more
static char g_note[400];    // what the choice did (saved; restart; sign in first)
static int g_frames;        // since it opened (the top of the page shows, not just its first row)
static int g_show_end;      // frames left to keep the end of the page in view (the note and what follows it)

void online_setup_begin(bool at_start) {
    g_at_start = at_start, g_pick = -2, g_done = false, g_note[0] = 0, g_frames = 0, g_show_end = 0;
    game_rows_forget(1);
}

// The menu closed with the page up (B / Esc / its X): "Later", when nothing else was said
void online_setup_closed(void) {
    if (g_at_start && !g_done) game_online_setup_later(false);
    g_done = true;
}

// A sentence under a row, wrapped in the rows' column
static void line(const char *t, ImU32 col, float scale) {
    ImGui::Indent(30 * scale);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(t);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::Unindent(30 * scale);
    ImGui::Dummy(ImVec2(0, 4 * scale));
}

// The page, into the menu's window; true when it wants to close (back to the tabs from the Online tab, else the menu)
bool online_setup_page(float scale) {
    GameOnlineSetup s;
    if (!game_online_setup(&s) || s.n <= 0) return true;
    if (g_pick == -2) g_pick = s.pick >= -1 && s.pick < s.n ? s.pick : 0;  // (the game's: keep, in use, recommended)
    bool close = false;
    opt_begin("##online_setup", scale);
    opt_section("Choose your online service");
    line("Course World, the Endless Challenge and Network Play need an online service. Pick one; you can change it "
         "later in the menu (Online).", menu_muted(), scale);
    int was = g_pick;
    if (s.keep) {
        ImGui::PushID(-1);  // (the button below has the same label: a row's id is its label)
        if (opt_radio("Keep what I have", g_pick == -1, s.kept)) g_pick = -1;
        ImGui::PopID();
        line(s.kept, menu_muted(), scale);
    }
    for (int i = 0; i < s.n; i++) {
        const GameOnlineChoice &c = s.c[i];
        char desc[1200];
        snprintf(desc, sizeof desc, "%s%s", c.desc, i == s.current ? "\n\nThis is what you use now." : "");
        ImGui::PushID(i);
        if (opt_radio(c.label, g_pick == i, desc)) g_pick = i;
        ImGui::PopID();
        line(c.line, IM_COL32(220, 216, 205, 255), scale);
        if (c.status && c.status[0]) line(c.status, c.warn ? IM_COL32(255, 130, 110, 255) : menu_muted(), scale);
        if (g_pick != i) continue;
        opt_indent(1);
        if (c.account) online_account_rows();
        const GameModRow *r;
        int n = game_online_setup_rows(i, &r);
        ImGui::PushID(100 + i);
        if (n > 0 && game_rows_draw(r, n, 1)) game_online_setup_rows_changed(i);
        ImGui::PopID();
        opt_indent(-1);
    }
    if (g_pick != was) game_rows_forget(1), g_note[0] = 0;  // (another choice's fields: nothing of the last one's)
    // the optional offline course pack (0.7.20): its size, saved as it is chosen, whichever service is picked
    course_pack_rows(true);

    opt_section("");
    char use[160];
    if (g_pick < 0) snprintf(use, sizeof use, "Keep what I have");
    else {
        snprintf(use, sizeof use, "Use %s", s.c[g_pick].label);
        if (char *p = strstr(use, " (")) *p = 0;  // ("OpenCourse World (recommended)": the name alone)
    }
    if (opt_button(use, "Saves this choice. A change of service takes effect when the game starts again (the restart "
                   "below appears when it is needed)."))
        game_online_setup_choose(g_pick, g_note, sizeof g_note), g_done = true, g_show_end = 2;
    if (g_note[0]) opt_action(g_note, "", g_note, false);
    if (net_backend_restart_needed() &&
        opt_action("Restart the game now", "Restart", "The online service you chose takes effect when the game starts "
                   "again. Progress since your last save is lost."))
        rt_request_reboot(1 /* RT_REBOOT_GAME */), g_done = true, close = true;
    if (g_done && g_note[0]) {
        if (opt_button("Close", "Back to the game.")) close = true;
    } else if (g_at_start && !s.answered) {
        if (opt_button("Later", "Closes this page. It comes back at the next start until you choose; until then Course "
                       "World has only this device's own courses."))
            game_online_setup_later(false), g_done = true, close = true;
        // (a player from before the page keeps what they have; a new one has this device's own courses: said here,
        // since nothing says it again)
        char never_desc[400];
        if (s.keep)
            snprintf(never_desc, sizeof never_desc, "Closes this page for good and keeps what you have: %s You can "
                     "still choose a service in the menu: Online, Choose a service.", s.kept);
        else
            snprintf(never_desc, sizeof never_desc, "Closes this page for good; Course World then has only this "
                     "device's own courses. You can still choose a service in the menu: Online, Choose a service.");
        if (opt_button("Don't ask again", never_desc))
            game_online_setup_later(true), g_done = true, close = true;
    } else if (opt_button(g_at_start ? "Close" : "Back", g_at_start ? "Back to the game." : "Back to the Online tab.")) {
        g_done = true, close = true;
    }
    // (the controller's cursor starts on the first service, which scrolls it to the top: the title and the sentence
    // above it stay in view; after a choice, what it did - below the button - comes into view)
    if (g_frames++ < 4) ImGui::SetScrollY(0);
    if (g_show_end > 0) g_show_end--, ImGui::SetScrollHereY(1.0f);
    opt_end();
    return close;
}
