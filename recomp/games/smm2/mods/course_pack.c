// The optional offline course pack's rows (0.7.20; runtime/game_rows.h GameCoursePack, recomp/docs/course-supply.md):
// the game side of the first-start page's "OFFLINE COURSES (OPTIONAL)" and the Online tab's "OFFLINE COURSES", from
// the built-in server's pack (runtime/net/embed_server.h embed_pack_*) and supply_rules.h's texts; course_pack= /
// course_pack_use= in smm2mods.ini; the download paused while the app is in the background and resumed after; free
// space before a download (plat_free_bytes); iOS backup exclusion of coursepack/ and server/cache/.
// WP0 skeleton: no pack yet (game_course_pack false: no rows drawn); WP7 fills these in.
#include <stdbool.h>

#include "../../../runtime/game_rows.h"
#include "supply_rules.h"

bool game_course_pack(GameCoursePack *out) { (void)out; return false; }  // (TODO WP7)
void game_course_pack_set(int size, int use) { (void)size, (void)use; }  // (TODO WP7)
void game_course_pack_download(bool start) { (void)start; }              // (TODO WP7)
void game_course_pack_delete(void) {}                                     // (TODO WP7)
