#!/usr/bin/env python3
# Copyright (c) 2026 Joshua Wowk. Part of sentinel-components (see README.md beside this file).
"""Copy ESP-IDF's esp_driver_sdmmc into the build directory and apply the Sentinel fix.

    patch_sdmmc.py ORIG_DIR GEN_DIR TRANS_REL [HOST_REL]

Copies every file of ORIG_DIR (ESP-IDF's component) to GEN_DIR, writing only files whose content
differs, so incremental builds stay incremental. Then rewrites GEN_DIR/TRANS_REL (the transaction
state machine) with the DMA fix and, on ESP-IDF 6.x, GEN_DIR/HOST_REL (the interrupt handler) with
the SDIO interrupt fix. Exit status: 0 patched; 3 the transaction file is not one this script
knows (GEN_DIR then holds ESP-IDF's sources unchanged, and the reason is on stderr); 4 only the
interrupt handler is not one it knows (the DMA fix is in, the reason is on stderr); 1 on any other
failure.
"""
import os
import sys

MARK = "/* Sentinel fix (sentinel-components idf_fixes/esp_driver_sdmmc, README.md there) */"


def write_if_changed(path, data):
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return
    except FileNotFoundError:
        pass
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def copy_tree(src, dst):
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d not in ("test_apps", "test", ".git")]
        rel = os.path.relpath(root, src)
        for name in files:
            with open(os.path.join(root, name), "rb") as f:
                write_if_changed(os.path.join(dst, rel, name), f.read())


class Unknown(Exception):
    pass


def sub(text, old, new, what):
    n = text.count(old)
    if n != 1:
        raise Unknown(f"{what}: expected the anchor once, found it {n} times")
    return text.replace(old, new)


# ---------------------------------------------------------------- shared pieces

IDLE_OLD = """        if (evt.sdmmc_status != 0 || evt.dma_status != 0) {
            ESP_LOGE(TAG, "handle_idle_state_events unhandled: %08"PRIx32" %08"PRIx32,"""

IDLE_NEW = """        if (evt.sdmmc_status == 0 && evt.dma_status != 0 && (evt.dma_status & ~DMA_DONE_BITS) == 0) {
            """ + MARK + """
            /* The IDMAC's interrupt for a transfer that already ended: it can arrive after
             * DATA_OVER, and sdfix_wait_dma() has already waited for the data itself. */
            sdmmc_fix_note_stray();
            if (sdmmc_fix_on()) {
                continue;
            }
        }
        if (evt.sdmmc_status != 0 || evt.dma_status != 0) {
            ESP_LOGE(TAG, "handle_idle_state_events unhandled: %08"PRIx32" %08"PRIx32,"""

WAIT_FN = """
""" + MARK + """
/* Called when the card side of a data transfer is over (DATA_OVER, no data error). The
 * controller can report DATA_OVER while its IDMAC is still writing the last of the FIFO to
 * memory: on the ESP32-P4 with PSRAM busy (hardware JPEG, PPA, H.264, the display), the IDMAC's
 * own interrupt came later, as an "unhandled" event between transfers, and the caller would read
 * the buffer before the data was in it. Wait here, briefly, until the IDMAC has given back the
 * transfer's final descriptor, which it does after its data writes. */
static void sdfix_wait_dma(SDFIX_SLOT_T slot, sdmmc_command_t *cmd)
{
    int id = SDFIX_SLOT_ID(slot);
    if (sdfix_dma_finished(slot)) {
        sdmmc_fix_note_transfer(id, false);
        return;
    }
    sdmmc_fix_note_transfer(id, true);
    if (!sdmmc_fix_on()) {
        return;                 /* measured only (A/B tests) */
    }
    int64_t t0 = esp_timer_get_time();
    for (;;) {
        int64_t waited = esp_timer_get_time() - t0;
        if (sdfix_dma_finished(slot)) {
            sdmmc_fix_note_wait((uint32_t)waited);
            return;
        }
        if (waited > SDMMC_FIX_WAIT_US) {
            ESP_LOGE(TAG, "slot %d: DMA still busy %d us after the data transfer ended", id, (int)waited);
            SDFIX_DMA_STOP(slot);
            cmd->error = ESP_ERR_TIMEOUT;
            sdmmc_fix_note_timeout();
            return;
        }
    }
}
"""

# ---------------------------------------------------------------- ESP-IDF 5.4.0 to 5.4.2

A_DECL_OLD = "static sdmmc_transfer_state_t s_cur_transfer = { 0 };\n"

