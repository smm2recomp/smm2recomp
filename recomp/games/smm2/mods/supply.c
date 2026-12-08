// The course supply in split mode (0.7.20; recomp/docs/course-supply.md, mod.h): which Challenge Modes the settings
// give, and the courses the player's own native play brings in for the hub (harvest).
//
// Harvest makes no request of its own to the service (OWNER_DECISIONS 7: no extra Nextendo requests with the player's
// account in 0.7.20): what the game itself just downloaded or listed, on Nextendo or OCW in split mode
// (supply_rules.h sr_harvest), is copied at once on the game's network worker (its buffers are written over by the
// next request) and handed to the built-in server on a host thread of its own, one request at a time, so the worker
// never waits on the hub. The hub holds the files (PUT /api/remote/<source>/<data_id>/data) and lists the records as
// candidates (POST /api/endless/candidates); a candidate is dealt only once its file is held.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"
#include "hybrid.h"
#include "supply_rules.h"
#include "../../../runtime/net/json.h"

int mod_challenge(void) { return mod_hundred() ? 1 : mod_part() ? 2 : 0; }

bool mod_endless_ours_now(void) { return false; }  // (the entry fallback is not in 0.7.20)

static HyMode mode_now(void) { return (HyMode){mod_hundred(), mod_answers_login(), mod_hybrid(), mod_part()}; }

static const char *source_of(int backend) { return backend == 2 ? "nextendo" : backend == 3 ? "ocw" : NULL; }

// ---- the queue: one host thread sends the jobs in order. Bounded: when the hub is slow, the newest are dropped
// (they are the player's own play: it brings more), never the game made to wait.
#define QUEUE_MAX 24
typedef struct {
    const char *method;
    char path[96];
    void *body;
    size_t len;
    bool json;
} Job;
static Job queue[QUEUE_MAX];
static int q_head, q_count, q_dropped;
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t q_cond = PTHREAD_COND_INITIALIZER;

static void *sender(void *arg) {
    (void)arg;
    srv_quiet_thread();  // (no request bodies in the log: PUT /api/hub/me carries the service's player id)
    for (;;) {
        pthread_mutex_lock(&q_lock);
        while (!q_count) pthread_cond_wait(&q_cond, &q_lock);
        Job j = queue[q_head];
        q_head = (q_head + 1) % QUEUE_MAX, q_count--;
        pthread_mutex_unlock(&q_lock);
        int st = 0;
        Json *r = j.json ? srv_call(j.method, j.path, j.body, &st) : srv_send_bytes(j.method, j.path, j.body, j.len, &st);
        if (st == 501 || st == 404) {
            static bool said;  // (a hub from before 0.7.20's routes: once)
            if (!said) said = true, LOG("[mod] harvest: the built-in server doesn't take courses yet (HTTP %d)\n", st);
        } else if (r && !strncmp(j.path, "/api/remote/", 12)) {
            MLOG("harvest: %s -> %s%s\n", j.path, json_str(json_get(r, "code"), "?"),
                 json_bool(json_get(r, "known"), false) ? " (held already)" : "");
        } else if (r && !strcmp(j.path, "/api/endless/candidates")) {
            MLOG("harvest: candidates: %d new, %d known\n", (int)json_num(json_get(r, "accepted"), 0),
                 (int)json_num(json_get(r, "known"), 0));
        }
        json_free(r);
        free(j.body);
    }
    return NULL;
}

static void sender_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, sender, NULL) == 0) pthread_detach(t);
}

static void enqueue(const char *method, const char *path, void *body, size_t len, bool json) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, sender_start);
    pthread_mutex_lock(&q_lock);
    if (q_count == QUEUE_MAX) {
        if (!q_dropped++) LOG("[mod] harvest: the built-in server is behind; some of this play isn't kept\n");
        pthread_mutex_unlock(&q_lock);
        free(body);
        return;
    }
    Job *j = &queue[(q_head + q_count++) % QUEUE_MAX];
    j->method = method, j->len = len, j->body = body, j->json = json;
    snprintf(j->path, sizeof j->path, "%s", path);
    pthread_cond_signal(&q_cond);
    pthread_mutex_unlock(&q_lock);
}

// ---- files

// The ids sent this session (the game downloads a course again on a retry or a replay: sent once)
#define SENT_MAX 256
static uint32_t sent[SENT_MAX];
static int nsent;
static bool sent_before(uint32_t id) {  // (q_lock held)
    for (int i = 0; i < nsent && i < SENT_MAX; i++)
        if (sent[i] == id) return true;
    sent[nsent++ % SENT_MAX] = id;
    return false;
}

void supply_harvest_file(uint64_t data_id, const void *file, size_t len) {
    int backend = mod_hy_backend();
    const char *src = source_of(backend);
    // (the game's encrypted course file, or a plain body: anything else is not a course)
    if (!file || !data_id || data_id > 0xffffffffu || (len != 0x5c000 && len != 0x5bfc0)) return;
    if (!src || !sr_harvest(backend, mode_now())) return;
    pthread_mutex_lock(&q_lock);
    bool again = sent_before((uint32_t)data_id);
    pthread_mutex_unlock(&q_lock);
    if (again) return;
    void *copy = malloc(len);
    if (!copy) return;
    memcpy(copy, file, len);
    char path[96];
    snprintf(path, sizeof path, "/api/remote/%s/%llu/data", src, (unsigned long long)data_id);
    enqueue("PUT", path, copy, len, false);
}

// ---- lists: the CourseInfo records the game's converter wrote (endless.c fill_course writes the same layout)

