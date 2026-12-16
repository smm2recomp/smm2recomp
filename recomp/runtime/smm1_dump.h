// The SMM1 (Wii U) dump the player chose on the setup screen (the SMM1 mods: 100 Mario, the costumes; #88), as the
// setup screen (runtime/ui/launcher.mm) and the Mac app's iPhone build (runtime/iosbuild.c) look at it. A decrypted
// title is a folder with meta/meta.xml naming Super Mario Maker's title id next to content/ (as
// games/smm2/mods/smm1/smm1_data.c finds them). An encrypted disc image (.wux / .wud) is not one: when the folder has
// one and no title, the player is told to decrypt it to a folder first. Header-only, C and C++ (tools/test_smm1_dump.c).
#pragma once
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SMM1_DISC_IMAGE_TEXT "an encrypted Wii U disc image: decrypt it to a folder (code, content, meta), then choose that folder"

// dir/meta/meta.xml names Super Mario Maker (base game, update or DLC id) and dir/content is a folder: its
// title_version (0 when it has none), else -1
static inline int smm1_title_version(const char *dir) {
    char p[1200];
    struct stat st;
    snprintf(p, sizeof p, "%s/content", dir);
    if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    snprintf(p, sizeof p, "%s/meta/meta.xml", dir);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    char x[8192];
    size_t n = fread(x, 1, sizeof x - 1, f);
    fclose(f);
    x[n] = 0;
    char *t = strstr(x, "<title_id");
    if (!t || !(t = strchr(t, '>')) || strlen(t + 1) < 16) return -1;
    char id[9] = {0};
    for (int i = 0; i < 8; i++) id[i] = (char)(t[9 + i] >= 'a' && t[9 + i] <= 'f' ? t[9 + i] - 32 : t[9 + i]);
    if (strcmp(id, "1018DC00") && strcmp(id, "1018DD00") && strcmp(id, "1014B700")) return -1;
    char *v = strstr(x, "<title_version");
    return v && (v = strchr(v, '>')) ? atoi(v + 1) : 0;
}

// a file name ending in .wux or .wud (any case)
static inline bool smm1_disc_image_name(const char *name) {
    size_t n = strlen(name);
    if (n < 5 || name[n - 4] != '.' || (name[n - 3] | 32) != 'w') return false;
    char a = (char)(name[n - 2] | 32), b = (char)(name[n - 1] | 32);
    return (a == 'u' && b == 'x') || (a == 'u' && b == 'd');
}

// A .wux / .wud file at path (when it is one) or in it, down to depth folders below (as the title scans go). Only the
// names are looked at; called when no title was found, so a folder of titles never pays for it.
static inline bool smm1_has_disc_image(const char *path, int depth) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    if (S_ISREG(st.st_mode)) return smm1_disc_image_name(path);
    if (!S_ISDIR(st.st_mode)) return false;
    DIR *d = opendir(path);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char sub[1200];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        if (stat(sub, &st) != 0) continue;
        if (S_ISREG(st.st_mode)) found = smm1_disc_image_name(e->d_name);
        else if (S_ISDIR(st.st_mode) && depth > 0) found = smm1_has_disc_image(sub, depth - 1);
    }
    closedir(d);
    return found;
}