A_DECL_NEW = A_DECL_OLD + """
""" + MARK + """
#include "esp_timer.h"
#include "sdmmc_fix_priv.h"
#define DMA_DONE_BITS SDMMC_DMA_DONE_MASK
#define SDFIX_SLOT_T int
#define SDFIX_SLOT_ID(s) (s)
#define SDFIX_DMA_STOP(s) sdmmc_host_dma_stop()

/* The IDMAC has moved the whole transfer: every byte is in a descriptor and the descriptor
 * marked last is back from the IDMAC. One interrupt can stand for several descriptors, and one
 * can arrive from the previous transfer, so the descriptors are asked rather than counted. */
static bool sdfix_dma_finished(int slot)
{
    (void)slot;
    if (s_cur_transfer.size_remaining != 0) {
        return false;
    }
    for (size_t i = 0; i < SDMMC_DMA_DESC_CNT; ++i) {
        sdmmc_desc_t* desc = &s_dma_desc[i];
#if SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
        esp_err_t ret = esp_cache_msync((void *)desc, sizeof(sdmmc_desc_t), ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        assert(ret == ESP_OK);
        (void)ret;
#endif
        if (desc->last_descriptor) {
            return !desc->owned_by_idmac;
        }
    }
    return true;
}
""" + WAIT_FN

A_REFILL_OLD = """                if (s_cur_transfer.desc_remaining == 0) {
                    next_state = SDMMC_BUSY;
                }"""

A_REFILL_NEW = """                """ + MARK + """
                if (sdmmc_fix_on() ? sdfix_dma_finished(slot) : s_cur_transfer.desc_remaining == 0) {
                    next_state = SDMMC_BUSY;
                }"""

A_OVER_OLD = """            if (orig_evt.sdmmc_status & (SDMMC_INTMASK_SBE | SDMMC_INTMASK_DATA_OVER)) {
                // On start bit error, DATA_DONE interrupt will not be generated
                next_state = SDMMC_IDLE;"""

A_OVER_NEW = """            if (orig_evt.sdmmc_status & (SDMMC_INTMASK_SBE | SDMMC_INTMASK_DATA_OVER)) {
                // On start bit error, DATA_DONE interrupt will not be generated
                if (!(orig_evt.sdmmc_status & SDMMC_DATA_ERR_MASK)) {
                    sdfix_wait_dma(slot, cmd);  """ + MARK + """
                }
                next_state = SDMMC_IDLE;"""

A_BUSY_OLD = """            process_data_status(orig_evt.sdmmc_status, cmd);
            next_state = SDMMC_IDLE;"""

A_BUSY_NEW = """            process_data_status(orig_evt.sdmmc_status, cmd);
            if (cmd->error == ESP_OK) {
                sdfix_wait_dma(slot, cmd);      """ + MARK + """
            }
            next_state = SDMMC_IDLE;"""

# ---------------------------------------------------------------- ESP-IDF 6.0 and 6.1

B_DECL_OLD = 'static const char *TAG = "SD_TRANS";\n'

B_DECL_NEW = B_DECL_OLD + """
""" + MARK + """
#include "esp_timer.h"
#include "esp_cache.h"
#include "sdmmc_fix_priv.h"
#define DMA_DONE_BITS (SDMMC_IDMAC_INTMASK_RI | SDMMC_IDMAC_INTMASK_TI | SDMMC_IDMAC_INTMASK_NI)
#define SDFIX_SLOT_T sd_host_sdmmc_slot_t *
#define SDFIX_SLOT_ID(s) ((s)->slot_id)
#define SDFIX_DMA_STOP(s) sdmmc_ll_stop_dma((s)->ctlr->hal.dev)

/* The IDMAC has moved the whole transfer: every byte is in a descriptor (the interrupt handler
 * refills them) and the descriptor marked last is back from the IDMAC. */
static bool sdfix_dma_finished(sd_host_sdmmc_slot_t *slot)
{
    if (slot->ctlr->cur_transfer.size_remaining != 0) {
        return false;
    }
    for (size_t i = 0; i < slot->ctlr->dma_desc_num; ++i) {
        sdmmc_desc_t *desc = slot->ctlr->dma_desc + i;
        if (esp_cache_get_line_size_by_addr(desc) > 0) {
            esp_err_t ret = esp_cache_msync((void *)desc, sizeof(sdmmc_desc_t), ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            assert(ret == ESP_OK);
            (void)ret;
        }
        if (desc->last_descriptor) {
            return !desc->owned_by_idmac;
        }
    }
    return true;
}
""" + WAIT_FN

B_OVER_OLD = A_OVER_OLD
B_OVER_NEW = A_OVER_NEW.replace("SDMMC_DATA_ERR_MASK", "SD_DATA_ERR_MASK")

B_BUSY_OLD = """            process_data_status(slot, orig_evt.sdmmc_status, cmd);
            next_state = SDMMC_IDLE;"""

