/* What the app needs from the screen and controller. main.c implements these on the Switch;
 * host/host_main.c implements them on a PC for testing. */
#pragma once

void ui_printf(const char *fmt, ...);
void ui_flush(void);
/* Asks a yes/no question. require_y: confirm with Y instead of A (for risky choices).
 * Returns 1 for yes, 0 for no or when the app is being closed. */
int ui_confirm(const char *question, int require_y);
/* Lets the user pick one of n items. Returns its index, or -1 if cancelled. */
int ui_choose(const char *title, const char *const *items, int n);