#define COURSE_ENTRY 0x548

static void utf16_utf8(uint64_t buf, uint32_t cap, char *out, size_t n) {
    size_t k = 0;
    for (uint32_t i = 0; buf && i < cap && i < 256; i++) {
        uint32_t ch = *(volatile uint16_t *)(uintptr_t)(buf + 2 * i);
        if (!ch) break;
        if (ch < 0x80 && k + 1 < n) out[k++] = (char)ch;
        else if (ch < 0x800 && k + 2 < n) out[k++] = (char)(0xC0 | ch >> 6), out[k++] = (char)(0x80 | (ch & 0x3F));
        else if (ch >= 0x800 && k + 3 < n)
            out[k++] = (char)(0xE0 | ch >> 12), out[k++] = (char)(0x80 | (ch >> 6 & 0x3F)), out[k++] = (char)(0x80 | (ch & 0x3F));
    }
    out[k] = 0;
}

static void json_esc(const char *s, char *out, size_t n) {
    size_t k = 0;
    for (; *s && k + 7 < n; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') out[k++] = '\\', out[k++] = (char)ch;
        else if (ch < 0x20) k += (size_t)snprintf(out + k, n - k, "\\u%04x", ch);
        else out[k++] = (char)ch;
    }
    out[k] = 0;
}

// A NEX DateTime (year << 26 | month << 22 | day << 17 | hour << 12 | minute << 6 | second) as Unix seconds; 0 if it
// isn't one
static uint64_t nex_time(uint64_t v) {
    int y = (int)(v >> 26), mo = (int)(v >> 22 & 15), d = (int)(v >> 17 & 31), h = (int)(v >> 12 & 31),
        mi = (int)(v >> 6 & 63), s = (int)(v & 63);
    if (y < 2019 || y > 2100 || mo < 1 || mo > 12 || d < 1) return 0;
    // (days from the civil date: Howard Hinnant's algorithm)
    int yy = y - (mo <= 2);
    int era = yy / 400, yoe = yy - era * 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long days = (long)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return (uint64_t)(days * 86400 + h * 3600 + mi * 60 + s);
}

void supply_harvest_list(uint64_t ring, int count, int searched_d) {
    int backend = mod_hy_backend();
    const char *src = source_of(backend);
    if (!ring || !src || !sr_harvest(backend, mode_now())) return;
    uint64_t entries = g64(ring);
    uint32_t cap = g32(ring + 8), head = g32(ring + 0xc), n = g32(ring + 0x10);
    if (!entries || !cap || !n) return;
    if (n > cap) n = cap;
    if (count >= 0 && n > (uint32_t)count) n = (uint32_t)count;
    size_t size = 512 + (size_t)n * 640, k = 0;
    char *body = malloc(size);
    if (!body) return;
    k += (size_t)snprintf(body + k, size - k, "{\"source\":\"%s\",\"courses\":[", src);
    uint32_t listed = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t e = entries + (uint64_t)COURSE_ENTRY * ((head + i) % cap);
        uint64_t id = g64(e);
        if (!id || id > 0xffffffffu) continue;
        char code[32], name[200], ename[400], ecode[64];
        utf16_utf8(g64(e + 0x10), g32(e + 0x18), code, sizeof code);
        utf16_utf8(g64(e + 0x40), g32(e + 0x48), name, sizeof name);
        json_esc(code, ecode, sizeof ecode), json_esc(name, ename, sizeof ename);
        uint32_t plays = g32(e + 0x1a8), attempts = g32(e + 0x1ac), clears = g32(e + 0x1b4), likes = g32(e + 0x1c4);
        uint32_t cls = g32(e + 0x180);
        uint8_t style = g8(e + 0x170), theme = g8(e + 0x171);
        // (the maker's name isn't in the record: the game asks GetUsers for it next; the hub reads it from the file)
        k += (size_t)snprintf(body + k, size - k,
                              "%s{\"data_id\":%llu,\"code\":\"%s\",\"name\":\"%s\",\"maker\":\"\",\"maker_pid\":\"%llu\","
                              "\"style\":%u,\"theme\":%u,\"class\":%d,\"searched_d\":%d,\"plays\":%u,\"clears\":%u,"
                              "\"attempts\":%u,\"likes\":%u,\"boos\":0,\"uploaded\":%llu}",
                              listed ? "," : "", (unsigned long long)id, ecode, ename,
                              (unsigned long long)g64(e + 0x30), style < 5 ? style : 0, theme, cls < 4 ? (int)cls : -1,
                              searched_d >= 0 && searched_d < 4 ? searched_d : -1, plays, clears, attempts, likes,
                              (unsigned long long)nex_time(g64(e + 0x178)));
        listed++;
        if (k + 700 > size) break;
    }
    snprintf(body + k, size - k, "]}");
    if (!listed) { free(body); return; }
    enqueue("POST", "/api/endless/candidates", body, strlen(body), true);
}

// ---- the service's player id, for the hub's own-course exclusion (never logged: the sender is quiet, the id is in
// the body only)
void supply_note_service_pid(int backend, uint64_t pid) {
    static uint64_t noted;
    const char *src = source_of(backend);
    if (!pid || !src || !mod_part() || pid == noted) return;
    noted = pid;
    char *body = malloc(96);
    if (!body) return;
    snprintf(body, 96, "{\"service\":\"%s\",\"pid\":\"%llu\"}", src, (unsigned long long)pid);
    enqueue("PUT", "/api/hub/me", body, strlen(body), true);
}