B_BUSY_NEW = """            process_data_status(slot, orig_evt.sdmmc_status, cmd);
            if (cmd->error == ESP_OK) {
                sdfix_wait_dma(slot, cmd);      """ + MARK + """
            }
            next_state = SDMMC_IDLE;"""


# The interrupt handler of ESP-IDF 6.x looks up the slot of the LAST transaction. When that slot has been removed
# since (the card unmounted or not mounted, Wi-Fi on the other slot), it clears everything that is pending, the other
# slot's SDIO interrupt included, and wakes nobody. 5.4.x has no such branch.
C_DECL_OLD = 'static const char *TAG = "SD_HOST";\n'

C_DECL_NEW = C_DECL_OLD + """
""" + MARK + """
#include "sdmmc_fix_priv.h"
"""

C_ISR_OLD = """        sdmmc_ll_clear_interrupt(ctlr->hal.dev, pending);
        sdmmc_ll_clear_idsts_interrupt(ctlr->hal.dev, dma_pending);
        return;
    }"""

C_ISR_NEW = """        """ + MARK + """
        /* An SDIO interrupt is the other slot's: hand it on as below. */
        uint32_t io = pending & (SDMMC_INTMASK_IO_SLOT1 | SDMMC_INTMASK_IO_SLOT0);
        if (io) {
            sdmmc_fix_note_io_no_slot();
            if (!sdmmc_fix_on()) {
                io = 0;
            }
        }
        sdmmc_ll_clear_interrupt(ctlr->hal.dev, pending & ~io);
        sdmmc_ll_clear_idsts_interrupt(ctlr->hal.dev, dma_pending);
        if (io) {
            BaseType_t woken = pdFALSE;
            sdmmc_ll_enable_interrupt(ctlr->hal.dev, io, false);
            xSemaphoreGiveFromISR(ctlr->io_intr_sem, &woken);
            if (woken == pdTRUE) {
                portYIELD_FROM_ISR();
            }
        }
        return;
    }"""


def patch_host(text):
    if MARK in text:
        raise Unknown("already patched")
    text = sub(text, C_DECL_OLD, C_DECL_NEW, "declarations")
    return sub(text, C_ISR_OLD, C_ISR_NEW, "interrupt with no slot")


def patch(text):
    if MARK in text:
        raise Unknown("already patched")
    if "s_cur_transfer.desc_remaining--;" in text and A_DECL_OLD in text:
        text = sub(text, A_DECL_OLD, A_DECL_NEW, "declarations")
        text = sub(text, A_REFILL_OLD, A_REFILL_NEW, "descriptor count")
        text = sub(text, A_OVER_OLD, A_OVER_NEW, "DATA_OVER while sending data")
        text = sub(text, A_BUSY_OLD, A_BUSY_NEW, "DATA_OVER while busy")
        text = sub(text, IDLE_OLD, IDLE_NEW, "idle events")
        return text, "5.4"
    if B_DECL_OLD in text and "sd_host_sdmmc_slot_t" in text:
        text = sub(text, B_DECL_OLD, B_DECL_NEW, "declarations")
        text = sub(text, B_OVER_OLD, B_OVER_NEW, "DATA_OVER while sending data")
        text = sub(text, B_BUSY_OLD, B_BUSY_NEW, "DATA_OVER while busy")
        text = sub(text, IDLE_OLD, IDLE_NEW, "idle events")
        return text, "6.x"
    raise Unknown("not the ESP-IDF 5.4.0-5.4.2 or 6.x transaction code")


def main():
    if len(sys.argv) not in (4, 5):
        print(__doc__, file=sys.stderr)
        return 1
    orig, gen, trans = sys.argv[1:4]
    host = sys.argv[4] if len(sys.argv) == 5 else None
    copy_tree(orig, gen)
    with open(os.path.join(orig, trans), "r", encoding="utf-8") as f:
        text = f.read()
    try:
        out, variant = patch(text)
    except Unknown as e:
        print(f"sdmmc fix not applied to {trans}: {e}", file=sys.stderr)
        return 3
    write_if_changed(os.path.join(gen, trans), out.encode("utf-8"))
    print(f"sdmmc fix applied to {trans} ({variant} code)")
    if host:
        with open(os.path.join(orig, host), "r", encoding="utf-8") as f:
            text = f.read()
        try:
            out = patch_host(text)
        except Unknown as e:
            print(f"sdmmc SDIO interrupt fix not applied to {host}: {e}", file=sys.stderr)
            return 4
        write_if_changed(os.path.join(gen, host), out.encode("utf-8"))
        print(f"sdmmc SDIO interrupt fix applied to {host}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
