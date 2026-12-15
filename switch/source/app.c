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
    return name[0] == '.' || !strcasecmp(name, "romfs") || !strcasecmp(name, "Nintendo") || !strcasecmp(name, "emummc") ||
           !strcasecmp(name, "lumi-switch2-fix"); /* this app's own output in kaihen/exefs_patches */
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

/* NX2 BreRun import folders (<game file>.nxbrerun/exefs/main), with their mains' build IDs. */
typedef struct {
    char path[MAXC][PATHLEN];
    char bid[MAXC][33];
    int n;
} GameDirs;

static void add_game_dir(GameDirs *g, const char *exefs) {
    char m[PATHLEN], bid[33];
    uint8_t hdr[0x100];
    snprintf(m, sizeof m, "%s/main", exefs);
    if (g->n >= MAXC || read_head(m, hdr, sizeof hdr) || lumi_build_id(hdr, sizeof hdr, bid)) return;
    snprintf(g->path[g->n], PATHLEN, "%s", exefs);
    memcpy(g->bid[g->n], bid, 33);
    g->n++;
}

static void find_games(const char *dir, int depth, GameDirs *out) {
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d))) {
        char p[PATHLEN], m[PATHLEN];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || skip_dir(e->d_name)) continue;
        join(p, dir, e->d_name);
        if (!is_dir(p)) continue;
        if (ends_with_ci(e->d_name, ".nxbrerun")) {
            snprintf(m, sizeof m, "%s/exefs", p);
            add_game_dir(out, m);
        } else if (depth > 0) {
            find_games(p, depth - 1, out);
        }
    }
    closedir(d);
}

/* Finds a title ID like [010018E011D92000] in a path (BreRun keeps the game file's name). */
static int title_from_path(const char *path, char out[17]) {
    for (const char *p = strchr(path, '['); p; p = strchr(p + 1, '[')) {
        int ok = 1;
        for (int i = 1; i <= 16; i++)
            if (!isxdigit((unsigned char)p[i])) { ok = 0; break; }
        if (ok && p[17] == ']') {
            for (int i = 0; i < 16; i++) out[i] = (char)toupper((unsigned char)p[1 + i]);
            out[16] = 0;
            return 0;
        }
    }
    return -1;
}

/* BreRun's prepared folders for the title (or for BD and SP if the title isn't known). */
static void find_prepared(const char *title, List *out) {
    char base[PATHLEN];
    DIR *d;
    struct dirent *e;
    snprintf(base, sizeof base, "%s/nx2-brerun/native-switch", g_root);
    if (!(d = opendir(base))) return;
    while ((e = readdir(d))) {
        char p[PATHLEN], f1[PATHLEN], f2[PATHLEN];
        int ok = 0;
        if (title) {
            ok = !strncasecmp(e->d_name, title, 16) && e->d_name[16] == '-';
        } else {
            for (size_t i = 0; i < sizeof TITLE_PREFIXES / sizeof *TITLE_PREFIXES; i++)
                if (!strncasecmp(e->d_name, TITLE_PREFIXES[i], strlen(TITLE_PREFIXES[i]))) ok = 1;
        }
        if (!ok) continue;
        snprintf(p, sizeof p, "%s/%s", base, e->d_name);
        snprintf(f1, sizeof f1, "%s/.brerun-exefs-inventory-v1", p);
        snprintf(f2, sizeof f2, "%s/.brerun-exefs-content-v1", p);
        if (is_dir(p) && is_file(f1) && is_file(f2)) list_add(out, p);
    }
    closedir(d);
}

