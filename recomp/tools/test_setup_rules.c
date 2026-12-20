// Unit tests for the setup screen's game-file rules (runtime/setup_rules.h): the files already set up in extracted/
// are enough to start (a version that builds its game code again, #157), and a chosen source that is gone doesn't set
// them up again, while a new usable one does.
// usage: make test-setup-rules
#include <stdio.h>

#include "../runtime/setup_rules.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; } } while (0)

static void test_ready(void) {
    // #157: v0.8.0's new game code, the files in extracted/, the sources gone or never chosen
    CHECK("files in place, nothing chosen: ready", setup_games_ready(0, 0, true));
    CHECK("files in place, the chosen folders gone: ready", setup_games_ready(2, 0, true));
    CHECK("files in place, one of two gone: ready", setup_games_ready(2, 1, true));
    // as before
    CHECK("nothing set up, nothing chosen: not ready", !setup_games_ready(0, 0, false));
    CHECK("nothing set up, all chosen usable: ready", setup_games_ready(2, 2, false));
    CHECK("nothing set up, one chosen unusable: not ready", !setup_games_ready(2, 1, false));
    CHECK("files in place, all chosen usable: ready", setup_games_ready(1, 1, true));
}

static void test_redo(void) {
    CHECK("a source the files came from: kept", !setup_source_redoes_files(true, true, false));
    CHECK("a new usable source: set up again", setup_source_redoes_files(true, false, false));
    CHECK("#157: a source that is gone: kept", !setup_source_redoes_files(false, false, false));
    CHECK("gone and in the stamp: kept", !setup_source_redoes_files(false, true, false));
    CHECK("no setup.json (files put there by hand): kept", !setup_source_redoes_files(true, false, true));
}

int main(void) {
    test_ready();
    test_redo();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("setup rules: all passed\n");
    return 0;
}
