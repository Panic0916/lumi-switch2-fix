/* Switch front end: libnx console + controller. */
#include <switch.h>

#include <stdarg.h>
#include <stdio.h>

#include "app.h"
#include "ui.h"

static PadState g_pad;

void ui_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

void ui_flush(void) {
    fflush(stdout);
    consoleUpdate(NULL);
}

/* Waits until one of the buttons in mask is pressed. Returns 0 if the app is being closed. */
static u64 wait_keys(u64 mask) {
    while (appletMainLoop()) {
        padUpdate(&g_pad);
        u64 k = padGetButtonsDown(&g_pad);
        if (k & mask) return k & mask;
        consoleUpdate(NULL);
    }
    return 0;
}

int ui_confirm(const char *question, int require_y) {
    u64 yes = require_y ? HidNpadButton_Y : HidNpadButton_A;
    ui_printf("%s  \x1b[32;1m[%s] Yes\x1b[0m   \x1b[31;1m[B] No\x1b[0m\n", question, require_y ? "Y" : "A");
    ui_flush();
    u64 k = wait_keys(yes | HidNpadButton_B | HidNpadButton_Plus);
    return (k & yes) ? 1 : 0;
}

int ui_choose(const char *title, const char *const *items, int n) {
    int sel = 0;
    ui_printf("\n%s\n(Up/Down to choose, A to select, B to cancel)\n\x1b[s", title);
    for (;;) {
        ui_printf("\x1b[u");
        for (int i = 0; i < n; i++)
            ui_printf("%s %s\x1b[0m\n", i == sel ? "\x1b[36;1m>" : " ", items[i]);
        ui_flush();
        u64 k = wait_keys(HidNpadButton_Up | HidNpadButton_StickLUp | HidNpadButton_Down | HidNpadButton_StickLDown |
                          HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus);
        if (!k || (k & (HidNpadButton_B | HidNpadButton_Plus))) return -1;
        if (k & HidNpadButton_A) return sel;
        if ((k & (HidNpadButton_Up | HidNpadButton_StickLUp)) && sel > 0) sel--;
        if ((k & (HidNpadButton_Down | HidNpadButton_StickLDown)) && sel < n - 1) sel++;
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);

    app_run("sdmc:");

    ui_printf("\nPress + to exit.\n");
    ui_flush();
    wait_keys(HidNpadButton_Plus);
    consoleExit(NULL);
    return 0;
}
