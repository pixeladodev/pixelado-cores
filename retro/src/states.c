/* See states.h. A C port of the DS core's states_store plus its Party load (emu.cpp's load_state_party),
 * adapted to libretro: the save RAM is not in the state, so <slot>.srm carries it and a load replaces the live
 * save RAM whole, from the .srm, and writes the game's own save file whole and atomically from the same bytes. */
#include "px.h"
#include "states.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PX_GPSP_STATE_VERSION 0x00010004u   /* gpSP's savestate.h GBA_STATE_VERSION */
#define PX_STATES_MAGIC 0x50585431u         /* our mix: "PX1T" -- change it when gpSP's version moves */

/* (31 bits: it travels as a signed number in HELLO, and Party takes a negative one for "unknown") */
uint32_t px_states_version(void) { return ((PX_GPSP_STATE_VERSION * 2654435761u) ^ PX_STATES_MAGIC) & 0x7FFFFFFFu; }

const char *px_states_why_name(int why)
{
    switch (why) {
    case PX_STATES_OK: return "ok";
    case PX_STATES_ONLINE: return "online";
    case PX_STATES_VERSION: return "version";
    case PX_STATES_MISSING: return "missing";
    case PX_STATES_SPACE: return "space";
    case PX_STATES_UNSUPPORTED: return "unsupported";
    default: return "io";
    }
}

static const char *states_dir(void)
{
    const char *d = getenv("PIXELADO_STATES_DIR");
    return d && *d ? d : NULL;
}

int px_states_on(void) { return states_dir() != NULL; }

static void mkdirs(const char *dir)
{
    char tmp[1100];
    size_t i, n = strlen(dir);
    if (n >= sizeof tmp) return;
    memcpy(tmp, dir, n + 1);
    for (i = 1; i <= n; i++)
        if (tmp[i] == '/' || tmp[i] == 0) {
            char c = tmp[i];
            tmp[i] = 0;
            mkdir(tmp, 0755);
            tmp[i] = c;
        }
}

static int online_now(void)
{
    /* (in a room: a session with a peer. In autodiscovery: only while the link is being used,
     * px_link_using() -- plugged with a peer and the game on it, PA-EMU-026) */
    return px_link_is_auto() ? px_link_using() : px_link_peers() > 1;
}

/* ---- files: .tmp whole and fsynced, then renamed; a failure removes the .tmp and classifies space vs io ---- */
static int io_why(void) { return errno == ENOSPC ? PX_STATES_SPACE : PX_STATES_IO; }

static void fsync_dir(const char *path)
{
    char d[1024];
    const char *s = strrchr(path, '/');
    int fd;
    if (!s || (size_t)(s - path) >= sizeof d) return;
    memcpy(d, path, (size_t)(s - path));
    d[s - path] = 0;
    fd = open(d[0] ? d : ".", O_RDONLY);
    if (fd >= 0) { (void)fsync(fd); close(fd); }
}

static int write_tmp(const char *path, const void *data, size_t len, const px_states_fault *fault, int *why)
{
    char tmp[1200];
    FILE *f;
    size_t n = len;
    int ok, e;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (fault && fault->no_space) { *why = PX_STATES_SPACE; return 0; }
    f = fopen(tmp, "wb");
    if (!f) { *why = io_why(); return 0; }
    if (fault && fault->cut_after >= 0 && (size_t)fault->cut_after < n) n = (size_t)fault->cut_after;
    ok = n == 0 || fwrite(data, 1, n, f) == n;
    e = errno;
    if (fault && fault->cut_after >= 0 && n < len) ok = 0;
    ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (!ok && errno) e = errno;
    if (fclose(f) != 0) { ok = 0; if (errno) e = errno; }
    if (!ok) {
        remove(tmp);
        errno = e;
        *why = (fault && fault->cut_after >= 0 && n < len) ? PX_STATES_IO : io_why();
        return 0;
    }
    *why = PX_STATES_OK;
    return 1;
}