static int has_romfs_pack(const char *title) {
    char base[PATHLEN];
    DIR *d;
    struct dirent *e;
    int found = 0;
    snprintf(base, sizeof base, "%s/switch/nx2-brerun/contents/%s/mods", g_root, title);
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

static void dirname_of(const char *path, char *out) {
    snprintf(out, PATHLEN, "%s", path);
    char *s = strrchr(out, '/');
    if (s) *s = 0;
}

static void ips_build_id(const char *path, char out[33]) {
    const char *nm = strrchr(path, '/');
    nm = nm ? nm + 1 : path;
    for (int i = 0; i < 32; i++) out[i] = (char)toupper((unsigned char)nm[i]);
    out[32] = 0;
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
    ui_printf("\nFrom the official Luminescent Platinum 2.2F release (the BD or SP version),\n"
              "copy its whole " C_CYAN "exefs" C_RESET " folder to your SD card:\n"
              "  Brilliant Diamond:  /switch/lumi-switch2-fix/lumi/BD/exefs/\n"
              "  Shining Pearl:      /switch/lumi-switch2-fix/lumi/SP/exefs/\n"
              "The app needs the subsdk1 and the .ips file in it.\n");
}

static const char *game_name(const LumiGame *g, const char *bid) { return g ? g->name : bid; }

/* The subsdk1 that belongs with an .ips: next to it (or in an exefs folder beside it), else the one
 * this app knows for the game, else the only one, else ask. Returns -1 if cancelled. */
static int pick_sub(const char *ipspath, const LumiGame *game, const List *subs) {
    char idir[PATHLEN], idir_exefs[PATHLEN];
    dirname_of(ipspath, idir);
    snprintf(idir_exefs, sizeof idir_exefs, "%s/exefs", idir);
    for (int i = 0; i < subs->n; i++) {
        char sd[PATHLEN];
        dirname_of(subs->path[i], sd);
        if (!strcmp(sd, idir) || !strcmp(sd, idir_exefs)) return i;
    }
    for (int i = 0; i < subs->n && game; i++) {
        char h[65];
        file_hash(subs->path[i], h);
        if (!strcmp(h, game->subsdk1)) return i;
    }
    if (subs->n == 1) return 0;
    const char *items[MAXC];
    for (int i = 0; i < subs->n; i++) items[i] = rel(subs->path[i]);
    return ui_choose("Which Luminescent subsdk1 belongs to this game?", items, subs->n);
}

/* Home-screen mode: the game installed on the console (eShop or cartridge, with the 1.3.0 update),
 * launched from the HOME screen with kaiHEN's mods. Writes the patched subsdk1 to
 * kaihen/contents/<title>/exefs/ and a rewritten .ips to kaihen/exefs_patches/lumi-switch2-fix/,
 * and switches off Luminescent's own .ips there, which it replaces. */
static int run_home(const LumiGame *game, const char *ipspath, const List *subs) {
    char err[256], p[PATHLEN], exefs_dir[PATHLEN], ips_dir[PATHLEN], sub_dst[PATHLEN], ips_dst[PATHLEN];
    Buf sub_raw = {0}, ips_raw = {0}, out_mod = {0}, out_ips = {0};
    List conflicts = {0};
    int rc = -1;

    int isub = pick_sub(ipspath, game, subs);
    if (isub < 0) { ui_printf("Cancelled. Nothing was changed.\n"); return -1; }

    snprintf(exefs_dir, sizeof exefs_dir, "%s/kaihen/contents/%s/exefs", g_root, game->title_id);
    snprintf(ips_dir, sizeof ips_dir, "%s/kaihen/exefs_patches/lumi-switch2-fix", g_root);
    snprintf(sub_dst, sizeof sub_dst, "%s/subsdk1", exefs_dir);
    snprintf(ips_dst, sizeof ips_dst, "%s/%s.ips", ips_dir, game->build_id);

    /* other .ips files for this game in kaiHEN's patch folders (Luminescent's own, usually) */
    {
        char base[PATHLEN];
        DIR *d;
        struct dirent *e;
        snprintf(base, sizeof base, "%s/kaihen/exefs_patches", g_root);
        if ((d = opendir(base))) {
            while ((e = readdir(d))) {
                char dir[PATHLEN], f[PATHLEN];
                if (e->d_name[0] == '.' || !strcasecmp(e->d_name, "lumi-switch2-fix")) continue;
                join(dir, base, e->d_name);
                if (!is_dir(dir)) continue;
                DIR *d2 = opendir(dir);
                struct dirent *e2;
                if (!d2) continue;
                while ((e2 = readdir(d2)))
                    if (!strncasecmp(e2->d_name, game->build_id, 32) &&
                        (!strcasecmp(e2->d_name + 32, ".ips") || !strcasecmp(e2->d_name + 32, ".ips32"))) {
                        join(f, dir, e2->d_name);
                        list_add(&conflicts, f);
                    }
                closedir(d2);
            }
            closedir(d);
        }
    }

    ui_printf("\n  Game:          %s, installed on the console\n", game->name);
    ui_printf("                 (launched from the HOME screen with kaiHEN's mods)\n");
    ui_printf("  Luminescent:   %s\n", rel(subs->path[isub]));
    ui_printf("                 %s\n", rel(ipspath));
    ui_printf("  Will write:    %s\n", rel(sub_dst));
    ui_printf("                 %s\n", rel(ips_dst));
    for (int i = 0; i < conflicts.n; i++)
        ui_printf("  Will remove:   %s\n"
                  "                 (replaced by the new .ips; a copy goes in the backup)\n", rel(conflicts.path[i]));
    snprintf(p, sizeof p, "%s/kaihen/contents/%s/romfs", g_root, game->title_id);
    if (!is_dir(p))
        ui_printf(C_YELLOW "\n  Note: Luminescent's romfs was not found in\n  /kaihen/contents/%s/romfs/. Copy it there"
                  " too, or the game will start\n  without Luminescent's data." C_RESET "\n", game->title_id);
    ui_printf(C_YELLOW "\n  The game needs the 1.3.0 update installed. It uses the game's normal save,\n"
              "  and can't use a save from the unmodified game: play on a user profile with\n"
              "  no save for this game. Back up your saves and keep the console offline." C_RESET "\n\n");
    if (!LUMI_HOME_CONSOLE_TESTED) {
        ui_printf(C_YELLOW "This HOME-screen mode is new: its result is the same code as the tested builds,\n"
                  "but it hasn't been tested from the HOME screen on a console yet." C_RESET "\n");
        if (!ui_confirm("Patch and install anyway?", 1)) { ui_printf("Cancelled. Nothing was changed.\n"); return -1; }
    } else if (!ui_confirm("Patch and install?", 0)) {
        ui_printf("Cancelled. Nothing was changed.\n");
        return -1;
    }

    ui_printf("\nLoading files ...\n");
    ui_flush();
    if (read_file(subs->path[isub], &sub_raw) || read_file(ipspath, &ips_raw)) {
        fail_msg("Could not read Luminescent's files.");
        goto done;
    }
    {
        char hs[65], hi[65];
        sha256_hex(sub_raw.data, sub_raw.size, hs);
        sha256_hex(ips_raw.data, ips_raw.size, hi);
        if (strcmp(hs, game->subsdk1) || strcmp(hi, game->ips)) {
            fail_msg("These aren't the official Luminescent 2.2F files for this game.");
            ui_printf("The HOME-screen mode needs exactly those (subsdk1 and the .ips from the\n"
                      "Luminescent Platinum 2.2F %s release).\n", strstr(game->name, "Shining") ? "SP" : "BD");
            goto done;
        }
        ui_printf(C_GREEN "Inputs match %s + Luminescent 2.2F." C_RESET "\n", game->name);
    }
    {
        LumiStats st;
        g_last_pct = -1;
        int prc = lumi_patch_home(game, &sub_raw, &ips_raw, &out_mod, &out_ips, &st, log_cb, progress_cb, err, sizeof err);
        if (g_last_pct >= 0) ui_printf("\n");
        if (prc) { fail_msg(err); goto done; }
        char hm[65], hp[65];
        sha256_hex(out_mod.data, out_mod.size, hm);
        sha256_hex(out_ips.data, out_ips.size, hp);
        if (strcmp(hm, game->out_subsdk1) || strcmp(hp, game->out_home_ips)) {
            fail_msg("The result doesn't match the expected build. Nothing was changed.\n"
                     "Please report this on GitHub.");
            goto done;
        }
        ui_printf(C_GREEN "Result is identical to the expected build." C_RESET "\n");
    }

    /* back up what will be replaced or removed */
    char bdir[PATHLEN];
    {
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        char stamp[32] = "backup";
        if (tm) strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", tm);
        snprintf(bdir, sizeof bdir, "%s/switch/lumi-switch2-fix/backup/home-%s-%s", g_root, game->title_id, stamp);
        ui_printf("Backing up the current files ...\n");
        ui_flush();
        if (mkdirs(bdir)) { fail_msg("Could not create the backup folder. Nothing was changed."); goto done; }
        const char *srcs[MAXC + 2];
        int ns = 0;
        srcs[ns++] = sub_dst;
        srcs[ns++] = ips_dst;
        for (int i = 0; i < conflicts.n; i++) srcs[ns++] = conflicts.path[i];
        for (int i = 0; i < ns; i++) {
            if (!is_file(srcs[i])) continue;
            char dst[PATHLEN], ddir[PATHLEN];
            snprintf(dst, sizeof dst, "%s%s", bdir, rel(srcs[i]));
            dirname_of(dst, ddir);
            if (mkdirs(ddir) || copy_file(srcs[i], dst)) { fail_msg("Backup failed (SD card full?). Nothing was changed."); goto done; }
        }
    }

    /* install */
    ui_printf("Installing ...\n");
    ui_flush();
    {
        const char *what = "";
        int e = 0;
        const char *f = exefs_dir;
        if (mkdirs(exefs_dir) || mkdirs(ips_dir)) { what = "create folder"; e = errno; goto write_failed; }
        f = sub_dst;
        ui_printf("  %s\n", rel(f));
        if (replace_file(f, &out_mod, &what, &e)) goto write_failed;
        f = ips_dst;
        ui_printf("  %s\n", rel(f));
        if (replace_file(f, &out_ips, &what, &e)) goto write_failed;
        for (int i = 0; i < conflicts.n; i++) {
            f = conflicts.path[i];
            errno = 0;
            if (remove(f)) { what = "delete"; e = errno; goto write_failed; }
        }
        goto installed;
    write_failed:
        fail_msg("Writing to the SD card failed.");
        ui_printf("  Step:   %s\n  File:   %s\n  Reason: %s\n", what, rel(f), e ? strerror(e) : "unknown");
        ui_printf("\nThe game may not start correctly until this is fixed. Your previous files are\n"
                  "in %s\nRun this app again, or delete the file above yourself.\n", rel(bdir));
        goto done;
    }
installed:
    ui_printf(C_GREEN "\nDone! The patch is installed." C_RESET "\n\n");
    ui_printf("With kaiHEN running (and its mods on), launch %s from the\n"
              "HOME screen. Backup of the replaced files: %s\n", game->name, rel(bdir));
    rc = 0;

done:
    buf_free(&sub_raw); buf_free(&ips_raw); buf_free(&out_mod); buf_free(&out_ips);
    return rc;
}

int app_run(const char *root) {
    char err[256], p[PATHLEN];
    List subs = {0}, ipss = {0}, preps = {0};
    GameDirs games = {0};
    Buf main_raw = {0}, s0_raw = {0}, sub_raw = {0}, ips_raw = {0};
    Buf out_main = {0}, out_mod = {0}, inv_in = {0}, con_in = {0}, inv_out = {0}, con_out = {0};
    int rc = -1;
    g_root = root;

    ui_printf(C_CYAN "Luminescent Platinum: Switch 2 layout fix  v%s" C_RESET "\n", LUMI_FIX_VERSION);
    ui_printf("Unofficial. Not made or supported by Team Luminescent.\n\n");
    ui_printf("Looking for files on the SD card ...\n");
    ui_flush();

    /* 1. Luminescent's subsdk1 + .ips files */
    snprintf(p, sizeof p, "%s/switch/lumi-switch2-fix/lumi", root);
    find_lumi(p, 6, &subs, &ipss);
    snprintf(p, sizeof p, "%s/switch/nx2-brerun/contents", root);
    find_lumi(p, 5, &subs, &ipss);
    snprintf(p, sizeof p, "%s/kaihen", root);
    find_lumi(p, 3, &subs, &ipss);
    if (!ipss.n || !subs.n) {
        fail_msg(!ipss.n && !subs.n ? "Luminescent's exefs/subsdk1 and .ips were not found."
                 : !subs.n ? "Luminescent's exefs/subsdk1 was not found." : "Luminescent's .ips patch was not found.");
        print_lumi_help();
        goto done;
    }

    /* 2. the games imported in NX2 BreRun (or a manual copy of main + subsdk0) */
    snprintf(p, sizeof p, "%s/", root);
    find_games(p, 3, &games);
    snprintf(p, sizeof p, "%s/switch/lumi-switch2-fix/game", root);
    if (is_dir(p)) add_game_dir(&games, p);

    /* 3. what can be patched: each imported game paired with a Luminescent .ips for its build ID
     *    (NX2 BreRun), and each known game whose official Luminescent .ips was found (HOME screen) */
    int opt_ips[2 * MAXC], opt_game[2 * MAXC], nopt = 0;
    const LumiGame *opt_home[2 * MAXC] = {0};
    for (int j = 0; j < games.n && nopt < MAXC; j++) {
        const LumiGame *g = lumi_find_game(games.bid[j]);
        int best = -1;
        for (int i = 0; i < ipss.n; i++) {
            char bid[33];
            ips_build_id(ipss.path[i], bid);
            if (strcmp(bid, games.bid[j])) continue;
            if (best < 0) best = i;
            if (g) {
                char h[65];
                file_hash(ipss.path[i], h);
                if (!strcmp(h, g->ips)) { best = i; break; }
            }
        }
        if (best >= 0) { opt_ips[nopt] = best; opt_game[nopt] = j; nopt++; }
    }
    for (int k = 0; k < LUMI_NGAMES; k++) {
        const LumiGame *g = &LUMI_GAMES[k];
        for (int i = 0; i < ipss.n; i++) {
            char bid[33], h[65];
            ips_build_id(ipss.path[i], bid);
            if (strcmp(bid, g->build_id)) continue;
            file_hash(ipss.path[i], h);
            if (strcmp(h, g->ips)) continue;
            opt_ips[nopt] = i; opt_game[nopt] = -1; opt_home[nopt] = g; nopt++;
            break;
        }
    }
    if (!nopt) {
        fail_msg("None of your imported games matches the Luminescent files found.");
        ui_printf("\nLuminescent files were found for:\n");
        for (int i = 0; i < ipss.n; i++) {
            char bid[33];
            ips_build_id(ipss.path[i], bid);
            ui_printf("  %s\n", game_name(lumi_find_game(bid), bid));
        }
        ui_printf("\nImport that game in NX2 BreRun together with the 1.3.0 update, and launch the\n"
                  "plain game once. (BreRun puts it in a <game file>.nxbrerun folder.)\n");
        goto done;
    }
    int sel = 0;
    if (nopt > 1) {
        static char labels[2 * MAXC][PATHLEN];
        const char *items[2 * MAXC];
        for (int k = 0; k < nopt; k++) {
            int j = opt_game[k];
            if (opt_home[k])
                snprintf(labels[k], PATHLEN, "%s - HOME screen (installed eShop or cartridge copy)", opt_home[k]->name);
            else
                snprintf(labels[k], PATHLEN, "%s - NX2 BreRun (%s)", game_name(lumi_find_game(games.bid[j]), games.bid[j]),
                         rel(games.path[j]));
            items[k] = labels[k];
        }
        sel = ui_choose("What do you want to patch?", items, nopt);
        if (sel < 0) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
    }
    if (opt_home[sel]) {
        rc = run_home(opt_home[sel], ipss.path[opt_ips[sel]], &subs);
        goto done;
    }
    const char *gdir = games.path[opt_game[sel]];
    const char *ipspath = ipss.path[opt_ips[sel]];
    char build_id[33];
    memcpy(build_id, games.bid[opt_game[sel]], 33);
    const LumiGame *game = lumi_find_game(build_id);

    /* 4. the subsdk1 that belongs with that .ips */
    int isub = pick_sub(ipspath, game, &subs);
    if (isub < 0) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }

    /* 5. NX2 BreRun's prepared folder for that game */
    char title[17] = "";
    if (game) snprintf(title, sizeof title, "%s", game->title_id);
    else title_from_path(gdir, title);
    find_prepared(title[0] ? title : NULL, &preps);
    int iprep = pick("NX2 BreRun prepared folder", &preps, NULL);
    if (iprep == -2) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
    if (iprep < 0) {
        fail_msg("NX2 BreRun's prepared folder for the game was not found.");
        ui_printf("\nLaunch the plain game once from NX2 BreRun so it prepares it, then run this\n"
                  "app again. (Looking in /nx2-brerun/native-switch/%s%s.)\n", title[0] ? title : "", title[0] ? "-..." : "");
        goto done;
    }
    const char *prep = preps.path[iprep];

    char s0path[PATHLEN];
    snprintf(s0path, sizeof s0path, "%s/subsdk0", gdir);
    if (!is_file(s0path)) snprintf(s0path, sizeof s0path, "%s/exefs/subsdk0", prep);

    ui_printf("\n  Game:          %s\n", game_name(game, build_id));
    ui_printf("                 %s\n", rel(gdir));
    ui_printf("  Luminescent:   %s\n", rel(subs.path[isub]));
    ui_printf("                 %s\n", rel(ipspath));
    ui_printf("  Install into:  %s\n", rel(prep));
    if (title[0] && !has_romfs_pack(title))
        ui_printf(C_YELLOW "\n  Note: Luminescent's romfs mod pack was not found in\n"
                  "  /switch/nx2-brerun/contents/%s/mods/. Install it too (see the\n"
                  "  README), or the game will start without Luminescent's data." C_RESET "\n", title);
    ui_printf("\n");
    if (!ui_confirm("Patch and install?", 0)) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }

    /* 6. load + check */
    ui_printf("\nLoading files ...\n");
    ui_flush();
    snprintf(p, sizeof p, "%s/main", gdir);
    if (read_file(p, &main_raw) || read_file(s0path, &s0_raw) || read_file(subs.path[isub], &sub_raw) ||
        read_file(ipspath, &ips_raw)) {
        fail_msg("Could not read one of the input files (or not enough memory).");
        goto done;
    }
    {
        char h[4][65];
        const char *names[4] = {"main", "subsdk0", "subsdk1", ".ips"};
        const char *want[4] = {game ? game->main : "", game ? game->subsdk0 : "", game ? game->subsdk1 : "",
                               game ? game->ips : ""};
        const Buf *bufs[4] = {&main_raw, &s0_raw, &sub_raw, &ips_raw};
        int known = game != NULL;
        for (int i = 0; i < 4; i++) {
            sha256_hex(bufs[i]->data, bufs[i]->size, h[i]);
            if (strcmp(h[i], want[i])) {
                if (known) ui_printf(C_YELLOW "\nWARNING: these files don't match the versions this app knows:" C_RESET "\n");
                if (game) ui_printf(C_YELLOW "  %s" C_RESET "\n", names[i]);
                known = 0;
            }
        }
        if (!known) {
            if (!game) ui_printf(C_YELLOW "\nWARNING: this app doesn't know this game or version." C_RESET "\n");
            ui_printf("Brilliant Diamond 1.3.0 and Shining Pearl 1.3.0 with Luminescent 2.2F are\n"
                      "tested. Other versions might not work.\n");
            if (!ui_confirm("Try anyway, at your own risk?", 1)) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
        } else if (!game->console_tested) {
            ui_printf(C_YELLOW "\nThese files match %s + Luminescent 2.2F, but this game hasn't\n"
                      "been tested on a console yet. Back up your saves." C_RESET "\n", game->name);
            if (!ui_confirm("Try it?", 1)) { ui_printf("Cancelled. Nothing was changed.\n"); goto done; }
        } else {
            ui_printf(C_GREEN "Inputs match the tested versions (%s + Luminescent 2.2F)." C_RESET "\n", game->name);
        }

        /* 7. patch */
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
        if (known) {
            if (strcmp(om, game->out_main) || strcmp(os, game->out_subsdk1)) {
                fail_msg("The result doesn't match the expected build. Nothing was changed.\n"
                         "Please report this on GitHub.");
                goto done;
            }
            ui_printf(C_GREEN "Result is identical to the %s." C_RESET "\n",
                      game->console_tested ? "build tested on a Switch 2" : "expected build");
        }
    }

    /* 8. BreRun fingerprint lists */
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

    /* 9. back up what will be replaced */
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

    /* 10. install */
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
         * early test builds of the app (which wrote *.new files) must go. */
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
