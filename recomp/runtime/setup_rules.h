// The setup screen's (runtime/ui/launcher.mm) rules for the game files: when it lets the player start, and which of
// the chosen sources make the start set the game files up again. Header-only and pure (no file access): launcher.mm
// does the checks and calls these; tools/test_setup_rules.c tests them.
//
// The game files the setup made (<data>/extracted: exefs, romfs, checked as 3.0.3) are enough to build the game code
// again. A version whose game code differs (another GAMELIB_ID: v0.8.0 was the first since v0.6.0) shows the setup
// screen to build it; the sources it was set up from may be gone by then (a folder moved or deleted, an unpacked
// download that was replaced, a launcher.ini left behind with the old program folder, or files put in extracted/ by
// hand with no sources at all). #157: the screen asked for the game files again although they were all there.
#pragma once
#include <stdbool.h>

// Whether the game files can be had for a start: every chosen source passes its check, or the files are already set up
// (in_place: exefs/main is 3.0.3's, romfs and exefs/main.npdm are there).
static inline bool setup_games_ready(int sources, int sources_ok, bool in_place) {
    return in_place || (sources > 0 && sources_ok == sources);
}

// With the files already set up (stamp: setup.json, what they were set up from; empty when it isn't there): whether a
// chosen source makes the start set them up again. One the files weren't set up from does, but only one that can be
// used: one that is gone or unusable leaves the files there as they are (and the game code is built from them).
static inline bool setup_source_redoes_files(bool source_ok, bool in_stamp, bool stamp_empty) {
    return source_ok && !stamp_empty && !in_stamp;
}
