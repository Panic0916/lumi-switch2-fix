/* On-console flow: find the files on the SD card, check them, patch, back up, install.
 * Only standard C / POSIX file calls are used, so this also runs on a PC for testing. */
#include "app.h"
#include "patcher.h"
#include "sha256.h"
#include "ui.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#define PATHLEN 768
#define MAXC 16

#define C_RESET "\x1b[0m"
#define C_RED "\x1b[31;1m"
#define C_GREEN "\x1b[32;1m"
#define C_YELLOW "\x1b[33;1m"
#define C_CYAN "\x1b[36;1m"

static const char *g_root;

/* Title IDs of Brilliant Diamond and Shining Pearl (lowercase, as BreRun names its folders). */
static const char *const TITLE_PREFIXES[] = {"0100000011d90000-", "010018e011d92000-"};

/* ------------------------------------------------------------------------------------------ */
/* Small file helpers                                                                          */
/* ------------------------------------------------------------------------------------------ */
static const char *rel(const char *path) {
    size_t n = strlen(g_root);
    return strncmp(path, g_root, n) ? path : path + n;
}

static void join(char *out, const char *dir, const char *name) {
    size_t n = strlen(dir);
    snprintf(out, PATHLEN, (n && dir[n - 1] == '/') ? "%s%s" : "%s/%s", dir, name);
}

static int is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int is_file(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int read_file(const char *path, Buf *b) {
    FILE *f = fopen(path, "rb");
    memset(b, 0, sizeof *b);
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) || ftell(f) < 0) { fclose(f); return -1; }
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    b->data = malloc(sz ? (size_t)sz : 1);
    if (!b->data) { fclose(f); return -2; }
    size_t got = 0;
    while (got < (size_t)sz) {
        size_t r = fread(b->data + got, 1, (size_t)sz - got, f);
        if (!r) break;
        got += r;
    }
    fclose(f);
    if (got != (size_t)sz) { buf_free(b); return -1; }
    b->size = got;
    return 0;
}

static int read_head(const char *path, uint8_t *out, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t r = fread(out, 1, n, f);
    fclose(f);
    return r == n ? 0 : -1;
}

static int write_file(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = 0;
    while (w < n) {
        size_t chunk = n - w > (1 << 20) ? (1 << 20) : n - w;
        size_t r = fwrite((const uint8_t *)data + w, 1, chunk, f);
        if (r != chunk) { fclose(f); return -1; }
        w += r;
    }
    return fclose(f) ? -1 : 0;
}

static int copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb"), *out;
    if (!in) return -1;
    out = fopen(dst, "wb");
    if (!out) { fclose(in); return -1; }
    static uint8_t buf[1 << 16];
    size_t r;
    int ok = 1;
    while ((r = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, r, out) != r) { ok = 0; break; }
    fclose(in);
    if (fclose(out)) ok = 0;
    return ok ? 0 : -1;
}

static int mkdirs(const char *path) {
    char tmp[PATHLEN];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + strlen(g_root) + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (!is_dir(tmp) && mkdir(tmp, 0777) && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (!is_dir(tmp) && mkdir(tmp, 0777) && errno != EEXIST) return -1;
    return 0;
}

/* Overwrites path in place, then reads it back to check it. Renaming files fails in NX2 BreRun's
 * prepared folder on some setups (as it does over FTP), so the file is not swapped in by rename.
 * The files are backed up first. On failure, *what says which step failed. */
static int replace_file(const char *path, const Buf *b, const char **what, int *err) {
    Buf chk;
    errno = 0;
    if (write_file(path, b->data, b->size)) { *what = "write"; *err = errno; return -1; }
    errno = 0;
    if (read_file(path, &chk)) { *what = "read back"; *err = errno; return -1; }
    int same = chk.size == b->size && !memcmp(chk.data, b->data, b->size);
    buf_free(&chk);
    if (!same) { *what = "check (the file on the SD card is different from what was written)"; *err = 0; return -1; }
    return 0;
}

static void file_hash(const char *path, char out[65]) {
    Buf b;
    out[0] = 0;
    if (read_file(path, &b) == 0) { sha256_hex(b.data, b.size, out); buf_free(&b); }
}

/* ------------------------------------------------------------------------------------------ */
/* Searching                                                                                   */
/* ------------------------------------------------------------------------------------------ */
typedef struct {
    char path[MAXC][PATHLEN];
    int n;
} List;

static void list_add(List *l, const char *p) {
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->path[i], p)) return;
    if (l->n < MAXC) snprintf(l->path[l->n++], PATHLEN, "%s", p);
}