static int rename_tmp(const char *path, int *why)
{
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (rename(tmp, path) != 0) {
        *why = io_why();
        remove(tmp);
        return 0;
    }
    fsync_dir(path);
    *why = PX_STATES_OK;
    return 1;
}

static int write_atomic(const char *path, const void *data, size_t len, const px_states_fault *fault, int *why)
{
    return write_tmp(path, data, len, fault, why) && rename_tmp(path, why);
}

static int read_whole(const char *path, uint8_t **out, size_t *len, int *why)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = NULL;
    size_t n = 0, cap = 0;
    if (!f) { *why = errno == ENOENT ? PX_STATES_MISSING : PX_STATES_IO; return 0; }
    for (;;) {
        size_t got;
        if (n == cap) {
            uint8_t *nb;
            cap = cap ? cap * 2 : 65536;
            nb = realloc(b, cap);
            if (!nb) { free(b); fclose(f); *why = PX_STATES_IO; return 0; }
            b = nb;
        }
        got = fread(b + n, 1, cap - n, f);
        if (got == 0) break;
        n += got;
    }
    if (ferror(f)) { free(b); fclose(f); *why = PX_STATES_IO; return 0; }
    fclose(f);
    *out = b;
    *len = n;
    *why = PX_STATES_OK;
    return 1;
}

/* ---- the .pic: 32-byte little-endian header, then XRGB8888 rows with no padding ---- */
typedef struct px_pic {
    uint16_t version, width, height, format;
    uint32_t statever;
    uint64_t unix_time;
} px_pic;

static void pic_pack(const px_pic *p, uint8_t out[32])
{
    int i;
    memset(out, 0, 32);
    memcpy(out, "PXSP", 4);
    out[4] = (uint8_t)p->version; out[5] = (uint8_t)(p->version >> 8);
    out[6] = (uint8_t)p->width; out[7] = (uint8_t)(p->width >> 8);
    out[8] = (uint8_t)p->height; out[9] = (uint8_t)(p->height >> 8);
    out[10] = (uint8_t)p->format; out[11] = (uint8_t)(p->format >> 8);
    for (i = 0; i < 4; i++) out[12 + i] = (uint8_t)(p->statever >> (8 * i));
    for (i = 0; i < 8; i++) out[16 + i] = (uint8_t)(p->unix_time >> (8 * i));
}

static int pic_unpack(const uint8_t *d, size_t len, px_pic *o)
{
    px_pic p;
    int i;
    if (!d || len < 32 || memcmp(d, "PXSP", 4)) return 0;
    p.version = (uint16_t)(d[4] | (d[5] << 8));
    p.width = (uint16_t)(d[6] | (d[7] << 8));
    p.height = (uint16_t)(d[8] | (d[9] << 8));
    p.format = (uint16_t)(d[10] | (d[11] << 8));
    p.statever = 0;
    p.unix_time = 0;
    for (i = 0; i < 4; i++) p.statever |= (uint32_t)d[12 + i] << (8 * i);
    for (i = 0; i < 8; i++) p.unix_time |= (uint64_t)d[16 + i] << (8 * i);
    if (p.version != 1 || p.format != 1) return 0;
    *o = p;
    return 1;
}

/* ---- one file set: every .tmp whole first, then .pic, .srm, .state renamed back to back; a crash between
 * the renames is caught on load by <name>.meta (crc32 of the state and of the .srm, renamed last, so a set
 * whose renames did not all land refuses instead of loading a new save under an old state) ---- */
