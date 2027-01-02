/* See sd_format.h. */
#include "sd_format.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

static bool same_card(const board_sd_found_t *a, const board_sd_found_t *b)
{
    return !memcmp(a, b, offsetof(board_sd_found_t, sum));      /* all before it: the card itself, and no padding */
}

void sd_look(const sd_card_t *c, uint8_t *buf, board_sd_found_t *out)
{
    board_sd_found_t two[2];
    memset(two, 0, sizeof(two));
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < 2; i++) {
        const int err = c->open(c->disk.ctx, SD_SPEED_LOWEST, &two[i]);
        if (err) {
            out->kind = i == 0 && err == SD_OPEN_SILENT ? BOARD_SD_NONE : BOARD_SD_UNREADABLE;
            return;
        }
        sd_fs_look(&c->disk, buf, &two[i]);
        c->close(c->disk.ctx);
    }
    if (!memcmp(&two[0], &two[1], sizeof(two[0]))) {
        *out = two[0];
    } else {
        out->kind = BOARD_SD_UNREADABLE;
    }
}

/* The confirmed card with the confirmed content: two cheap cards can have the same identification. */
static bool confirmed(const board_sd_found_t *now, const board_sd_found_t *want)
{
    return same_card(now, want) && now->kind == want->kind && now->sum == want->sum;
}

sd_format_t sd_format(const sd_card_t *c, const board_sd_found_t *want, const sd_fat32_t *plan, uint32_t id, uint8_t *buf)
{
    board_sd_found_t now;
    sd_look(c, buf, &now);
    if (now.kind == BOARD_SD_UNREADABLE) {
        return SD_FORMAT_UNREAD;
    }
    if (now.kind < BOARD_SD_FAT || want->sectors != plan->sectors || !confirmed(&now, want)) {
        return SD_FORMAT_CHANGED;
    }
    sd_format_t r = SD_FORMAT_UNREAD;
    for (int i = 0; i < c->speeds; i++) {
        if (c->open(c->disk.ctx, i, &now)) {
            continue;                   /* slower */
        }
        /* It was off since the last look. Before every first write, also of a second try: then the mark of the first may be on it. */
        sd_fs_look(&c->disk, buf, &now);
        const bool same = confirmed(&now, want) || (r == SD_FORMAT_CUT && same_card(&now, want) && now.kind == BOARD_SD_UNFINISHED);
        const int err = same ? sd_fat32_format(&c->disk, plan, id, buf) : 0;
        c->close(c->disk.ctx);
        if (!same) {
            return r == SD_FORMAT_CUT ? r : now.kind == BOARD_SD_UNREADABLE ? SD_FORMAT_UNREAD : SD_FORMAT_CHANGED;
        }
        if (!err) {
            return SD_FORMATTED;
        }
        r = SD_FORMAT_CUT;
    }
    return r;
}
