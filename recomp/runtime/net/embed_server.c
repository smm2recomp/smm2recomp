// The course server inside the app (runtime/net/embed_server.h).
#include "embed_server.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../rt.h"

#ifdef RECOMP_EMBED_SERVER
// core/crates/embed/src/lib.rs
extern uint16_t mmk_embed_start(const char *dir, const char *upstream, const uint8_t *image, size_t image_len,
                                const char *name, char *token_out, size_t token_cap);
// (0.7.20, the same file: MmkEmbedConfig, MmkPackStatus and MmkHubStatus are #[repr(C)] mirrors of these)
typedef struct {
    const char *dir, *name, *feed, *pack_dir, *pack_use;
    const uint8_t *image;
    size_t image_len;
} MmkEmbedConfig;
extern uint16_t mmk_embed_start2(const MmkEmbedConfig *cfg, char *token_out, size_t token_cap);
extern bool mmk_pack_status(EmbedPackStatus *out);
extern bool mmk_pack_configure(uint32_t courses, const char *use);
extern bool mmk_pack_download(bool start);
extern bool mmk_pack_delete(void);
extern bool mmk_hub_status(EmbedHubStatus *out);

// the game's executable as loaded, read-only data up to the end of its data: where the course key table is
static void game_image(const uint8_t **image, size_t *len) {
    const Module *m = &g_modules[0];
    *image = NULL, *len = 0;
    if (g_nmodules > 0 && m->data_off + m->data_size > m->ro_off) {
        *image = (const uint8_t *)(uintptr_t)(m->base + m->ro_off);
        *len = (size_t)(m->data_off + m->data_size - m->ro_off);
    }
}
#endif

bool embed_server_start(const char *data_dir, const char *upstream, const char *name, char *url_out, size_t url_len,
                        char *token_out, size_t token_len) {
#ifdef RECOMP_EMBED_SERVER
    const uint8_t *image;
    size_t image_len;
    game_image(&image, &image_len);
    uint16_t port = mmk_embed_start(data_dir, upstream, image, image_len, name, token_out, token_len);
    if (!port) return false;
    snprintf(url_out, url_len, "http://127.0.0.1:%u", port);
    return true;
#else
    (void)data_dir, (void)upstream, (void)name, (void)url_out, (void)url_len, (void)token_out, (void)token_len;
    return false;
#endif
}

bool embed_server_start2(const EmbedServerConfig *cfg, char *url_out, size_t url_len, char *token_out,
                         size_t token_len) {
#ifdef RECOMP_EMBED_SERVER
    MmkEmbedConfig c = {cfg->dir, cfg->name, cfg->feed, cfg->pack_dir, cfg->pack_use, NULL, 0};
    game_image(&c.image, &c.image_len);
    uint16_t port = mmk_embed_start2(&c, token_out, token_len);
    if (!port) return false;
    snprintf(url_out, url_len, "http://127.0.0.1:%u", port);
    return true;
#else
    (void)cfg, (void)url_out, (void)url_len, (void)token_out, (void)token_len;
    return false;
#endif
}

#ifdef RECOMP_EMBED_SERVER
bool embed_pack_status(EmbedPackStatus *out) { return mmk_pack_status(out); }
bool embed_pack_configure(uint32_t courses, const char *use) { return mmk_pack_configure(courses, use); }
bool embed_pack_download(bool start) { return mmk_pack_download(start); }
bool embed_pack_delete(void) { return mmk_pack_delete(); }
bool embed_hub_status(EmbedHubStatus *out) { return mmk_hub_status(out); }
#else
bool embed_pack_status(EmbedPackStatus *out) { (void)out; return false; }
bool embed_pack_configure(uint32_t courses, const char *use) { (void)courses, (void)use; return false; }
bool embed_pack_download(bool start) { (void)start; return false; }
bool embed_pack_delete(void) { return false; }
bool embed_hub_status(EmbedHubStatus *out) { (void)out; return false; }
#endif

// a server= line in smm2mods.ini (the mods' own settings file): the player chose a server
static bool ini_names_server(void) {
    FILE *f = fopen(getenv("RECOMP_MOD_INI") ? getenv("RECOMP_MOD_INI") : "smm2mods.ini", "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (!found && fgets(line, sizeof line, f)) {
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        found = !strncmp(p, "server", 6) && strchr(p, '=');
    }
    fclose(f);
    return found;
}

void embed_server_boot(void) {
#ifdef RECOMP_EMBED_SERVER
    // (off unless asked for, iOS included: until 2026-12-08 iOS started it with TGRCode's feed here by default; the
    // SMM2 mod starts it itself now, with the course source the player chose - games/smm2/mods/settings.c - and a
    // TGRCode server started here first would have been the one every later start returned)
    const char *mode = getenv("RECOMP_EMBED_SERVER");
    if (!mode || !*mode || !strcmp(mode, "off") || !strcmp(mode, "0")) return;
    if (getenv("RECOMP_MOD_SERVER") || ini_names_server()) {
        LOG("[embed-server] not started: the mods have a server of their own\n");
        return;
    }
    const char *name = getenv("RECOMP_USER_NAME") ? getenv("RECOMP_USER_NAME") : "Player";
    char url[64], token[128];
    if (!embed_server_start("server", strcmp(mode, "local") ? "tgrcode" : NULL, name, url, sizeof url, token,
                            sizeof token)) {
        LOG("[embed-server] didn't start (details above)\n");
        return;
    }
    setenv("RECOMP_MOD_SERVER", url, 1);
    setenv("RECOMP_MOD_TOKEN", token, 1);
    setenv("RECOMP_MOD_100MARIO", "1", 0);
    LOG("[embed-server] the mods use %s (%s)\n", url, strcmp(mode, "local") ? "courses from tgrcode.com/mm2" : "local courses");
#endif
}
