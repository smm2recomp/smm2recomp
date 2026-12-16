// Tests for the backends in runtime/net/netcfg.c (routing, destinations, the retired nextendo setting) and the local
// ID token (runtime/net/token.c); runtime/services/ssl.c is linked too, so it builds on its own. netcfg reads its
// settings once, so every case runs in a child process of its own, which sets the environment first. Run by
// tools/test_net.sh.
// Usage: test_netcfg <case>...
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../runtime/net/json.h"
#include "../runtime/net/netcfg.h"
#include "../runtime/net/token.h"

// what netcfg.c / token.c / ssl.c need from the runtime. LOG is rt_log here: it also keeps everything in logbuf.
static char logbuf[65536];
static size_t loglen;
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    va_start(ap, fmt);
    if (loglen < sizeof logbuf) loglen += (size_t)vsnprintf(logbuf + loglen, sizeof logbuf - loglen, fmt, ap);
    va_end(ap);
}
bool game_net_config(const char *key, char *out, size_t cap) { (void)key, (void)out, (void)cap; return false; }
void game_net_config_set(const char *key, const char *val) { (void)key, (void)val; }
// ssl.c's service side is not exercised here (only linked)
typedef struct Service Service;
typedef struct IpcResp IpcResp;
typedef struct BsdSock BsdSock;
Service *service_new(const char *name, void *h, void *state) { (void)name, (void)h, (void)state; return NULL; }
void ipc_return_object(IpcResp *resp, Service *s) { (void)resp, (void)s; }
BsdSock *bsd_sock_ref(int fd) { (void)fd; return NULL; }
void bsd_sock_unref(BsdSock *s) { (void)s; }
uint32_t bsd_sock_peer_ip(BsdSock *s) { (void)s; return 0; }
int bsd_sock_send(BsdSock *s, const void *d, size_t n) { (void)s, (void)d, (void)n; return -2; }
int bsd_sock_recv(BsdSock *s, void *d, size_t n) { (void)s, (void)d, (void)n; return -2; }
int bsd_sock_wait(BsdSock *s, bool w, int ms) { (void)s, (void)w, (void)ms; return -1; }
uint64_t plat_now_ns(void) { return 0; }

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL %s: ", __func__); printf(__VA_ARGS__); printf("\n"); failures++; return; } } while (0)

#define PUBLIC 0x33b21dc2u  // 51.178.29.194 (Nextendo's old game server: reachable under no backend now)

static bool resolves(const char *name, uint32_t want) {
    uint32_t ip = 0;
    return net_resolve(name, &ip) && ip == want;
}

// ---- backends and routing ----

static void ours_default_untouched(void) {  // the default asks nothing, resolves nothing, reaches nothing
    uint32_t ip;
    CHECK(net_backend() == NET_BACKEND_OURS, "backend %d", net_backend());
    CHECK(!net_real_sockets(), "real sockets");
    CHECK(!net_backend_retired(), "retired %s", net_backend_retired());
    CHECK(!net_resolve("g22306d00-lp1.s.n.srv.nintendo.net", &ip), "a Nintendo name resolved");
    CHECK(!net_dest_allowed(PUBLIC) && !net_dest_allowed_udp(PUBLIC) && !net_dest_allowed(0x7f000001), "a destination allowed");
}