static int skip_dir(const char *name) {
    return name[0] == '.' || !strcasecmp(name, "romfs") || !strcasecmp(name, "Nintendo") || !strcasecmp(name, "emummc");
}

static int is_ips_name(const char *name) {
    if (strlen(name) != 36 || strcasecmp(name + 32, ".ips")) return 0;
    for (int i = 0; i < 32; i++)
        if (!isxdigit((unsigned char)name[i])) return 0;
    return 1;
}

static int ends_with_ci(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcasecmp(s + a - b, suf);
}

/* Looks for Luminescent's exefs/subsdk1 and <buildid>.ips below dir. */
static void find_lumi(const char *dir, int depth, List *subs, List *ipss) {
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return;
    const char *base = strrchr(dir, '/');
    base = base ? base + 1 : dir;
    while ((e = readdir(d))) {
        char p[PATHLEN];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        join(p, dir, e->d_name);
        if (is_dir(p)) {
            if (depth > 0 && !skip_dir(e->d_name)) find_lumi(p, depth - 1, subs, ipss);
        } else if (!strcasecmp(e->d_name, "subsdk1") && !strcasecmp(base, "exefs")) {
            list_add(subs, p);
        } else if (is_ips_name(e->d_name)) {
            list_add(ipss, p);
        }
    }
    closedir(d);
}

/* Looks for NX2 BreRun import folders (<game file>.nxbrerun/exefs/main) whose main has build_id. */
static void find_game(const char *dir, int depth, const char *build_id, List *out) {
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d))) {
        char p[PATHLEN], m[PATHLEN];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || skip_dir(e->d_name)) continue;
        join(p, dir, e->d_name);
        if (!is_dir(p)) continue;
        if (ends_with_ci(e->d_name, ".nxbrerun")) {
            uint8_t hdr[0x100];
            char bid[33];
            snprintf(m, sizeof m, "%s/exefs/main", p);
            if (read_head(m, hdr, sizeof hdr) == 0 && lumi_build_id(hdr, sizeof hdr, bid) == 0 && !strcasecmp(bid, build_id)) {
                snprintf(m, sizeof m, "%s/exefs", p);
                list_add(out, m);
            }
        } else if (depth > 0) {
            find_game(p, depth - 1, build_id, out);
        }
    }
    closedir(d);
}

static void find_prepared(List *out) {
    char base[PATHLEN];
    DIR *d;
    struct dirent *e;
    snprintf(base, sizeof base, "%s/nx2-brerun/native-switch", g_root);
    if (!(d = opendir(base))) return;
    while ((e = readdir(d))) {
        char p[PATHLEN], f1[PATHLEN], f2[PATHLEN];
        int ok = 0;
        for (size_t i = 0; i < sizeof TITLE_PREFIXES / sizeof *TITLE_PREFIXES; i++)
            if (!strncasecmp(e->d_name, TITLE_PREFIXES[i], strlen(TITLE_PREFIXES[i]))) ok = 1;
        if (!ok) continue;
        snprintf(p, sizeof p, "%s/%s", base, e->d_name);
        snprintf(f1, sizeof f1, "%s/.brerun-exefs-inventory-v1", p);
        snprintf(f2, sizeof f2, "%s/.brerun-exefs-content-v1", p);
        if (is_dir(p) && is_file(f1) && is_file(f2)) list_add(out, p);
    }
    closedir(d);
}

static int has_romfs_pack(void) {
    char base[PATHLEN];
    DIR *d;
    struct dirent *e;
    int found = 0;
    snprintf(base, sizeof base, "%s/switch/nx2-brerun/contents/0100000011D90000/mods", g_root);
    if (!(d = opendir(base))) return 0;
    while (!found && (e = readdir(d))) {
        char p[PATHLEN];
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s/romfs", base, e->d_name);
        if (is_dir(p)) found = 1;
    }
    closedir(d);
    return found;
}

/* Picks one entry: the first whose hash is `tested`, else the only one, else asks. */
static int pick(const char *what, List *l, const char *tested) {
    if (!l->n) return -1;
    if (tested)
        for (int i = 0; i < l->n; i++) {
            char h[65];
            file_hash(l->path[i], h);
            if (!strcmp(h, tested)) return i;
        }
    if (l->n == 1) return 0;
    const char *items[MAXC];
    for (int i = 0; i < l->n; i++) items[i] = rel(l->path[i]);
    char title[128];
    snprintf(title, sizeof title, "More than one %s was found. Which one should be used?", what);
    int r = ui_choose(title, items, l->n);
    return r < 0 ? -2 : r;
}

