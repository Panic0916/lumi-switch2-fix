/* Core of the Luminescent Platinum Switch 2 layout fix: a C port of lumi_switch2_patch.py.
 * Platform-neutral (no libnx), so it can also be built and tested on a PC. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define LUMI_FIX_VERSION "1.3.0"

typedef struct {
    uint8_t *data;
    size_t size;
} Buf;

void buf_free(Buf *b);

/* Games this tool knows: the exact input files (main and subsdk0 as unpacked by NX2 BreRun, and
 * Luminescent 2.2F's exefs/subsdk1 and <buildid>.ips), and the output they give. */
typedef struct {
    uint32_t site, end; /* a game function Luminescent redirects into the mod, and where its code ends */
} LumiCave;

typedef struct {
    const char *name;       /* e.g. "Brilliant Diamond 1.3.0" */
    const char *build_id;   /* main's build ID, 32 uppercase hex characters */
    const char *title_id;   /* uppercase, e.g. "0100000011D90000" */
    const char *main, *subsdk0, *subsdk1, *ips; /* SHA-256 of the inputs */
    const char *out_main, *out_subsdk1;         /* SHA-256 of the outputs */
    int console_tested;     /* 1 once the result has been tested on a Switch 2 */
    const char *out_home_ips;                   /* SHA-256 of the home-screen .ips */
    /* What the home-screen mode needs from the 1.3.0 game code (the same in every copy). */
    uint32_t main_end, subsdk0_end, module_object, dynamic;
    const LumiCave *caves;
    int ncaves;
} LumiGame;

/* 1 once the HOME-screen mode (lumi_patch_home) has been tested on a console. */
#define LUMI_HOME_CONSOLE_TESTED 0

extern const LumiGame LUMI_GAMES[];
extern const int LUMI_NGAMES;
const LumiGame *lumi_find_game(const char *build_id);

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

/* Home-screen mode, for a game installed on the console and launched with kaiHEN's mods: from only
 * Luminescent's subsdk1 and .ips, makes the patched subsdk1 and a rewritten .ips for kaiHEN to apply
 * to the game's own main. The game must be a known one (its layout is built in). */
int lumi_patch_home(const LumiGame *game, const Buf *sub_raw, const Buf *ips_raw, Buf *out_mod, Buf *out_ips,
                    LumiStats *st, lumi_log_fn log, lumi_progress_fn progress, char *err, size_t errlen);

/* Rewrites an NX2 BreRun fingerprint list (.brerun-exefs-inventory-v1 when use_sha is 0,
 * .brerun-exefs-content-v1 when use_sha is 1) for the new main and subsdk1. */
int lumi_update_list(const Buf *in, int use_sha, const Buf *new_main, const Buf *new_mod, Buf *out,
                     char *err, size_t errlen);