// backend=nextendo saved while Nextendo Network was offered (it shut down for good, #152): ours, said once, nothing
// of it resolves or is reachable, and it is no choice any more
static void nextendo_retired_falls_back(void) {
    setenv("RECOMP_NET_BACKEND", "nextendo", 1);
    uint32_t ip;
    CHECK(net_backend() == NET_BACKEND_OURS, "backend %d", net_backend());
    CHECK(net_backend_setting() == NET_BACKEND_OURS, "setting %d", net_backend_setting());
    CHECK(net_backend_retired() && !strcmp(net_backend_retired(), "nextendo"), "retired %s",
          net_backend_retired() ? net_backend_retired() : "(null)");
    CHECK(!net_backend_restart_needed(), "a restart asked for");
    CHECK(!net_real_sockets(), "real sockets");
    CHECK(!net_resolve("g22306d00-lp1.s.n.srv.nintendo.net", &ip) && !net_resolve("nncs2-%.n.n.srv.nintendo.net", &ip),
          "resolved");
    CHECK(!net_dest_allowed(PUBLIC) && !net_dest_allowed_udp(0xcb007105), "a destination allowed");
    CHECK(strstr(logbuf, "[net] backend nextendo: Nextendo Network has shut down (issue #152); using our server"), "log");
    const NetBackendOption *o;
    int n = net_backend_options(&o);
    CHECK(n == NET_BACKEND_COUNT && n == 3, "options %d", n);
    for (int i = 0; i < n; i++) {
        CHECK(o[i].id == (NetBackend)i, "option %d is backend %d", i, o[i].id);
        CHECK(strcmp(o[i].key, "nextendo") && !strstr(o[i].label, "Nextendo") && !strstr(o[i].desc, "Nextendo"),
              "option %d still Nextendo's", i);
    }
    CHECK(!strcmp(net_backend_key(NET_BACKEND_OCW), "ocw") && !strcmp(o[NET_BACKEND_OCW].key, "ocw"), "ocw's key");
    CHECK(!strcmp(net_backend_key((NetBackend)3), "?"), "a fourth backend");
    // choosing a service replaces the retired setting: nothing of it is left to say
    CHECK(net_backend_select(NET_BACKEND_OCW), "ocw refused");
    CHECK(!net_backend_retired() && net_backend_setting() == NET_BACKEND_OCW && net_backend_restart_needed(),
          "after choosing ocw");
    CHECK(!net_backend_select((NetBackend)3) && !net_backend_select((NetBackend)-1), "no such backend selected");
}

static void local_nex_routes(void) {  // the game's hosts -> the local test server, nothing else
    setenv("RECOMP_NET_BACKEND", "local-nex", 1);
    setenv("RECOMP_NET_TEST_SERVER", "127.0.0.1:44300", 1);
    uint32_t ip;
    CHECK(net_backend() == NET_BACKEND_LOCAL_NEX, "backend %d", net_backend());
    CHECK(net_real_sockets(), "no real sockets");
    CHECK(resolves("g22306d00-lp1.s.n.srv.nintendo.net", 0x7f000001), "game server");
    CHECK(resolves("nncs2-%.n.n.srv.nintendo.net", 0x7f000001), "nncs2-%%");
    CHECK(resolves("api.accounts.nintendo.com", 0x7f000001), "*.nintendo.com");
    CHECK(!net_resolve("www.google.com", &ip), "www.google.com resolved");
    CHECK(!net_resolve("nintendo.net.evil.test", &ip), "a look-alike resolved");
    CHECK(net_dest_allowed(0x7f000001) && net_dest_allowed_udp(0x7f000001), "loopback refused");
    CHECK(!net_dest_allowed(PUBLIC) && !net_dest_allowed_udp(0xcb007105), "a public address allowed");
    CHECK(net_dest_port(0x7f000001, 443) == 44300, "port %u", net_dest_port(0x7f000001, 443));
    CHECK(net_tls_trust() == NET_TRUST_LOCAL_CA, "trust %d", net_tls_trust());
    const NetBackendOption *o;
    net_backend_options(&o);
    CHECK(o[NET_BACKEND_LOCAL_NEX].available, "local-nex not offered with nex_test_server set");
}

static void local_nex_hosts_local_only(void) {  // net_hosts= stays local-only; it comes first
    setenv("RECOMP_NET_BACKEND", "local-nex", 1);
    setenv("RECOMP_NET_HOSTS", "evil.test=8.8.8.8;dev.test=192.168.1.5;g22306d00-lp1.s.n.srv.nintendo.net=10.0.0.7", 1);
    uint32_t ip;
    CHECK(!net_resolve("evil.test", &ip), "a public net_hosts entry resolved");
    CHECK(resolves("dev.test", 0xc0a80105), "dev.test");
    CHECK(resolves("g22306d00-lp1.s.n.srv.nintendo.net", 0x0a000007), "net_hosts is not first");
    CHECK(resolves("nncs1-lp1.n.n.srv.nintendo.net", 0x7f000001), "the test server after it");
    CHECK(net_dest_allowed(0xc0a80105) && !net_dest_allowed(0x08080808), "destinations");
    const NetBackendOption *o;
    net_backend_options(&o);
    CHECK(!o[NET_BACKEND_LOCAL_NEX].available, "local-nex offered without nex_test_server");
}

// ---- the ID token (local-nex: the local account's, HS256) ----