/* ------------------------------------------------------------------------------------------ */
/* Main flow                                                                                   */
/* ------------------------------------------------------------------------------------------ */
static void log_cb(const char *msg) {
    ui_printf("%s", msg);
    ui_flush();
}

static int g_last_pct = -1;

static void progress_cb(size_t done, size_t total) {
    enum { WIDTH = 40 };
    int pct = total ? (int)((double)done * 100.0 / (double)total) : 100;
    if (pct > 100) pct = 100;
    if (pct == g_last_pct) return;
    g_last_pct = pct;
    char bar[WIDTH + 1];
    int fill = pct * WIDTH / 100;
    memset(bar, '#', fill);
    memset(bar + fill, '-', WIDTH - fill);
    bar[WIDTH] = 0;
    ui_printf("\r  " C_CYAN "[%s]" C_RESET " %3d%%", bar, pct);
    ui_flush();
}

static void fail_msg(const char *msg) {
    ui_printf(C_RED "\nError: %s" C_RESET "\n", msg);
}

static void print_lumi_help(void) {
    ui_printf("\nCopy these two files from the official Luminescent Platinum 2.2F release\n"
              "(the BD version) to " C_CYAN "/switch/lumi-switch2-fix/lumi/" C_RESET " on your SD card:\n"
              "  - exefs/subsdk1\n"
              "  - the .ips file named 94CEAE325C205C4B9D6F7235552F28FD.ips\n"
              "Keep subsdk1 inside a folder called exefs, e.g.\n"
              "  /switch/lumi-switch2-fix/lumi/exefs/subsdk1\n");
}

