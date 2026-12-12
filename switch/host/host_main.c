/* PC test front end: runs the same app flow against a folder that mimics an SD card.
 * Every question is answered "yes" and the first choice is picked, unless
 * LUMI_ANSWER=no is set in the environment. LUMI_CHOICE=<n> picks choice n instead.
 *
 *   make -C switch host
 *   ./switch/lumi-switch2-fix-host /path/to/sd-card-copy
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/app.h"
#include "../source/ui.h"

void ui_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

void ui_flush(void) { fflush(stdout); }

static int answer_yes(void) {
    const char *a = getenv("LUMI_ANSWER");
    return !(a && !strcmp(a, "no"));
}

int ui_confirm(const char *question, int require_y) {
    int yes = answer_yes();
    printf("%s [%s/B] -> %s\n", question, require_y ? "Y" : "A", yes ? "yes" : "no");
    return yes;
}

int ui_choose(const char *title, const char *const *items, int n) {
    printf("%s\n", title);
    for (int i = 0; i < n; i++) printf("  %d) %s\n", i, items[i]);
    const char *c = getenv("LUMI_CHOICE");
    int k = c ? atoi(c) : 0;
    if (k < 0 || k >= n) k = 0;
    printf("-> %d\n", k);
    return answer_yes() ? k : -1;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <folder that mimics the SD card root>\n", argv[0]);
        return 2;
    }
    size_t n = strlen(argv[1]);
    while (n > 1 && argv[1][n - 1] == '/') argv[1][--n] = 0;
    return app_run(argv[1]) ? 1 : 0;
}