static size_t b64url_dec(const char *s, size_t n, uint8_t *out) {
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
              : c == '-' ? 62 : c == '_' ? 63 : -1;
        if (v < 0) return 0;
        acc = acc << 6 | (uint32_t)v, bits += 6;
        if (bits >= 8) out[o++] = (uint8_t)(acc >> (bits -= 8));
    }
    return o;
}

static void id_token_local(void) {
    setenv("RECOMP_NET_BACKEND", "local-nex", 1);
    char tok[2048];
    size_t n = net_id_token(tok, sizeof tok);
    CHECK(n > 0 && n < 2048 && strlen(tok) == n, "length %zu", n);
    char *d1 = strchr(tok, '.'), *d2 = d1 ? strchr(d1 + 1, '.') : NULL;
    CHECK(d1 && d2 && !strchr(d2 + 1, '.'), "not three parts");
    static uint8_t hdr[512], cl[2048];
    size_t hn = b64url_dec(tok, (size_t)(d1 - tok), hdr), cn = b64url_dec(d1 + 1, (size_t)(d2 - d1 - 1), cl);
    Json *h = json_parse((const char *)hdr, hn), *c = json_parse((const char *)cl, cn);
    CHECK(h && c, "header / claims not JSON");
    CHECK(!strcmp(json_str(json_get(h, "alg"), ""), "HS256"), "alg %s", json_str(json_get(h, "alg"), "?"));
    CHECK(!strcmp(json_str(json_get(h, "kid"), ""), "recomp-local"), "kid");
    CHECK(!strcmp(json_str(json_get(c, "iss"), ""), "recomp-local"), "iss");
    CHECK(strlen(json_str(json_get(c, "sub"), "")) == 16, "sub");
    CHECK(!json_get(c, "nnex"), "nnex without nex_token_file");
    json_free(h), json_free(c);
}

// The net log's plaintext dump (ssl.c) masks the player id in NEX station URLs: "PID=<digits>" -> "PID=<hidden>"
static void log_redacts_pid(void) {
    char out[256];
    net_log_redact("prudp:/address=1.2.3.4;port=1;PID=1234567890;RVCID=1140;sid=2", out, sizeof out);
    CHECK(!strcmp(out, "prudp:/address=1.2.3.4;port=1;PID=<hidden>;RVCID=1140;sid=2"), "got %s", out);
    net_log_redact("a pid=42 and PID=7 and PID= and PIDX=5 ...PID=99", out, sizeof out);
    CHECK(!strcmp(out, "a pid=<hidden> and PID=<hidden> and PID= and PIDX=5 ...PID=<hidden>"), "got %s", out);
    net_log_redact("no ids here", out, sizeof out);
    CHECK(!strcmp(out, "no ids here"), "got %s", out);
    char small[16];
    net_log_redact("PID=123456789012345", small, sizeof small);
    CHECK(strlen(small) < sizeof small && !strpbrk(small, "0123456789"), "small buffer leaked digits: %s", small);
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
    {"log_redacts_pid", log_redacts_pid},
    {"ours_default_untouched", ours_default_untouched}, {"nextendo_retired_falls_back", nextendo_retired_falls_back},
    {"local_nex_routes", local_nex_routes}, {"local_nex_hosts_local_only", local_nex_hosts_local_only},
    {"id_token_local", id_token_local},
};

int main(int argc, char **argv) {
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        int found = 0;
        for (size_t k = 0; k < sizeof cases / sizeof *cases; k++) {
            if (strcmp(argv[i], cases[k].name)) continue;
            found = 1;
            fflush(stdout);
            pid_t p = fork();
            if (p == 0) {  // a fresh process: netcfg not read yet, an empty data folder
                char dir[512];
                snprintf(dir, sizeof dir, "%s/nxcfg-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
                if (!mkdtemp(dir) || chdir(dir)) { perror("mkdtemp"); _exit(2); }
                cases[k].fn();
                fflush(stdout);
                _exit(failures ? 1 : 0);
            }
            int st = 0;
            waitpid(p, &st, 0);
            bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
            printf("%s %s\n", ok ? "ok  " : "FAIL", cases[k].name);
            bad += !ok;
        }
        if (!found) { printf("no case %s\n", argv[i]); bad++; }
    }
    return bad ? 1 : 0;
}
