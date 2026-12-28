# Clean-room record for sapp_gecko

The component was written from the protocol facts of Sentinel's study of 2026-12-28, from Silicon
Labs' public user's guide and from looking at the bytes of published image files.

**No forbidden source was opened for this code.** The source of universal-silabs-flasher (GPL-3.0),
of the Silicon Labs Gecko SDK (MSLA) and of other flashing tools was not opened, searched or copied
while writing it. The study that came before it did read both the first two, to find the protocol
facts; it passed on facts and links, no code. The XMODEM control values and the two CRC routines are
common public knowledge, written without a source at hand and checked by known-answer tests.

The repository is dual-licensed (`../LICENSING.md`, with the contributor terms in `../CLA.md`);
this component follows the same terms.

## Sources

### UG489, Gecko Bootloader User's Guide for GSDK 4.0 and Higher (Rev. 0.9)
<https://www.silabs.com/documents/public/user-guides/ug489-gecko-bootloader-user-guide-gsdk-4.pdf>,
read on 2026-12-28 from a web.archive.org copy (the site refused the direct download). Chapter 2,
"Gecko Bootloader File Format":

- a tag is a 4-byte id, a 4-byte length and the payload; the header tag comes first, the end tag last;
- the tag ids (header, version dependency, application info, SE upgrade, bootloader, program data
  and its LZ4 and LZMA forms, delta forms, metadata, certificate, signature, end, encryption);
- the header's version and type words (type bit 0 encrypted, bit 8 signed); the application info's
  type, version, capabilities and product id; the start address first in program data; version and
  address first in the bootloader tag; the end tag's CRC32.

### Published images, inspected on 2026-12-28
Four `.gbl` files of Nabu Casa's silabs-firmware-builder release `v2026.02.23` (SkyConnect Zigbee
and Thread, ZBT-2 Zigbee and bootloader), downloaded, read with a script of our own, and kept out of
the repository:

- the CRC is zlib's CRC-32 over every byte before it, the end tag's id and length included;
- each file has one 0xFF byte after the end tag;
- tags are not aligned;
- program data used id `0xFD0303FD`; the start addresses were `0x00004000` (MG21) and `0x08006000`
  (MG24);
- the metadata is a flat JSON object: `baudrate`, `fw_type`, `fw_variant`, `metadata_version`,
  `sdk_version`, and one of `ezsp_version`, `ot_rcp_version`, `gecko_bootloader_version`.

### The study of 2026-12-28
The menu's strings (`Gecko Bootloader vX.YY.ZZ`, `1. upload gbl`, `2. run`, `3. ebl info`, `BL >`,
`Serial upload complete`, `Serial upload aborted` and an error code), `C` once a second for 60 s,
128-byte blocks with CRC16 padded with 0xFF, CAN on a parse or verify failure, `2` to start, and the
DTR/RTS timing for entry.

### XMODEM-CRC
The long-public protocol (SOH, EOT, ACK, NAK, CAN, `C`; CRC-16 polynomial 0x1021, start 0).

## Assumptions (check these on a real stick)

- **How to make the menu print again** is not known. The job sends CR, then LF, then `3`, and waits
  for `BL >` after each.
- **The error code's format** is not known. The first `0x` number after "upload aborted" is taken,
  and the text is kept as it came.
- **A receiver that gives up** sends two CANs or prints "aborted"; a single 0x18 is taken as noise.
- **A repeated block is acknowledged again** and not written twice (usual XMODEM; not known of this
  bootloader).
- **An ACK comes within the reply time** (10 s), however long the flash takes.
- **CAN from the sender** (cancel, or giving up) is assumed to end the upload. If it does not, the
  stick has to be unplugged.
- **After `2`**, a menu that comes back within 2 s means the application did not start; silence means
  only that the bootloader is no longer talking, not that the application works.
- **Chip family by flash address** rests on two files; it is reported, never used to refuse.
- **Unknown tags** are refused in this version.
- **Application start** `0x00004000` or `0x08006000` rests on the same two layouts.
