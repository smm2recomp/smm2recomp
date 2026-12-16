// The Online tab (runtime/ui/menu.mm tab_online, runtime/ui/mods_page.mm online_page): which backend the game's online
// features talk to. Plain C++ here: the same on every platform. (The Nextendo Network account's sign-in was here until
// Nextendo shut down for good: #152.)
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "option_rows.h"
extern "C" {
#include "../net/netcfg.h"
}

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_IOS
#define MENU_BUTTON 1
#endif

extern "C" bool online_rows_available(void) { return true; }

// The game asked to go online and the runtime is offline (runtime/services/nifm.c): say why and what to do, at most
// every 20 s
extern "C" void menu_notice(const char *text, double seconds);
extern "C" void rt_request_reboot(int kind);
extern "C" void menu_toggle(void);
extern "C" void rt_log(const char *fmt, ...);
#define LOG_NOTICE(t) rt_log("[online] notice: %s\n", t)
extern "C" void online_offline_notice(void) {
    static Uint64 last;
    Uint64 now = SDL_GetTicks();
    if (last && now - last < 20000) return;
    last = now;
#ifdef MENU_BUTTON
    const char *menu = "the menu button (top right)";
#else
    const char *menu = "the menu (F1)";
#endif
    char t[400];
    snprintf(t, sizeof t, "You're offline. The game needs an online service, even for Course Practice: open %s, "
             "Online, Choose a service.", menu);
    LOG_NOTICE(t);
    menu_notice(t, 8);
}

extern "C" void online_rows(void) {
    opt_section("Online");

    // the choices: what can be chosen now, and the one that is set when it can't (labelled "(not set up)", so the row
    // doesn't lie about what is set: the local test server without nex_test_server=)
    const NetBackendOption *o;
    int n = net_backend_options(&o);
    NetBackend cur = net_backend_setting();
    static char names_buf[NET_BACKEND_COUNT][96];
    const char *names[NET_BACKEND_COUNT];
    int ids[NET_BACKEND_COUNT], m = 0, sel = 0;
    const char *desc = "";
    for (int i = 0; i < n && m < NET_BACKEND_COUNT; i++) {
        if (!o[i].available && o[i].id != cur) continue;
        if (o[i].available) names[m] = o[i].label;
        else snprintf(names_buf[m], sizeof names_buf[m], "%s (not set up)", o[i].label), names[m] = names_buf[m];
        ids[m] = o[i].id;
        if (o[i].id == cur) sel = m, desc = o[i].desc;
        m++;
    }
    static char d[700];
    snprintf(d, sizeof d, "%s\n\nTakes effect when the game starts again (Restart the game now, below).", desc);
    if (m > 0 && opt_choice("Online backend", &sel, names, m, 0, d)) net_backend_select((NetBackend)ids[sel]);
    // a backend chosen now runs from the game's next start: restarted here, without quitting the app (the network
    // settings are read again at the reboot: net/netcfg.c net_config_reload)
    if (net_backend_restart_needed()) {
        if (opt_action("Restart the game now", "Restart",
                       "The online backend you chose takes effect when the game starts again. Progress since your "
                       "last save is lost."))
            rt_request_reboot(1 /* RT_REBOOT_GAME */), menu_toggle();
    }
}
