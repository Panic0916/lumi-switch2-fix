#pragma once
/* Finds the inputs under root (the SD card: "sdmc:" on a Switch), patches, backs up and writes
 * the result into NX2 BreRun's prepared folder. Returns 0 when the patch was installed. */
int app_run(const char *root);