int app_run(const char *root) {
    char err[256], p[PATHLEN];
    List subs = {0}, ipss = {0}, games = {0}, preps = {0};
    Buf main_raw = {0}, s0_raw = {0}, sub_raw = {0}, ips_raw = {0};
    Buf out_main = {0}, out_mod = {0}, inv_in = {0}, con_in = {0}, inv_out = {0}, con_out = {0};
    int rc = -1;
    g_root = root;

    ui_printf(C_CYAN "Luminescent Platinum: Switch 2 layout fix  v%s" C_RESET "\n", LUMI_FIX_VERSION);
    ui_printf("Unofficial. Not made or supported by Team Luminescent.\n\n");
    ui_printf("Looking for files on the SD card ...\n");
    ui_flush();

    /* 1. Luminescent's subsdk1 + .ips */
    snprintf(p, sizeof p, "%s/switch/lumi-switch2-fix/lumi", root);
    find_lumi(p, 6, &subs, &ipss);
    snprintf(p, sizeof p, "%s/switch/nx2-brerun/contents", root);
    find_lumi(p, 5, &subs, &ipss);
    int isub = pick("Luminescent subsdk1", &subs, TESTED_SUBSDK1);
    int iips = isub == -2 ? -2 : pick("Luminescent .ips patch", &ipss, TESTED_IPS);
    if (isub == -2 || iips == -2) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
    if (isub < 0 || iips < 0) {
        fail_msg(isub < 0 && iips < 0 ? "Luminescent's exefs/subsdk1 and .ips were not found."
                 : isub < 0 ? "Luminescent's exefs/subsdk1 was not found." : "Luminescent's .ips patch was not found.");
        print_lumi_help();
        goto done;
    }
    char build_id[33];
    {
        const char *nm = strrchr(ipss.path[iips], '/') + 1;
        memcpy(build_id, nm, 32);
        build_id[32] = 0;
        for (int i = 0; i < 32; i++) build_id[i] = (char)toupper((unsigned char)build_id[i]);
    }

    /* 2. the game's main + subsdk0 (NX2 BreRun import folder, or a manual copy) */
    snprintf(p, sizeof p, "%s/", root);
    find_game(p, 3, build_id, &games);
    snprintf(p, sizeof p, "%s/switch/lumi-switch2-fix/game/main", root);
    if (is_file(p)) {
        uint8_t hdr[0x100];
        char bid[33];
        if (read_head(p, hdr, sizeof hdr) == 0 && lumi_build_id(hdr, sizeof hdr, bid) == 0 && !strcmp(bid, build_id)) {
            snprintf(p, sizeof p, "%s/switch/lumi-switch2-fix/game", root);
            list_add(&games, p);
        }
    }
    int igame;
    {
        List mains = {0};
        for (int i = 0; i < games.n; i++) {
            snprintf(p, sizeof p, "%s/main", games.path[i]);
            list_add(&mains, p);
        }
        igame = pick("copy of the game", &mains, TESTED_MAIN);
    }
    if (igame == -2) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
    if (igame < 0) {
        fail_msg("Your Brilliant Diamond 1.3.0 game files were not found.");
        ui_printf("\nImport the game in NX2 BreRun together with the 1.3.0 update, and launch the\n"
                  "plain game once. (Looking for a <game>.nxbrerun/exefs/main with build ID\n%s.)\n", build_id);
        goto done;
    }
    const char *gdir = games.path[igame];

    /* 3. NX2 BreRun's prepared folder */
    find_prepared(&preps);
    int iprep = pick("NX2 BreRun prepared folder", &preps, NULL);
    if (iprep == -2) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
    if (iprep < 0) {
        fail_msg("NX2 BreRun's prepared folder for the game was not found.");
        ui_printf("\nLaunch the plain game once from NX2 BreRun so it prepares it, then run this\n"
                  "app again. (Looking in /nx2-brerun/native-switch/.)\n");
        goto done;
    }
    const char *prep = preps.path[iprep];

    char s0path[PATHLEN];
    snprintf(s0path, sizeof s0path, "%s/subsdk0", gdir);
    if (!is_file(s0path)) snprintf(s0path, sizeof s0path, "%s/exefs/subsdk0", prep);

    ui_printf("\n  Game:          %s\n", rel(gdir));
    ui_printf("  Luminescent:   %s\n", rel(subs.path[isub]));
    ui_printf("                 %s\n", rel(ipss.path[iips]));
    ui_printf("  Install into:  %s\n", rel(prep));
    if (!has_romfs_pack())
        ui_printf(C_YELLOW "\n  Note: Luminescent's romfs mod pack was not found in\n"
                  "  /switch/nx2-brerun/contents/0100000011D90000/mods/. Install it too (see the\n"
                  "  README), or the game will start without Luminescent's data." C_RESET "\n");
    ui_printf("\n");
    if (!ui_confirm("Patch and install?", 0)) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }

    /* 4. load + check */
    ui_printf("\nLoading files ...\n");
    ui_flush();
    snprintf(p, sizeof p, "%s/main", gdir);
    if (read_file(p, &main_raw) || read_file(s0path, &s0_raw) || read_file(subs.path[isub], &sub_raw) ||
        read_file(ipss.path[iips], &ips_raw)) {
        fail_msg("Could not read one of the input files (or not enough memory).");
        goto done;
    }
    {
        char h[4][65];
        const char *names[4] = {"main", "subsdk0", "subsdk1", ".ips"};
        const char *want[4] = {TESTED_MAIN, TESTED_SUBSDK0, TESTED_SUBSDK1, TESTED_IPS};
        const Buf *bufs[4] = {&main_raw, &s0_raw, &sub_raw, &ips_raw};
        int untested = 0;
        for (int i = 0; i < 4; i++) {
            sha256_hex(bufs[i]->data, bufs[i]->size, h[i]);
            if (strcmp(h[i], want[i])) {
                if (!untested) ui_printf(C_YELLOW "\nWARNING: these files don't match the tested versions:" C_RESET "\n");
                ui_printf(C_YELLOW "  %s" C_RESET "\n", names[i]);
                untested = 1;
            }
        }
        if (untested) {
            ui_printf("Only Brilliant Diamond 1.3.0 + Luminescent 2.2F has been tested.\n");
            if (!ui_confirm("Try anyway, at your own risk?", 1)) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
        } else {
            ui_printf(C_GREEN "Inputs match the tested versions (BD 1.3.0 + Luminescent 2.2F)." C_RESET "\n");
        }

        /* 5. patch */
        LumiStats st;
        g_last_pct = -1;
        int prc = lumi_patch(&main_raw, &s0_raw, &sub_raw, &ips_raw, &out_main, &out_mod, &st, log_cb, progress_cb, err,
                             sizeof err);
        if (g_last_pct >= 0) ui_printf("\n");
        if (prc) {
            fail_msg(err);
            goto done;
        }
        buf_free(&main_raw);
        buf_free(&s0_raw);
        buf_free(&sub_raw);
        buf_free(&ips_raw);

        char om[65], os[65];
        sha256_hex(out_main.data, out_main.size, om);
        sha256_hex(out_mod.data, out_mod.size, os);
        if (!untested) {
            if (strcmp(om, TESTED_OUT_MAIN) || strcmp(os, TESTED_OUT_SUBSDK1)) {
                fail_msg("The result doesn't match the tested build. Nothing was changed.\n"
                         "Please report this on GitHub.");
                goto done;
            }
            ui_printf(C_GREEN "Result is identical to the build tested on a Switch 2." C_RESET "\n");
        }
    }

    /* 6. BreRun fingerprint lists */
    {
        char f1[PATHLEN], f2[PATHLEN];
        snprintf(f1, sizeof f1, "%s/.brerun-exefs-inventory-v1", prep);
        snprintf(f2, sizeof f2, "%s/.brerun-exefs-content-v1", prep);
        if (read_file(f1, &inv_in) || read_file(f2, &con_in)) { fail_msg("Could not read BreRun's fingerprint lists."); goto done; }
        if (lumi_update_list(&inv_in, 0, &out_main, &out_mod, &inv_out, err, sizeof err) ||
            lumi_update_list(&con_in, 1, &out_main, &out_mod, &con_out, err, sizeof err)) {
            fail_msg(err);
            goto done;
        }
    }

    /* 7. back up what will be replaced */
    char bdir[PATHLEN];
    {
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        char stamp[32] = "backup";
        if (tm) strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", tm);
        const char *pname = strrchr(prep, '/') + 1;
        snprintf(bdir, sizeof bdir, "%s/switch/lumi-switch2-fix/backup/%s-%s", root, pname, stamp);
        snprintf(p, sizeof p, "%s/exefs", bdir);
        ui_printf("Backing up the current files ...\n");
        ui_flush();
        if (mkdirs(p)) { fail_msg("Could not create the backup folder. Nothing was changed."); goto done; }
        const char *files[] = {"exefs/main", "exefs/subsdk1", "exefs/subsdk1.stub", ".brerun-exefs-inventory-v1",
                               ".brerun-exefs-content-v1"};
        for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
            char src[PATHLEN], dst[PATHLEN];
            snprintf(src, sizeof src, "%s/%s", prep, files[i]);
            snprintf(dst, sizeof dst, "%s/%s", bdir, files[i]);
            if (is_file(src) && copy_file(src, dst)) { fail_msg("Backup failed (SD card full?). Nothing was changed."); goto done; }
        }
    }

    /* 8. install */
    ui_printf("Installing ...\n");
    ui_flush();
    {
        struct { const char *name; const Buf *data; } outs[] = {
            {"exefs/main", &out_main},
            {"exefs/subsdk1", &out_mod},
            {".brerun-exefs-inventory-v1", &inv_out},
            {".brerun-exefs-content-v1", &con_out},
        };
        char f[PATHLEN];
        const char *what = "";
        int e = 0;
        for (size_t i = 0; i < sizeof outs / sizeof *outs; i++) {
            snprintf(f, sizeof f, "%s/%s", prep, outs[i].name);
            ui_printf("  %s\n", outs[i].name);
            ui_flush();
            if (replace_file(f, outs[i].data, &what, &e)) goto write_failed;
        }
        /* BreRun lists every file in the folder, so the placeholder and any leftovers from
         * version 1.1.0-beta's first build (which wrote *.new files) must go. */
        const char *extra[] = {"exefs/subsdk1.stub", "exefs/main.new", "exefs/subsdk1.new",
                               ".brerun-exefs-inventory-v1.new", ".brerun-exefs-content-v1.new"};
        for (size_t i = 0; i < sizeof extra / sizeof *extra; i++) {
            snprintf(f, sizeof f, "%s/%s", prep, extra[i]);
            if (!is_file(f)) continue;
            errno = 0;
            if (remove(f)) { what = "delete"; e = errno; goto write_failed; }
        }
        goto installed;
    write_failed:
        fail_msg("Writing to the SD card failed.");
        ui_printf("  Step:   %s\n  File:   %s\n  Reason: %s\n", what, rel(f), e ? strerror(e) : "unknown");
        ui_printf("\nThe game may not start until this is fixed. Your previous files are in\n  %s\n"
                  "Run this app again, or copy them back. If it keeps failing, please report\n"
                  "the lines above on GitHub.\n", rel(bdir));
        goto done;
    }
installed:
    ui_printf(C_GREEN "\nDone! The patch is installed." C_RESET "\n\n");
    ui_printf("Open NX2 BreRun and launch the game with the Luminescent mod pack enabled.\n"
              "If BreRun re-imports or re-prepares the game later, run this app again.\n"
              "Backup of the replaced files: %s\n", rel(bdir));
    rc = 0;

done:
    buf_free(&main_raw); buf_free(&s0_raw); buf_free(&sub_raw); buf_free(&ips_raw);
    buf_free(&out_main); buf_free(&out_mod);
    buf_free(&inv_in); buf_free(&con_in); buf_free(&inv_out); buf_free(&con_out);
    return rc;
}
