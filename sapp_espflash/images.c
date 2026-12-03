/* Images on the SD card, see images.h. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "board.h"
#include "images.h"

static char s_dir[IMG_DIR_MAX] = IMG_DIR_DEFAULT;
static char s_bdir[IMG_DIR_MAX + 8] = IMG_DIR_DEFAULT "/backup";

void img_set_dir(const char *dir)
{
    snprintf(s_dir, sizeof(s_dir), "%s", dir && dir[0] ? dir : IMG_DIR_DEFAULT);
    snprintf(s_bdir, sizeof(s_bdir), "%s/backup", s_dir);
}

const char *img_dir(void)
{
    return s_dir;
}

const char *img_backup_dir(void)
{
    return s_bdir;
}

static bool read_whole(const char *path, char **out, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    char *b = malloc(FARGS_MAX_JSON + 1);
    if (!b) {
        fclose(f);
        return false;
    }
    size_t n = fread(b, 1, FARGS_MAX_JSON + 1, f);
    fclose(f);
    b[n] = 0;
    *out = b;
    *len = n;
    return true;
}

static bool file_size(const char *path, uint32_t *size)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 0x7FFFFFFF) {
        return false;
    }
    *size = (uint32_t)st.st_size;
    return true;
}

static bool name_ok(const char *name)
{
    return name && name[0] && name[0] != '.' && !strchr(name, '/') && !strchr(name, '\\') && strlen(name) < IMG_NAME_MAX;
}

/* Offset from "<name>.offset" or "<stem>.offset" next to a .bin. */
static bool sidecar_offset(const char *bin, uint32_t *off)
{
    char n1[IMG_NAME_MAX + 8], n2[IMG_NAME_MAX + 8], path[IMG_NAME_MAX + IMG_DIR_MAX + 16];
    img_sidecar_names(bin, n1, n2, sizeof(n1));
    const char *names[2] = {n1, n2};
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/%s", s_dir, names[i]);
        FILE *f = fopen(path, "r");
        if (f) {
            char line[32] = "";
            if (fgets(line, sizeof(line), f)) {
                fclose(f);
                return off_parse(line, off);
            }
            fclose(f);
        }
    }
    return false;
}

static int cmp_info(const void *a, const void *b)
{
    return strcmp(((const img_info_t *)a)->name, ((const img_info_t *)b)->name);
}

int img_list(img_info_t *out, int max)
{
    if (!board_sd_mounted()) {
        return 0;
    }
    DIR *d = opendir(s_dir);
    if (!d) {
        return 0;
    }
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        if (!name_ok(e->d_name)) {
            continue;
        }
        char path[IMG_NAME_MAX + IMG_DIR_MAX + 40];
        snprintf(path, sizeof(path), "%s/%s", s_dir, e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) {
            continue;
        }
        bool dir = S_ISDIR(st.st_mode);
        char jpath[sizeof(path) + 24];
        snprintf(jpath, sizeof(jpath), "%s/flasher_args.json", path);
        struct stat js;
        img_kind_t k = img_classify(e->d_name, dir, dir && stat(jpath, &js) == 0);
        if (k == IMG_NONE) {
            continue;
        }
        img_info_t *r = &out[n];
        memset(r, 0, sizeof(*r));
        snprintf(r->name, sizeof(r->name), "%s", e->d_name);
        r->kind = k;
        if (k == IMG_BUILD) {
            char *json;
            size_t jl;
            fargs_t *fa = malloc(sizeof(*fa));
            if (fa && read_whole(jpath, &json, &jl)) {
                if (fargs_parse(json, jl, fa) == FARGS_OK) {
                    snprintf(r->chip, sizeof(r->chip), "%s", fa->chip);
                    snprintf(r->flash_size, sizeof(r->flash_size), "%s", fa->size);
                    r->nfiles = fa->nfiles;
                    for (int i = 0; i < fa->nfiles; i++) {
                        char fp[sizeof(path) + FARGS_PATH_MAX + 2];
                        uint32_t sz;
                        snprintf(fp, sizeof(fp), "%s/%s", path, fa->files[i].path);
                        if (file_size(fp, &sz)) {
                            r->bytes += sz;
                        }
                    }
                } else {
                    r->nfiles = 0;      /* listed, but refused when started: img_plan says why */
                }
                free(json);
            }
            free(fa);
        } else {
            r->nfiles = 1;
            r->bytes = (uint64_t)st.st_size;
            if (k == IMG_MERGED) {
                r->has_offset = true;
                r->offset = 0;
            } else {
                r->has_offset = sidecar_offset(e->d_name, &r->offset);
            }
        }
        n++;
    }
    closedir(d);
    qsort(out, (size_t)n, sizeof(out[0]), cmp_info);
    return n;
}

