// The course supply's pure rules on the mod's side (supply_rules.h): the pack's sizes, settings and texts, the
// CHALLENGE COURSES line and the notices (WP7); harvest (WP1).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "supply_rules.h"

const unsigned sr_pack_sizes[SR_PACK_SIZES] = {0, 1000, 5000, 10000, 25000, 50000};

// "10,000": thousands with commas (the players' own numbers, as the rows show them)
static void commas(uint64_t v, char *out, size_t cap) {
    char digits[24];
    int n = snprintf(digits, sizeof digits, "%llu", (unsigned long long)v), o = 0;
    for (int i = 0; i < n && o + 2 < (int)cap; i++) {
        if (i && (n - i) % 3 == 0) out[o++] = ',';
        out[o++] = digits[i];
    }
    if (cap) out[o < (int)cap ? o : (int)cap - 1] = 0;
}

// Whole decimal MB, rounded, at least 1 for anything there is (as a phone's storage screen counts them)
static uint64_t mb(uint64_t bytes) {
    uint64_t m = (bytes + 500000) / 1000000;
    return m ? m : bytes ? 1 : 0;
}

int sr_pack_size_index(const char *ini) {
    if (!ini || !*ini) return 0;
    char *end;
    unsigned long v = strtoul(ini, &end, 10);
    if (*end || end == ini) return 0;  // ("none", "bogus": none)
    if (v == 0) return 0;
    int best = 1;  // (anything below the smallest size: the smallest - the player asked for a pack)
    for (int i = 1; i < SR_PACK_SIZES; i++)
        if (sr_pack_sizes[i] <= v) best = i;
    return best;
}

const char *sr_pack_size_value(int index) {
    static const char *const values[SR_PACK_SIZES] = {"none", "1000", "5000", "10000", "25000", "50000"};
    return index > 0 && index < SR_PACK_SIZES ? values[index] : "none";
}

void sr_pack_size_label(int index, unsigned bytes_per_course, char *out, size_t cap) {
    if (index <= 0 || index >= SR_PACK_SIZES) { snprintf(out, cap, "None"); return; }
    uint64_t bpc = bytes_per_course ? bytes_per_course : SR_PACK_BYTES_EST;
    char n[24];
    commas(sr_pack_sizes[index], n, sizeof n);
    snprintf(out, cap, "%s courses (about %llu MB)", n, (unsigned long long)mb(bpc * sr_pack_sizes[index]));
}

int sr_pack_use(const char *ini) { return ini && !strcmp(ini, "never") ? 1 : 0; }

int sr_smm1_use(const char *ini) {
    if (ini && !strcmp(ini, "archive")) return 1;
    if (ini && !strcmp(ini, "mix")) return 2;
    return 0;
}

const char *sr_smm1_use_value(int use) { return use == 1 ? "archive" : use == 2 ? "mix" : "off"; }

const char *sr_smm1_feed(int use, const char *feed, char *out, size_t cap) {
    if (use == 1 || use == 2) snprintf(out, cap, "smm1=%s;%s", sr_smm1_use_value(use), feed ? feed : "");
    else snprintf(out, cap, "%s", feed ? feed : "");
    return out;
}

const char *sr_pack_use_value(int use) { return use == 1 ? "never" : "fallback"; }

int sr_pack_percent(unsigned have, unsigned want) {
    if (!want) return 0;
    return have >= want ? 100 : (int)((uint64_t)have * 100 / want);
}

void sr_pack_status_text(int state, unsigned have, unsigned want, uint64_t bytes, const char *error, char *out,
                         size_t cap) {
    char n[24];
    switch (state) {
    case EMBED_PACK_PLANNED: snprintf(out, cap, "Not downloaded yet"); break;
    case EMBED_PACK_DOWNLOADING: snprintf(out, cap, "Downloading %d%%", sr_pack_percent(have, want)); break;
    case EMBED_PACK_PAUSED: snprintf(out, cap, "Paused at %d%%", sr_pack_percent(have, want)); break;
    case EMBED_PACK_READY:
        commas(have, n, sizeof n);
        snprintf(out, cap, "Ready, %s courses, %llu MB", n, (unsigned long long)mb(bytes));
        break;
    case EMBED_PACK_ERROR: snprintf(out, cap, "Stopped: %s", error && *error ? error : "an error"); break;
    case EMBED_PACK_MISSING: snprintf(out, cap, "Not there any more"); break;
    default: snprintf(out, cap, "None"); break;
    }
}

