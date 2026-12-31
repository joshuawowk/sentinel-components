/*
 * Which USB devices are serial ports, from their configuration descriptor. Plain C, so tests/host/test_usbser_desc.c
 * can check it with the descriptors of real devices.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

/*
 * The interface number of the first CDC-ACM port in a configuration (the descriptor with all that follows it, len bytes),
 * or -1 when there is none.
 *
 * Only the Abstract Control Model counts (class 02, subclass 02). USB network adapters are CDC too: ECM (02/06), NCM
 * (02/0D) and, as ACM with the vendor protocol, RNDIS (02/02/FF). They have the same data interface class (0A), so
 * that one says nothing.
 */
int usbser_acm_interface(const uint8_t *cfg, size_t len);
