/* See sd_format.h. */
#include "sd_format.h"
#include <stdbool.h>
#include <string.h>

static bool same_card(const board_sd_found_t *a, const board_sd_found_t *b)
{
    return a->bytes == b->bytes && a->serial == b->serial && a->maker == b->maker && a->made == b->made &&
           !memcmp(a->name, b->name, sizeof(a->name));
}

static board_sd_kind_t kind_of(sd_fs_t fs)
{
    switch (fs) {
    case SD_FS_FAT: return BOARD_SD_FAT;
    case SD_FS_EXFAT: return BOARD_SD_EXFAT;
    case SD_FS_BLANK: return BOARD_SD_BLANK;
    case SD_FS_UNFINISHED: return BOARD_SD_UNFINISHED;
    case SD_FS_OTHER: return BOARD_SD_OTHER;
    default: return BOARD_SD_UNREADABLE;
    }
}

void sd_look(const sd_card_t *c, uint8_t *buf, board_sd_found_t *out)
{
    board_sd_found_t two[2];
    memset(two, 0, sizeof(two));
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < 2; i++) {
        uint32_t sectors = 0;
        const int err = c->open(c->disk.ctx, SD_SPEED_LOWEST, &two[i], &sectors);
        if (err) {
            out->kind = i == 0 && err == SD_OPEN_SILENT ? BOARD_SD_NONE : BOARD_SD_UNREADABLE;
            return;
        }
        two[i].kind = sectors ? kind_of(sd_fs_look(&c->disk, sectors, buf, &two[i].sum)) : BOARD_SD_OTHER;
        c->close(c->disk.ctx);
    }
    if (same_card(&two[0], &two[1]) && two[0].kind == two[1].kind && two[0].sum == two[1].sum) {
        *out = two[0];
    } else {
        out->kind = BOARD_SD_UNREADABLE;
    }
}

sd_format_t sd_format(const sd_card_t *c, const board_sd_found_t *want, const sd_fat32_t *plan, uint32_t id, uint8_t *buf)
{
    board_sd_found_t now;
    sd_look(c, buf, &now);
    if (now.kind == BOARD_SD_UNREADABLE) {
        return SD_FORMAT_UNREAD;
    }
    if (now.kind < BOARD_SD_FAT || now.kind != want->kind || !same_card(&now, want) || (want->kind != BOARD_SD_FAT && now.sum != want->sum)) {
        return SD_FORMAT_CHANGED;
    }
    sd_format_t r = SD_FORMAT_UNREAD;
    for (int i = 0; i < c->speeds; i++) {
        uint32_t sectors = 0;
        memset(&now, 0, sizeof(now));
        if (c->open(c->disk.ctx, i, &now, &sectors)) {
            continue;                   /* slower */
        }
        /* Before every first write, also of a second try. */
        const bool same = same_card(&now, want) && sectors == plan->sectors;
        const int err = same ? sd_fat32_format(&c->disk, plan, id, buf) : 0;
        c->close(c->disk.ctx);
        if (!same) {
            return r == SD_FORMAT_CUT ? r : SD_FORMAT_CHANGED;
        }
        if (!err) {
            return SD_FORMATTED;
        }
        r = SD_FORMAT_CUT;
    }
    return r;
}