bool img_plan(const char *name, bool have_off, uint32_t off, img_plan_t *out, char *err, size_t errcap)
{
    memset(out, 0, sizeof(*out));
    if (!board_sd_mounted()) {
        snprintf(err, errcap, "No SD card");
        return false;
    }
    if (!name_ok(name)) {
        snprintf(err, errcap, "Bad image name");
        return false;
    }
    char path[IMG_NAME_MAX + IMG_DIR_MAX + 8];
    snprintf(path, sizeof(path), "%s/%s", s_dir, name);
    struct stat st;
    if (stat(path, &st) != 0) {
        snprintf(err, errcap, "No image named %s in %s", name, s_dir);
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        char jpath[sizeof(path) + 24];
        snprintf(jpath, sizeof(jpath), "%s/flasher_args.json", path);
        char *json;
        size_t jl;
        if (!read_whole(jpath, &json, &jl)) {
            snprintf(err, errcap, "%s has no flasher_args.json", name);
            return false;
        }
        fargs_t *fa = malloc(sizeof(*fa));
        fargs_err_t fe = fa ? fargs_parse(json, jl, fa) : FARGS_SYNTAX;
        free(json);
        if (fe != FARGS_OK) {
            snprintf(err, errcap, "%s", fargs_err_text(fe));
            free(fa);
            return false;
        }
        snprintf(out->chip, sizeof(out->chip), "%s", fa->chip);
        snprintf(out->flash_size, sizeof(out->flash_size), "%s", fa->size);
        region_t reg[FARGS_MAX_FILES];
        for (int i = 0; i < fa->nfiles; i++) {
            plan_file_t *f = &out->files[i];
            f->off = fa->files[i].offset;
            snprintf(f->path, sizeof(f->path), "%s/%s", path, fa->files[i].path);
            if (!file_size(f->path, &f->len) || f->len == 0) {
                snprintf(err, errcap, "%s is missing or empty", fa->files[i].path);
                free(fa);
                return false;
            }
            reg[i] = (region_t){f->off, f->len};
        }
        out->nfiles = fa->nfiles;
        free(fa);
        int bad;
        regcheck_t rc = regions_check(reg, out->nfiles, 0, &bad);
        if (rc != REG_OK) {
            snprintf(err, errcap, "%s", regcheck_text(rc));
            return false;
        }
        return true;
    }
    img_kind_t k = img_classify(name, false, false);
    if (k == IMG_NONE) {
        snprintf(err, errcap, "%s is not a .bin file or an idf.py build folder", name);
        return false;
    }
    uint32_t o = 0;
    if (k == IMG_MERGED) {
        if (have_off && off != 0) {
            snprintf(err, errcap, "A merged image is written at 0x0");
            return false;
        }
    } else if (have_off) {
        o = off;
    } else if (!sidecar_offset(name, &o)) {
        snprintf(err, errcap, "%s needs an offset: give one, or put it in %s.offset", name, name);
        return false;
    }
    if (!off_valid(o)) {
        snprintf(err, errcap, "The offset must be a multiple of 4096");
        return false;
    }
    plan_file_t *f = &out->files[0];
    f->off = o;
    snprintf(f->path, sizeof(f->path), "%s", path);
    if (!file_size(path, &f->len) || f->len == 0) {
        snprintf(err, errcap, "%s is empty", name);
        return false;
    }
    out->nfiles = 1;
    return true;
}

void img_make_dirs(void)
{
    if (!board_sd_mounted()) {
        return;
    }
    mkdir(s_dir, 0775);
    mkdir(s_bdir, 0775);
}