bool sr_pack_space_ok(unsigned want, unsigned have, unsigned bytes_per_course, uint64_t free_bytes,
                      uint64_t *need_out) {
    uint64_t bpc = bytes_per_course ? bytes_per_course : SR_PACK_BYTES_EST;
    uint64_t need = want > have ? (uint64_t)(want - have) * bpc + SR_PACK_SPARE : 0;
    if (need_out) *need_out = need;
    return !need || !free_bytes || free_bytes >= need;
}

void sr_space_text(uint64_t need, uint64_t free_bytes, char *out, size_t cap) {
    snprintf(out, cap, "Not enough free space (needs %llu MB, %llu MB free).", (unsigned long long)mb(need),
             (unsigned long long)(free_bytes / 1000000));
}

void sr_refused_status(const char *status, unsigned refused, char *out, size_t cap) {
    char n[24];
    commas(refused, n, sizeof n);
    snprintf(out, cap, "%s. No room for %s", status ? status : "", n);
}

const char *sr_feed_name(const char *feed) {
    if (feed && !strncmp(feed, "smm1=archive;", 13)) return "The SMM1 archive";
    if (feed && !strncmp(feed, "smm1=mix;", 9)) feed += 9;  // (mixed: the service's name; the archive has its notice)
    if (!feed || !*feed) return "This device";
    if (!strncmp(feed, "ocw:", 4) || !strcmp(feed, "ocw")) return "OpenCourse World";
    if (!strcmp(feed, "tgrcode")) return "TGRCode";
    return "Your service";
}

void sr_supply_text(const char *feed, int feed_state, unsigned ready, unsigned pack, char *out, size_t cap) {
    const char *name = sr_feed_name(feed);
    bool none = !feed || !*feed;
    if (ready)  // (the service's courses come first wherever there are some: say how many)
        snprintf(out, cap, "%s%s: %u ready", name, feed_state == EMBED_FEED_SLOW ? " (slow)" : feed_state ==
                 EMBED_FEED_DOWN ? " (not answering)" : "", ready);
    else if (!none && feed_state == EMBED_FEED_DOWN)
        snprintf(out, cap, pack ? "Not answering: course pack" : "Not answering");
    else if (pack) snprintf(out, cap, "Course pack: %u ready", pack);
    else if (none) snprintf(out, cap, "No courses yet");
    else snprintf(out, cap, "%s: none ready yet", name);
}

bool sr_notice_due(uint64_t now_s, uint64_t *last_s) {
    if (*last_s && now_s - *last_s < SR_NOTICE_EVERY_S) return false;
    *last_s = now_s ? now_s : 1;  // (0 is "never": a clock at 0 still counts as a notice shown)
    return true;
}

void sr_down_notice(const char *feed, bool pack, char *out, size_t cap) {
    const char *name = sr_feed_name(feed);
    if (feed && !strncmp(feed, "smm1=archive;", 13)) {
        snprintf(out, cap, "The SMM1 archive isn't answering, so 100 Mario plays SMM2 courses for now.");
        return;
    }
    if (pack) snprintf(out, cap, "%s isn't answering, so 100 Mario plays courses from your course pack.", name);
    else snprintf(out, cap, "%s isn't answering, so 100 Mario plays the courses already on this device.", name);
}

void sr_ready_notice(unsigned have, uint64_t bytes, char *out, size_t cap) {
    char n[24];
    commas(have, n, sizeof n);
    snprintf(out, cap, "Course pack ready: %s courses (%llu MB).", n, (unsigned long long)mb(bytes));
}

bool sr_split_notice_due(int challenge, const char *ruleset, const char *shown) {
    return challenge == 2 && ruleset && !strcmp(ruleset, "hundred") && !(shown && !strcmp(shown, "shown"));
}

// (WP1) Only the services' own play: on ours or in hybrid every course came from the hub already, and local-nex is
// the test server, whose courses are no one's.
bool sr_harvest(int backend, HyMode m) { return m.part && !m.world && backend == 2; }  // (2: ocw)
