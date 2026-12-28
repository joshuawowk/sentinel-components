/*
 * The Sentinel look for the pages the Tab5 serves to a browser: the launcher's tokens, as CSS.
 * Dark only; nothing is loaded from the internet (system fonts). The token values are the
 * GFX_C_* macros of sapp_gfx/include/gfx_theme.h; tests/host/test_theme.c checks that they match,
 * that sapp_remote/page/app.css and sapp_mirror/page.html carry this text unchanged, and that
 * it stays under 4 KB. How to use it and the class list: sapp_core/web/README.md.
 *
 * No ESP-IDF header and no code here. One C string, one rule a line, no quote or backslash in the
 * CSS, so a page can paste it: "<style>" SN_WEB_CSS "</style>".
 */
#pragma once

#define SN_WEB_CSS \
    ":root{color-scheme:dark;--bg:#0D1014;--rail:#12161C;--card:#1A1F27;--card-hi:#242B36;--line:#2C3440;--edge:#6B7686;--text:#E8ECF1;--muted:#8A94A3;--accent:#F5A524;--accent-pr:#D98E12;--accent-fg:#1A1204;--ok:#3FCF8E;--bad:#F2555A;--warn:#FFD166;--info:#4C9AFF}\n" \
    "*{box-sizing:border-box}\n" \
    "[hidden]{display:none!important}\n" \
    "body{margin:0;background:var(--bg);color:var(--text);font:16px/1.5 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}\n" \
    "header{display:flex;align-items:center;gap:16px;padding:12px 24px;border-bottom:1px solid var(--line)}\n" \
    "header h1{flex:1;margin:0;font-size:24px}\n" \
    "main{max-width:880px;margin:0 auto;padding:24px}\n" \
    "h1{margin:0 0 16px;font-size:32px;line-height:1.2}\n" \
    "h2{margin:32px 0 8px;font-size:20px}\n" \
    "a{color:var(--accent)}\n" \
    ".muted{color:var(--muted)}\n" \
    ".ok{color:var(--ok)}\n" \
    ".bad{color:var(--bad)}\n" \
    ".warn{color:var(--warn)}\n" \
    ".info{color:var(--info)}\n" \
    "button,.btn{display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:10px 20px;border:0;border-radius:12px;background:var(--card-hi);color:var(--text);font:inherit;font-weight:600;text-decoration:none;cursor:pointer}\n" \
    "button:hover,.btn:hover{filter:brightness(1.2)}\n" \
    "button:active,.btn:active{background:var(--line);filter:none}\n" \
    ".primary{background:var(--accent);color:var(--accent-fg)}\n" \
    ".primary:active{background:var(--accent-pr)}\n" \
    ".danger{background:var(--bad);color:var(--accent-fg)}\n" \
    ".danger:active{background:var(--bad);filter:brightness(.85)}\n" \
    ".ghost{background:transparent;border:1px solid var(--line)}\n" \
    ".ghost:hover{background:var(--card);filter:none}\n" \
    ".ghost:active{background:var(--card-hi)}\n" \
    "button:disabled,.primary:disabled,.danger:disabled,.ghost:disabled{background:var(--card-hi);color:var(--muted);filter:none;cursor:default}\n" \
    ":focus-visible{outline:3px solid var(--text);outline-offset:2px}\n" \
    "input,select,textarea{min-height:44px;padding:8px 12px;border:2px solid var(--edge);border-radius:12px;background:var(--card);color:var(--text);font:inherit}\n" \
    "input:focus,select:focus,textarea:focus{border-color:var(--accent)}\n" \
    "::placeholder{color:var(--muted);opacity:1}\n" \
    "input[type=checkbox],input[type=radio],input[type=range],progress{accent-color:var(--accent)}\n" \
    "input[type=checkbox],input[type=radio]{width:20px;height:20px;min-height:0;padding:0}\n" \
    "input[type=range]{height:44px;margin:0;padding:0;border:0;background:none}\n" \
    "input[type=file]{max-width:100%}\n" \
    "input[type=file]::file-selector-button{margin-right:12px;padding:6px 12px;border:0;border-radius:8px;background:var(--card-hi);color:var(--text);font:inherit;cursor:pointer}\n" \
    ".card{padding:20px 24px;border:1px solid var(--line);border-radius:16px;background:var(--card)}\n" \
    "table{width:100%;border-collapse:collapse}\n" \
    "th,td{padding:10px 12px;border-bottom:1px solid var(--line);text-align:left}\n" \
    "th{color:var(--muted);font-weight:600}\n" \
    ".num{text-align:right;font-variant-numeric:tabular-nums}\n" \
    ".tag{display:inline-block;padding:1px 10px;border:1px solid var(--line);border-radius:999px;color:var(--muted);font-size:16px;white-space:nowrap}\n" \
    ".tag.on{border-color:var(--accent);color:var(--accent)}\n" \
    ".note,.banner{padding:12px 16px;border:1px solid var(--accent);border-radius:12px;background:var(--card)}\n" \
    ".note.warn,.banner.warn{border-color:var(--warn);color:var(--text)}\n" \
    ".note.bad,.banner.bad{border-color:var(--bad);color:var(--text)}\n" \
    "pre,code{border:1px solid var(--line);border-radius:8px;background:var(--rail);font:16px/1.4 ui-monospace,Menlo,Consolas,monospace}\n" \
    "pre{padding:12px;overflow:auto}\n" \
    "code{padding:1px 6px}\n" \
    "pre code{padding:0;border:0}\n" \
    "progress,.meter{display:block;width:100%;height:8px;border:0;border-radius:4px;background:var(--line);overflow:hidden;appearance:none}\n" \
    "progress::-webkit-progress-bar{background:var(--line)}\n" \
    "progress::-webkit-progress-value{background:var(--accent)}\n" \
    "progress::-moz-progress-bar{background:var(--accent)}\n" \
    ".meter>*{display:block;height:100%;background:var(--accent)}\n"