static uint32_t crc32_of(const uint8_t *d, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    int k;
    for (i = 0; i < n; i++) {
        c ^= d[i];
        for (k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return c ^ 0xFFFFFFFFu;
}
static int write_set(const char *dir, const char *name, const uint8_t *state, size_t state_len,
                     const uint32_t *pixels, int w, int h, const uint8_t *srm, size_t srm_len,
                     const px_states_fault *fault, int *why)
{
    char base[1100], path[1200];
    px_pic pic;
    uint8_t *body = NULL;
    size_t body_len = 0;
    int have_pic = w > 0 && h > 0, have_srm = srm && srm_len > 0, ok = 0;
    snprintf(base, sizeof base, "%s/%s", dir, name);
    if (have_pic) {
        if (!pixels) { *why = PX_STATES_IO; return 0; }
        body_len = 32 + (size_t)w * (size_t)h * 4;
        body = malloc(body_len);
        if (!body) { *why = PX_STATES_IO; return 0; }
        memset(&pic, 0, sizeof pic);
        pic.version = 1; pic.width = (uint16_t)w; pic.height = (uint16_t)h; pic.format = 1;
        pic.statever = px_states_version();
        pic.unix_time = (uint64_t)time(NULL);
        pic_pack(&pic, body);
        memcpy(body + 32, pixels, (size_t)w * (size_t)h * 4);
    }
    if (have_pic) {
        snprintf(path, sizeof path, "%s.pic", base);
        if (!write_tmp(path, body, body_len, fault, why)) goto cleanup;
    }
    if (have_srm) {
        snprintf(path, sizeof path, "%s.srm", base);
        if (!write_tmp(path, srm, srm_len, fault, why)) goto cleanup;
    }
    snprintf(path, sizeof path, "%s.state", base);
    if (!write_tmp(path, state, state_len, fault, why)) goto cleanup;
    if (have_pic) {
        snprintf(path, sizeof path, "%s.pic", base);
        if (!rename_tmp(path, why)) goto cleanup;
    }
    if (have_srm) {
        snprintf(path, sizeof path, "%s.srm", base);
        if (!rename_tmp(path, why)) goto cleanup_state_tmp;
    }
    snprintf(path, sizeof path, "%s.state", base);
    ok = rename_tmp(path, why);
    if (ok) {   /* (the marker last: its crcs describe exactly the set now on the card) */
        uint8_t meta[8];
        uint32_t cs = crc32_of(state, state_len), cr = have_srm ? crc32_of(srm, srm_len) : 0;
        int i;
        for (i = 0; i < 4; i++) meta[i] = (uint8_t)(cs >> (8 * i));
        for (i = 0; i < 4; i++) meta[4 + i] = (uint8_t)(cr >> (8 * i));
        snprintf(path, sizeof path, "%s.meta", base);
        ok = write_atomic(path, meta, sizeof meta, fault, why);
    }
    goto done;
cleanup_state_tmp:
    snprintf(path, sizeof path, "%s.state.tmp", base);
    remove(path);
    goto done;
cleanup:
    if (have_pic) { snprintf(path, sizeof path, "%s.pic.tmp", base); remove(path); }
    if (have_srm) { snprintf(path, sizeof path, "%s.srm.tmp", base); remove(path); }
    snprintf(path, sizeof path, "%s.state.tmp", base);
    remove(path);
done:
    free(body);
    return ok;
}

/* ---- the slot check: .state there, .pic carrying our statever, sizes as the core expects ---- */
static int check_slot(const char *dir, const char *name, uint8_t **state_out, size_t *state_len,
                      uint8_t **srm_out, size_t *srm_len, int *why)
{
    char path[1200];
    uint8_t *pic = NULL;
    size_t pic_len = 0, ram_size = 0;
    px_pic p;
    *srm_out = NULL;
    *srm_len = 0;
    (void)px_core_save_ram(&ram_size);
    snprintf(path, sizeof path, "%s/%s.state", dir, name);
    if (!read_whole(path, state_out, state_len, why)) return 0;   /* (missing, or unreadable) */
    if (!px_core_serialize_size() || *state_len != px_core_serialize_size()) {
        *why = PX_STATES_VERSION;
        goto fail;
    }
    snprintf(path, sizeof path, "%s/%s.pic", dir, name);
    if (!read_whole(path, &pic, &pic_len, why)) { *why = PX_STATES_VERSION; goto fail; }
    if (!pic_unpack(pic, pic_len, &p) || p.statever != px_states_version()) { *why = PX_STATES_VERSION; goto fail; }
    free(pic);
    pic = NULL;
    if (ram_size > 0) {
        snprintf(path, sizeof path, "%s/%s.srm", dir, name);
        if (!read_whole(path, srm_out, srm_len, why)) goto fail;   /* (missing .srm: it reports itself) */
        if (*srm_len != ram_size) { *why = PX_STATES_VERSION; goto fail; }
    }
    {   /* (a crash between the renames: the .meta crcs no longer describe the files -- refuse, change nothing;
         * a slot saved before .meta existed has none and loads as before) */
        uint8_t *meta = NULL;
        size_t meta_len = 0;
        snprintf(path, sizeof path, "%s/%s.meta", dir, name);
        if (read_whole(path, &meta, &meta_len, why)) {
            uint32_t cs = 0, cr = 0;
            int i;
            if (meta_len != 8) { free(meta); *why = PX_STATES_VERSION; goto fail; }
            for (i = 0; i < 4; i++) cs |= (uint32_t)meta[i] << (8 * i);
            for (i = 0; i < 4; i++) cr |= (uint32_t)meta[4 + i] << (8 * i);
            free(meta);
            if (crc32_of(*state_out, *state_len) != cs ||
                (ram_size > 0 && *srm_out && crc32_of(*srm_out, *srm_len) != cr)) {
                *why = PX_STATES_VERSION;
                goto fail;
            }
        }
    }
    return 1;
fail:
    free(pic);
    free(*state_out);
    *state_out = NULL;
    free(*srm_out);
    *srm_out = NULL;
    return 0;
}

/* the last frame as XRGB8888 rows (the core gives RGB565; no HUD, no toasts, not scaled) */
static uint32_t *capture_pic(int *w, int *h)
{
    int fw = 0, fh = 0, pitch = 0, x, y;
    const uint16_t *src = px_core_frame(&fw, &fh, &pitch);
    uint32_t *out;
    if (!src || fw <= 0 || fh <= 0) return NULL;
    out = malloc((size_t)fw * (size_t)fh * 4);
    if (!out) return NULL;
    for (y = 0; y < fh; y++)
        for (x = 0; x < fw; x++) {
            const uint32_t v = src[y * pitch + x];
            const uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            out[y * fw + x] = 0xFF000000u | ((r << 3) | (r >> 2)) << 16 | ((g << 2) | (g >> 4)) << 8 | ((b << 3) | (b >> 2));
        }
    *w = fw;
    *h = fh;
    return out;
}

static int slot_name(int slot, char *out, size_t cap)
{
    if (slot < 1 || slot > 8) return 0;
    snprintf(out, cap, "%d", slot);
    return 1;
}

int px_states_save(int slot, const px_states_fault *fault)
{
    const char *dir = states_dir();
    char name[16];
    uint8_t *state = NULL, *srm = NULL;
    uint32_t *pixels = NULL;
    size_t n, srm_len = 0;
    int w = 0, h = 0, why = PX_STATES_OK, ok;
    long long t0;
    if (!dir || !slot_name(slot, name, sizeof name)) return PX_STATES_UNSUPPORTED;
    if (online_now()) return PX_STATES_ONLINE;
    mkdirs(dir);
    n = px_core_serialize_size();
    if (!n) return PX_STATES_UNSUPPORTED;
    state = malloc(n);
    if (!state) return PX_STATES_IO;
    t0 = px_now_ms();
    if (!px_core_serialize(state, n)) { free(state); return PX_STATES_IO; }
    {
        uint8_t *ram = px_core_save_ram(&srm_len);
        if (ram && srm_len) {
            srm = malloc(srm_len);
            if (!srm) { free(state); return PX_STATES_IO; }   /* (never a state without its save) */
            memcpy(srm, ram, srm_len);
        } else
            srm_len = 0;
    }
    pixels = capture_pic(&w, &h);
    ok = write_set(dir, name, state, n, pixels, w, h, srm, srm_len, fault, &why);
    px_log("[states] %s slot %d: %lld ms, %zu bytes%s", ok ? "saved" : "NOT saved", slot,
           px_now_ms() - t0, n, ok ? "" : " (refused)");
    free(state);
    free(srm);
    free(pixels);
    return ok ? PX_STATES_OK : why;
}

/* back to the game as it was. Its save RAM may be newer than the file (a write that was still pending), so it is marked
 * to be written again, whole, by px_core_save */
static void roll_back(const uint8_t *state, size_t len, const uint8_t *srm, size_t srm_len)
{
    if (!px_core_unserialize(state, len)) px_log("[states] the game could not be put back; undo.state has it");
    if (srm && srm_len && px_core_save_ram_replace(srm, srm_len)) px_core_save_dirty();
}

int px_states_load(int slot, const px_states_fault *fault)
{
    const char *dir = states_dir();
    char name[16];
    uint8_t *state = NULL, *srm = NULL, *undo_state = NULL, *undo_srm = NULL;
    uint32_t *pixels = NULL;
    size_t state_len = 0, srm_len = 0, undo_len = 0, undo_srm_len = 0;
    int w = 0, h = 0, why = PX_STATES_OK, ok = 0;
    long long t0;
    const char *save_path;
    if (!dir || !slot_name(slot, name, sizeof name)) return PX_STATES_UNSUPPORTED;
    if (online_now()) return PX_STATES_ONLINE;
    mkdirs(dir);
    if (!check_slot(dir, name, &state, &state_len, &srm, &srm_len, &why)) return why;
    t0 = px_now_ms();
    /* the undo copy first: the current state, picture and save RAM as they were, on the card before anything */
    undo_len = px_core_serialize_size();
    undo_state = malloc(undo_len ? undo_len : 1);
    if (!undo_state || !px_core_serialize(undo_state, undo_len)) { free(undo_state); free(state); free(srm); return PX_STATES_IO; }
    {
        uint8_t *ram = px_core_save_ram(&undo_srm_len);
        if (ram && undo_srm_len) {
            undo_srm = malloc(undo_srm_len);
            if (!undo_srm) { free(undo_state); free(state); free(srm); return PX_STATES_IO; }
            memcpy(undo_srm, ram, undo_srm_len);
        } else
            undo_srm_len = 0;
    }
    pixels = capture_pic(&w, &h);
    if (!write_set(dir, "undo", undo_state, undo_len, pixels, w, h, undo_srm, undo_srm_len, fault, &why)) {
        free(undo_state); free(undo_srm); free(pixels); free(state); free(srm);
        return why;   /* (io/space: refused, the game untouched) */
    }
    save_path = px_core_save_path();
    if (!px_core_unserialize(state, state_len)) {
        roll_back(undo_state, undo_len, undo_srm, undo_srm_len);
        px_log("[states] slot %d couldn't be loaded (rolled back)", slot);
        free(undo_state); free(undo_srm); free(pixels); free(state); free(srm);
        return PX_STATES_VERSION;
    }
    /* the loaded save RAM whole, live and on the card (written before answering, never a mix) */
    if (srm && srm_len && !px_core_save_ram_replace(srm, srm_len)) {
        roll_back(undo_state, undo_len, undo_srm, undo_srm_len);
        free(undo_state); free(undo_srm); free(pixels); free(state); free(srm);
        return PX_STATES_IO;
    }
    if (save_path && srm && srm_len && !write_atomic(save_path, srm, srm_len, fault, &why)) {
        roll_back(undo_state, undo_len, undo_srm, undo_srm_len);   /* (why stays: the write that failed) */
        px_log("[states] slot %d: its save could not be written (rolled back)", slot);
        free(undo_state); free(undo_srm); free(pixels); free(state); free(srm);
        return why;
    }
    px_log("[states] loaded slot %d: %lld ms, %zu bytes", slot, px_now_ms() - t0, state_len);
    ok = 1;
    free(undo_state); free(undo_srm); free(pixels); free(state); free(srm);
    return ok ? PX_STATES_OK : why;
}
