// vst3scan <bundle.vst3>: prints the bundle's effect classes as JSON (run out-of-process so a crashing plugin can't take the app down).
#include <stdio.h>
#include <unistd.h>
#include "vst3host.h"
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: vst3scan <bundle>\n"); return 2; }
    // Plugins love to chatter on stdout; keep our JSON on a private copy of stdout.
    int out = dup(1);
    dup2(2, 1);
    char err[512] = {0};
    char *json = vst3_scan_module(argv[1], err, sizeof err);
    if (!json) { fprintf(stderr, "error: %s\n", err); return 1; }
    FILE *f = fdopen(out, "w");
    fputs(json, f);
    fputc('\n', f);
    fflush(f);
    vst3_free_string(json);
    _exit(0); // skip plugin static destructors
}
