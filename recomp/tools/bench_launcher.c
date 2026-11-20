// smm2recompBenchmark[.exe] (recomp/docs/benchmark.md): the benchmark, as a program next to smm2recomp. The game code
// library is bound to smm2recomp.exe, so the benchmark is not a second build of the game but this starter: it runs
// tools/bench.py with the package's own Python (python/), passing its arguments on (--runs, --out, --timeout), and
// that writes the course, plays it with smm2recomp and writes the report. Started from Explorer (a console window of
// its own), it waits for Enter at the end, so the result can be read.
//   make TARGET=windows-x86_64 GAME=smm2 bench-launcher   (the package target builds it too)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdbool.h>

// One argument for a Windows command line (CommandLineToArgvW's rules: quotes, and the backslashes before them)
static void quote(wchar_t *out, size_t cap, size_t *n, const wchar_t *arg) {
    if (*n + 1 < cap) out[(*n)++] = L'"';
    for (const wchar_t *p = arg;; p++) {
        size_t slashes = 0;
        while (*p == L'\\') p++, slashes++;
        size_t times = !*p ? slashes * 2 : *p == L'"' ? slashes * 2 + 1 : slashes;
        for (size_t i = 0; i < times && *n + 1 < cap; i++) out[(*n)++] = L'\\';
        if (!*p) break;
        if (*n + 1 < cap) out[(*n)++] = *p;
    }
    if (*n + 2 < cap) out[(*n)++] = L'"', out[(*n)++] = L' ';
    out[*n] = 0;
}

static bool exists(const wchar_t *path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }

int main(void) {
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t dir[MAX_PATH], python[MAX_PATH + 32], script[MAX_PATH + 32], game[MAX_PATH + 32];
    DWORD len = GetModuleFileNameW(NULL, dir, MAX_PATH);
    if (!len || len >= MAX_PATH) return 1;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    _snwprintf(python, MAX_PATH + 32, L"%ls\\python\\python.exe", dir);
    _snwprintf(script, MAX_PATH + 32, L"%ls\\tools\\bench.py", dir);
    _snwprintf(game, MAX_PATH + 32, L"%ls\\smm2recomp.exe", dir);
    // A console of our own (started from Explorer): the window closes with us, so wait before it does
    DWORD ids[2];
    bool own_console = GetConsoleProcessList(ids, 2) == 1;
    int code = 2;
    if (!exists(python) || !exists(script) || !exists(game)) {
        fwprintf(stderr, L"smm2recompBenchmark needs smm2recomp.exe, python\\ and tools\\bench.py beside it (the "
                         L"folder of a Super Mario Maker 2 (recompiled) package): %ls\n", dir);
    } else {
        static wchar_t cmd[32768];
        size_t n = 0;
        quote(cmd, 32768, &n, python);
        wcscat(cmd, L"-I "), n += 3;
        quote(cmd, 32768, &n, script);
        quote(cmd, 32768, &n, L"--exe");
        quote(cmd, 32768, &n, game);
        for (int i = 1; i < argc; i++) quote(cmd, 32768, &n, argv[i]);
        STARTUPINFOW si = {.cb = sizeof si};
        PROCESS_INFORMATION pi;
        if (!CreateProcessW(python, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
            fwprintf(stderr, L"smm2recompBenchmark: cannot start %ls (error %lu)\n", python, GetLastError());
        } else {
            WaitForSingleObject(pi.hProcess, INFINITE);
            DWORD c = 1;
            GetExitCodeProcess(pi.hProcess, &c);
            code = (int)c;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    if (own_console) {
        fwprintf(stderr, L"\nPress Enter to close this window.\n");
        getchar();
    }
    return code;
}

#else
#include <limits.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

int main(int argc, char **argv) {
    char dir[PATH_MAX], python[PATH_MAX + 32], script[PATH_MAX + 32], game[PATH_MAX + 32];
#ifdef __APPLE__
    uint32_t size = sizeof dir;
    if (_NSGetExecutablePath(dir, &size) != 0 || !realpath(dir, game)) return 1;
    snprintf(dir, sizeof dir, "%s", game);
#else
    ssize_t len = readlink("/proc/self/exe", dir, sizeof dir - 1);
    if (len <= 0) return 1;
    dir[len] = 0;
#endif
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    snprintf(python, sizeof python, "%s/python/bin/python3", dir);
    snprintf(script, sizeof script, "%s/tools/bench.py", dir);
    snprintf(game, sizeof game, "%s/smm2recomp", dir);
    if (access(python, X_OK) != 0) snprintf(python, sizeof python, "python3");  // (a source build: the system's)
    char **args = calloc((size_t)argc + 6, sizeof *args);
    int n = 0;
    args[n++] = python, args[n++] = "-I", args[n++] = script, args[n++] = "--exe", args[n++] = game;
    for (int i = 1; i < argc; i++) args[n++] = argv[i];
    pid_t pid = fork();
    if (pid == 0) {
        execvp(python, args);
        fprintf(stderr, "smm2recompBenchmark: cannot start %s\n", python);
        _exit(127);
    }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) < 0) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
#endif
