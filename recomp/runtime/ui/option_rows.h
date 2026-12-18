// Settings pages as one column of option rows (runtime/ui/option_rows.mm). A row: its name (sentence case, wrapped,
// never cut short), its control on the right (a switch, segments, ◀ value ▶, a value, ›), and under the name a
// one-line hint (opt_hint, or the description's first sentence when that is short), with a tag in front of it when the
// setting needs something to apply (opt_tag: "Restart"). The full description opens under the row: tap / click the
// row's text (again to close), or with a controller / the keyboard on the selected row. Only the control changes the
// value by touch or mouse; A / Enter changes the selected row, left / right step it. Rows that are actions (buttons,
// text fields, radio rows) act on a tap anywhere.
//
//   opt_begin("##gameplay", scale);
//   opt_section("Difficulty");
//   opt_hint("Any hit defeats Link.");
//   if (opt_toggle("One-hit KO", &g_settings.diff_ohko, false, "Any hit defeats Link, whatever his hearts.")) ...
//   opt_end();
#pragma once
#include <stddef.h>

void opt_begin(const char *id, float scale);
// (runtime/ui/menu.mm) right after a scrolling page's BeginChild: iOS's rubber band and momentum for it on a touch screen
void menu_scroll_child(void);
void opt_section(const char *title);
// the next row's one-line hint (else the description's first sentence, when short) and its tag ("Restart": the change
// needs the game restarted; "Next course"...), drawn in front of the hint
void opt_hint(const char *hint);
void opt_tag(const char *tag);
bool opt_toggle(const char *label, bool *v, bool def, const char *desc);
// one of several: segments when they fit beside (or under) the name, else ◀ value ▶. wrap: past the last value back to
// the first (and the other way); false: stops at the ends
bool opt_choice(const char *label, int *v, const char *const *names, int n, int def, const char *desc, bool wrap = true);
// steps of `step` between lo and hi; fmt formats the value (e.g. "%gx")
bool opt_slider(const char *label, float *v, float lo, float hi, float step, float def, const char *fmt, const char *desc);
// whole numbers lo..hi in steps of `step` (holding left / right speeds up); fmt formats it (e.g. "%d rupees"), lo_name
// (if given) is shown for lo instead (e.g. "Any")
bool opt_int(const char *label, int *v, int lo, int hi, int step, int def, const char *fmt, const char *desc,
             const char *lo_name = NULL);
// an action: true when activated
bool opt_button(const char *label, const char *desc);
// one of a set of choices (a ring on the right, filled when selected); true when chosen
bool opt_radio(const char *label, bool selected, const char *desc);
// an action / item row with a value on the right; true when activated. (upper: kept for the callers; labels are as
// written now)
bool opt_action(const char *label, const char *value, const char *desc, bool upper = true);
// text: the value shown on the right (hint when empty); A / click turns the row into a text field (the on-screen
// keyboard with a controller). True when Enter / the keyboard confirmed a change.
bool opt_text(const char *label, char *buf, size_t cap, const char *hint, const char *desc);
// that text row is being edited (its buffer is the user's: don't overwrite it)
bool opt_text_editing(const char *label);
// the next row is shown greyed out and can't be changed (e.g. forced by the seed)
void opt_disable_next(void);
// rows after this sit one step in (+1) or back out (-1): options that belong to the row above
void opt_indent(int step);
void opt_end(void);
// the next page's first row takes the controller's cursor (Down on the tab bar: ImGui's own pick across the nested
// panes was unreliable - some tabs went to a row further down, some nowhere). Cleared by the next opt_begin / call.
void opt_focus_first(bool on);
// touch (a finger last; the iPhone / iPad): taller rows, bigger targets. min_row_px: the least height of a row in
// pixels (44 pt on the device: menu.mm works it out from the screen's density)
void opt_touch(bool on, float min_row_px = 0);
// text a row's hint / description wraps into: a sentence that ends before `max` characters, or NULL (tests: the
// first sentence of a long description makes the hint only when it is short)
const char *opt_first_sentence(const char *desc, char *out, size_t cap, size_t max);
