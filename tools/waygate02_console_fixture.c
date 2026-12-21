/* Copyright 2026 Aevora Labs. SPDX-License-Identifier: GPL-3.0-only
 * Console-subsystem fixture for disposable Windows/Wine startup tests.
 * A console inherited/created by the launcher is a test failure, not a log marker.
 */
#include <stdio.h>
#include <string.h>
#include <windows.h>

int main(int argc, char **argv) {
    int i;
    const char *backend = 0;
    if (GetConsoleWindow() != NULL) {
        fputs("fixture unexpectedly attached to a console\n", stderr);
        return 83;
    }
    if (argc == 2 && strcmp(argv[1], "--capabilities-json") == 0) {
        puts("{\"rcsp\":1,\"explicitMods\":true,\"variant\":\"light\"}");
        return 0;
    }
    for (i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--backend") == 0) backend = argv[i + 1];
    }
    if (!backend || strcmp(backend, "es1") != 0) return 84;
    fputs("[Renderer] Active backend es1\n", stderr);
    fputs("console-fixture: no console attached\n", stderr);
    puts("RCSP/1 hello");
    puts("RCSP/1 ready");
    fflush(stdout);
    if (getchar() != '?') return 85;
    puts("RCSP/1 pong");
    fflush(stdout);
    if (getchar() != 'Q') return 86;
    puts("RCSP/1 stopped");
    return 0;
}
