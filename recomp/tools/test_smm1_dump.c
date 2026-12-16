// Unit tests for the SMM1 (Wii U) dump checks the setup screen and the iPhone build share (runtime/smm1_dump.h): a
// decrypted title is found, and a folder with only an encrypted disc image (.wux / .wud) is told apart. Temp folders
// with an empty dummy .wux and a made-up meta.xml only: no game files.
// usage: make test-smm1-dump
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../runtime/smm1_dump.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; } } while (0)

static char g_root[256];

static const char *path(const char *rel) {
    static char p[4][512];
    static int i;
    i = (i + 1) % 4;
    snprintf(p[i], sizeof p[i], "%s/%s", g_root, rel);
    return p[i];
}
static void mkdirs(const char *rel) {
    char p[512];
    snprintf(p, sizeof p, "%s", path(rel));
    for (char *s = p + strlen(g_root) + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; }
    mkdir(p, 0755);
}
static void write_file(const char *rel, const char *text) {
    FILE *f = fopen(path(rel), "wb");
    if (f) { fputs(text, f); fclose(f); }
}
static void title(const char *rel, const char *id, int version) {  // meta/meta.xml and content/, as a decrypted title
    char d[300], x[600];
    snprintf(d, sizeof d, "%s/content", rel), mkdirs(d);
    snprintf(d, sizeof d, "%s/meta", rel), mkdirs(d);
    snprintf(x, sizeof x,
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<menu type=\"complex\" access=\"777\">\n"
             "  <title_version type=\"unsignedInt\" length=\"4\">%d</title_version>\n"
             "  <title_id type=\"hexBinary\" length=\"8\">%s</title_id>\n</menu>\n",
             version, id);
    snprintf(d, sizeof d, "%s/meta/meta.xml", rel), write_file(d, x);
}

static void test_names(void) {
    CHECK("wux", smm1_disc_image_name("game.wux"));
    CHECK("wud", smm1_disc_image_name("game.wud"));
    CHECK("any case", smm1_disc_image_name("GAME.WUX") && smm1_disc_image_name("Game.WuD"));
    CHECK("not another extension", !smm1_disc_image_name("game.wua") && !smm1_disc_image_name("game.wux.txt"));
    CHECK("not just the extension", !smm1_disc_image_name(".wux") && !smm1_disc_image_name("wux"));
}

static void test_disc_image(void) {
    mkdirs("disc");
    write_file("disc/Super Mario Maker.wux", "");
    CHECK("disc image: no title", smm1_title_version(path("disc")) < 0);
    CHECK("disc image found", smm1_has_disc_image(path("disc"), 3));
    CHECK("the .wux itself chosen", smm1_has_disc_image(path("disc/Super Mario Maker.wux"), 3));
    mkdirs("deep/a/b/c");
    write_file("deep/a/b/c/game.WUD", "");
    CHECK("three folders down: found", smm1_has_disc_image(path("deep"), 3));
    CHECK("a scan of two folders down doesn't reach it",!smm1_has_disc_image(path("deep"), 2));
    mkdirs("empty");
    CHECK("empty folder: nothing", !smm1_has_disc_image(path("empty"), 3));
    mkdirs("dirname/backup.wux");
    CHECK("a folder named .wux is not one", !smm1_has_disc_image(path("dirname"), 3));
    CHECK("missing: nothing", !smm1_has_disc_image(path("nope"), 3));
}

static void test_titles(void) {
    title("dump/base", "000500001018DC00", 0);
    title("dump/update", "0005000e1018dc00", 208);
    CHECK("base game", smm1_title_version(path("dump/base")) == 0);
    CHECK("update, lower case id", smm1_title_version(path("dump/update")) == 208);
    title("other", "0005000010101D00", 16);
    CHECK("another game's title is not one", smm1_title_version(path("other")) < 0);
    mkdirs("nocontent/meta");
    write_file("nocontent/meta/meta.xml", "<title_id type=\"hexBinary\" length=\"8\">000500001018DC00</title_id>");
    CHECK("no content/: not one", smm1_title_version(path("nocontent")) < 0);
    CHECK("a folder of titles has no disc image", !smm1_has_disc_image(path("dump"), 3));
}

int main(void) {
    snprintf(g_root, sizeof g_root, "%s/test_smm1_dump.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 1; }
    test_names();
    test_disc_image();
    test_titles();
    char cmd[400];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd) != 0) printf("couldn't remove %s\n", g_root);
    if (failures) { printf("%d failed\n", failures); return 1; }
    printf("smm1 dump: all passed\n");
    return 0;
}
