# Sentinel web style

The launcher's look for the pages the Tab5 serves to a browser: dark, amber accent, flat buttons,
the same colour tokens as the on-device theme (`sapp_gfx/include/gfx_theme.h`). It is
`SN_WEB_CSS` in [`../include/sn_web_style.h`](../include/sn_web_style.h): one C string with no ESP-IDF
header, 3,647 bytes when it was written (2026-12-07; the host test keeps `sizeof(SN_WEB_CSS)` under 4096).
It loads nothing from the internet (system
fonts) and has no light mode (`:root{color-scheme:dark}`).

## Use it

A page that is a C string, served by the app's own HTTPS server, pastes it in:

```c
#include "sn_web_style.h"      /* sapp_core */

static const char PAGE[] =
    "<!doctype html><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>" SN_WEB_CSS "</style>"
    "<header><h1>My app</h1><button class=ghost>Sign out</button></header>"
    "<main><div class=card>...</div></main>";
```

The server's Content-Security-Policy has to allow an inline style (`style-src 'unsafe-inline'`, as
sapp_mirror's does). `sapp_remote` does not (`default-src 'self'`), so a page it serves, and the
launcher's, take the rules from a CSS file instead: `sapp_remote/page/app.css` starts with the same
text as `SN_WEB_CSS`, followed by the rules that page needs on its own. A page with its own CSS file
copies the rules the same way; `sapp_mirror/page.html` is a page that is a file and inlines them
(its CSP allows it).

Rules that are copied can drift, so `tests/host/test_theme.c` checks them:

- each `--name:#hex` token of `SN_WEB_CSS`, of `app.css` and of the `<style>` of `page.html` equals the
  `GFX_C_*` macro of the same name, and no other hex colour is written anywhere in them;
- `app.css` and `page.html` contain `SN_WEB_CSS` unchanged. Change the rules in
  `sn_web_style.h` first, then paste the same text into both files (the test says which one differs);
- `SN_WEB_CSS` is under 4 KB and has no `"` or `\`, so it stays pasteable.

A page's own rules go after the shared ones and use the tokens (`var(--card)`), not hex values.

## Tokens

`--bg --rail --card --card-hi --line --edge --text --muted --accent --accent-pr --accent-fg --ok --bad
--warn --info`: the values of `GFX_C_BG` and so on (`--card-hi` is `GFX_C_CARD_HI`, `--accent-pr` is
`GFX_C_ACCENT_PR`). Red is a background with `--accent-fg` text (`.danger`, a banner's border), or
text on `--bg` or `--card` (`.bad`); never text on `--card-hi` (4.22:1) or `--line`.

## Elements and classes

| Markup | Look |
|---|---|
| `body` | `--bg`, `--text`, system font, 16px/1.5 |
| `header` | flex row, gap 16, bottom border `--line`; its `h1` (24px) is on the left and takes the room, so the buttons after it are on the right |
| `main` | max-width 880px, centred, padding 24 |
| `h1`, `h2` | 32px (24px in a `header`), 20px |
| `a` | `--accent` |
| `.muted` `.ok` `.bad` `.warn` `.info` | text colours |
| `button`, `.btn` | `--card-hi`, `--text`, radius 12, min-height 44, padding 10px 20px, no border; hover a step lighter, active `--line`. Use `.btn` on an `<a>` |
| `.primary` | `--accent` with `--accent-fg` text; active `--accent-pr` |
| `.danger` | `--bad` with `--accent-fg` text |
| `.ghost` | transparent, 1px `--line` border |
| `:disabled` | `--card-hi` with `--muted` text (buttons), so a disabled button still shows its shape on a `.card` |
| `:focus-visible` | 3px `--text` outline, offset 2 |
| `input`, `select`, `textarea` | `--card`, 2px `--edge` border, radius 12, min-height 44; focus border `--accent`; placeholder `--muted` |
| `input[type=file]` | the field look, never wider than its box; its Choose button is `--card-hi` |
| checkbox, radio, range, `progress` | `accent-color: var(--accent)` |
| `input[type=range]` | the same 44px-high box as a field (no border, no margin, no background), so its track is centred on the control line of a form grid |
| `.card` | `--card`, 1px `--line`, radius 16, padding 20px 24px |
| `table`, `th`, `td`, `.num` | full width, `th` muted and left-aligned, rows divided by `--line`; `.num` on a cell aligns numbers right |
| `.tag`, `.tag.on` | pill with a `--line` border and `--muted` 16px text; `.on` is `--accent` |
| `.note`, `.banner` | `--card` with a 1px `--accent` border; add `.warn` or `.bad` for a `--warn` or `--bad` border (the text stays `--text`) |
| `pre`, `code` | `--rail`, 1px `--line` border, monospace 16px |
| text size | nothing under 16px, as on the Tab5 (Sentinel-Tab5 `docs/design/ui.md`) |
| `progress`, `.meter` | `--line` track, `--accent` fill. `.meter` is a block with one child whose width is the value: `<div class=meter><i style="width:40%"></i></div>` (needs `style-src 'unsafe-inline'`; `<progress>` does not) |
| `[hidden]` | `display:none` wins over the rules above |

`sapp_remote/page/app.css` keeps the classes its script uses (`.lo`, `.ao`, `.tag.up`, `.msg`, `.bar`,
`.grid` and the list rows); they are not part of the shared set.
