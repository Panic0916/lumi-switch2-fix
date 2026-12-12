/* Core of the Luminescent Platinum Switch 2 layout fix: a C port of lumi_switch2_patch.py.
 * Platform-neutral (no libnx), so it can also be built and tested on a PC. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define LUMI_FIX_VERSION "1.1.0-beta"

typedef struct {
    uint8_t *data;
    size_t size;
} Buf;

void buf_free(Buf *b);

/* Inputs this tool has been tested with (same values as the Python version). */
extern const char *const TESTED_MAIN;    /* BD 1.3.0 main, as unpacked by NX2 BreRun */
extern const char *const TESTED_SUBSDK0; /* BD 1.3.0 subsdk0 */
extern const char *const TESTED_SUBSDK1; /* Luminescent 2.2F BD exefs/subsdk1 */
extern const char *const TESTED_IPS;     /* Luminescent 2.2F BD exefs/<buildid>.ips */
/* Outputs produced from the tested inputs (the build that was tested on a Switch 2). */
extern const char *const TESTED_OUT_MAIN;
extern const char *const TESTED_OUT_SUBSDK1;

typedef struct {
    int jumps, targets, fixups; /* mod -> game */
    int routed, stubs, disabled; /* game -> mod */
} LumiStats;

typedef void (*lumi_log_fn)(const char *msg);
/* Called while compressing, with how many bytes of the total are done. */
typedef void (*lumi_progress_fn)(size_t done, size_t total);

/* Reads the first 16 bytes of an NSO's build ID as 32 uppercase hex characters.
 * Needs at least the 0x100-byte header. Returns 0 on success. */
int lumi_build_id(const uint8_t *nso, size_t size, char out[33]);

/* Runs the whole patch. Outputs are newly allocated; free them with buf_free.
 * Returns 0 on success, or -1 with a message in err. */
int lumi_patch(const Buf *main_raw, const Buf *s0_raw, const Buf *sub_raw, const Buf *ips_raw,
               Buf *out_main, Buf *out_mod, LumiStats *st, lumi_log_fn log, lumi_progress_fn progress,
               char *err, size_t errlen);

/* Rewrites an NX2 BreRun fingerprint list (.brerun-exefs-inventory-v1 when use_sha is 0,
 * .brerun-exefs-content-v1 when use_sha is 1) for the new main and subsdk1. */
int lumi_update_list(const Buf *in, int use_sha, const Buf *new_main, const Buf *new_mod, Buf *out,
                     char *err, size_t errlen);
