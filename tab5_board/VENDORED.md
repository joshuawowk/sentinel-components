# Vendored: Tab5 board support

Copied from [joshuawowk/sentinel-bootloader](https://github.com/joshuawowk/sentinel-bootloader)
`firmware/components/board/` at commit `274ab933a91dc3446342998d2139d9df66b7d534`
(last change to the component: `4179e14`). MIT, same author.

It is a copy, not a submodule, because that repository is private and CI here cannot fetch it.
Keep changes here minimal and send fixes upstream as well, so the two stay comparable:

```bash
diff -ru ~/Repos/sentinel-bootloader/firmware/components/board components/tab5_board
```

Local changes since the copy: none. (sapp_core also vendors `sentinel_log.h` and `sn_logring.c` from
sentinel_core at `9a37f1a`, PR #40: owner-tagged crash blocks.)

Hardware facts and their sources are in
[tab5-re `docs/research/hardware-from-source.md`](https://github.com/joshuawowk/tab5-re/blob/main/docs/research/hardware-from-source.md).
