#!/usr/bin/env bash
# Device test of sapp_gfx's video window, with the video probe (main/main.c) on a Tab5 plugged into
# this Linux PC (USB-C). Checks: pictures reach the window and LVGL's header stays around it;
# LVGL's changes outside the window still reach the screen; a dialog makes the window step aside
# (LVGL draws its place, the probe's fallback colour shows) and the Tab5 Keyboard's Esc closes the
# dialog and brings the pictures back; Esc again presses Back and closes the window; the frame
# rates of full-screen pictures in the usual formats; the full-screen header (gfx_fullscreen_bar: a
# tap or Esc shows it for 3 s with Return to Sentinel focused and ringed, the picture keeps playing
# below it, another key hides it, Esc Esc and a tap on Return to Sentinel leave);
# sapp_gfx's own video demo.
#
#   test_apps/video_probe/test_video.sh [build/sentinel-video-probe.bin]
#
# Needs Sentinel KVM's development tools (devrun.py, sappctl.py) in $KVM_TOOLS (default
# ~/Repos/sentinel-kvm/tools) and Python's Pillow (screenshots). With more than one Tab5 on USB,
# set SAPP_PORT and SENTINEL_PORT to the one to use (its /dev/serial/by-id path). Screenshots go
# to $OUT. MIN_FPS (default 20) is the least frame rate for full-screen 640x360 YUV pictures.
set -u
cd "$(dirname "$0")"
KVM_TOOLS=${KVM_TOOLS:-$HOME/Repos/sentinel-kvm/tools}
BIN=${1:-build/sentinel-video-probe.bin}
OUT=${OUT:-/tmp/video-test}
MIN_FPS=${MIN_FPS:-20}
mkdir -p "$OUT"
rm -f "$OUT"/*.png
export KVM_TOOLS OUT MIN_FPS

exec python3 "$KVM_TOOLS/devrun.py" "$BIN" "Video probe" -- bash -c '
set -u
C="python3 $KVM_TOOLS/sappctl.py"
PX="python3 ./px.py"
R=0
timeout 60 $C wait 30 >/dev/null || { echo "FAIL app did not answer"; exit 1; }
run() { timeout 90 $C --timeout 60 cmd -- "$@" 2>&1 | tail -1; }
runall() { timeout 90 $C --timeout 60 cmd -- "$@" 2>&1; }
pass() { echo "PASS $1"; }
fail() { echo "FAIL $1"; shift; [ $# -gt 0 ] && echo "$*" | tail -6; R=1; }
has() { if echo "$3" | grep -q -- "$2"; then pass "$1"; else fail "$1" "$3"; fi; }
field() { echo "$1" | tr " " "\n" | sed -n "s/^$2=//p" | head -1; }
shot() { timeout 60 $C shot "$OUT/$1.png" >/dev/null 2>&1 || echo "NOTE no screenshot $1"; sleep 1; run vstat >/dev/null; }
color() { # name file x y rrggbb [tol]
    local n=$1; shift
    local got; got=$($PX "$@"); if [ $? -eq 0 ]; then pass "$n ($got)"; else fail "$n (want $4, got $got)"; fi
}
key() { run kbd key "$1" >/dev/null; sleep 0.8; }
fps_of() { echo "$1" | sed -n "s/.*fps=\([0-9]*\).*/\1/p" | head -1; }

# The console answers before the display, LVGL and the keyboard are up (app_main starts them after
# sapp_init): wait for the probe to say it is ready.
for i in $(seq 1 30); do run vstat | grep -q "ready=1" && break; sleep 1; done
run vstat | grep -q "ready=1" || { echo "FAIL probe not ready after 30 s"; exit 1; }

# The Tab5 Keyboard is needed for the Esc steps; without it the dialog is closed and Back pressed
# by console, and the Esc checks are skipped.
KBD=1
run kbd regs | grep -q "not present" && { KBD=0; echo "NOTE no Tab5 Keyboard: Esc checks skipped"; }
esc() { # what Esc should press, by console when there is no keyboard
    if [ $KBD = 1 ]; then key 0x29; else run "$@" >/dev/null; sleep 0.8; fi
}
tag() { [ $KBD = 1 ] && echo "Esc $1" || echo "$1 (console, no keyboard)"; }

# ---- closed at start
has "window closed at start" "state=closed" "$(run video)"

# ---- pictures in the picture area under the header (as CCTV full screen)
has "window opens" "ok: vopen 0 56 1280x664" "$(run vopen)"
has "pictures start" "ok: vplay" "$(run vplay 120 yuv420 640 360)"
sleep 3
V=$(run video)
has "window live" "state=live" "$V"
[ "$(field "$V" frames)" -gt 10 ] 2>/dev/null && pass "pictures shown ($(field "$V" frames))" || fail "pictures shown" "$V"
S=$(run vstat)
[ "$(field "$S" aside)" = 0 ] && pass "no picture fell back to LVGL" || fail "no picture fell back" "$S"
echo "INFO $(runall video | grep -E "^picture|^frames" | paste -sd " ")"
shot live1
# fit: 640x360 at 29/16, 2 columns trimmed each side: 1152x652 at 64,6 in the window (screen x 64..1215,
# y 62..713); bar i (80 source columns) is centred on screen x 64 + (80i + 38) * 29/16
color "header drawn by LVGL" "$OUT/live1.png" 300 28 303030 12
color "left letterbox bar black" "$OUT/live1.png" 20 400 000000 12
color "first bar (white) in the window" "$OUT/live1.png" 130 120 ebebeb 30
color "second bar (yellow) in the window" "$OUT/live1.png" 280 120 ebeb10 40
color "last bar (black) in the window" "$OUT/live1.png" 1150 120 101010 30
sleep 1.2
shot live2
$PX "$OUT/live1.png" same "$OUT/live2.png" 560 8 160 40 >/dev/null && pass "header counter still updates over live video" \
    || fail "header counter still updates over live video"
V=$(run video)
[ "$(field "$V" deferred)" -gt 0 ] 2>/dev/null && pass "LVGL refreshes wait for pictures (deferred=$(field "$V" deferred) merged=$(field "$V" merged) copies=$(field "$V" copies))" \
    || fail "LVGL refreshes deferred" "$V"

# ---- a dialog: the window steps aside, LVGL draws its place
run vdialog on >/dev/null
sleep 1.5
V=$(run video); S=$(run vstat)
has "dialog steps the window aside" "state=open" "$V"
[ "$(field "$S" aside)" -gt 0 ] 2>/dev/null && pass "pictures fall back while the dialog is up" || fail "pictures fall back" "$S"
shot dialog
color "dialog drawn" "$OUT/dialog.png" 640 300 404040 20
color "window place drawn by LVGL (fallback colour)" "$OUT/dialog.png" 100 600 401010 20
color "header still there" "$OUT/dialog.png" 300 28 303030 12

# ---- Esc closes the dialog, pictures come back
esc vdialog off
sleep 1
S=$(run vstat); V=$(run video)
has "$(tag "closes the dialog")" "dialog=0" "$S"
has "window live again" "state=live" "$V"
shot back
# x 750: the magenta bar (screen x 641..785) right of where the moving box can be (its right edge in
# the third picture is x 713, the fourth starts at 821)
color "pictures again where the dialog was (magenta bar)" "$OUT/back.png" 750 300 eb10eb 40

# ---- Esc again presses Back: the window closes
esc vback
sleep 1
S=$(run vstat); V=$(run video)
has "$(tag "presses Back")" "backs=1" "$S"
has "Back closed the window" "state=closed" "$V"
sleep 1
shot closed
color "picture area drawn by LVGL after close" "$OUT/closed.png" 100 600 102040 12

# ---- a full-screen view (gfx_fullscreen_bar): the header shows on a tap or Esc, for about 3 s.
# Keys here are remote keys from the console (kbd key), which need no Tab5 Keyboard.
rkey() { run kbd key "$1" >/dev/null; sleep 0.8; }
has "full-screen view opens" "ok: vfull on" "$(run vfull on)"
run vplay 120 yuv420 640 360 >/dev/null
sleep 2
S=$(run vstat)
has "full screen: header away at start" "full=1 bar=0" "$S"
has "full screen: window live" "state=live" "$(run video)"
shot full1
# 640x360 at 2x fills the window: the white bar (source columns 0..79) spans screen x 0..159, from the top
color "full screen: picture at the top, no header" "$OUT/full1.png" 80 30 ebebeb 30
run tap 640 500 >/dev/null
sleep 0.8
S=$(run vstat)
has "full screen: a tap shows the header" "bar=1" "$S"
# The picture keeps playing under the header: same place and size, its top 80 rows (the header and
# the room it keeps below it for its buttons focus rings) left out. One read, then the shot at once:
# both must land inside the 3 s.
V1=$(runall video)
shot full2
V2=$(run video)
has "full screen: the window stays live under the header" "state=live" "$V1"
has "full screen: the window starts below the header" "under_header=80" "$V1"
F1=$(echo "$V1" | tail -1 | tr " " "\n" | sed -n "s/^frames=//p"); F2=$(field "$V2" frames)
[ "${F2:-0}" -gt "${F1:-0}" ] 2>/dev/null && pass "full screen: pictures keep coming ($F1 -> $F2)" \
    || fail "full screen: pictures keep coming" "$F1 -> $F2"
color "full screen: header drawn (theme background)" "$OUT/full2.png" 700 36 0d1014 12
color "full screen: the picture below the header (white bar)" "$OUT/full2.png" 80 400 ebebeb 30
# Return to Sentinel is x 985..1255, y 16..71: its ring (pad 2, width 3) is at x 1258..1260
color "full screen: focus ring on Return to Sentinel after a tap" "$OUT/full2.png" 1259 43 e8ecf1 24
has "full screen: Return to Sentinel focused" "focus .*Return" "$(runall kbd)"
sleep 3.5
S=$(run vstat)
has "full screen: header hides after 3 s" "bar=0" "$S"
sleep 1
has "full screen: window live again" "state=live" "$(run video)"
rkey 0x29
has "full screen: Esc shows the header" "bar=1" "$(run vstat)"
rkey 0x04
S=$(run vstat)
has "full screen: another key hides it and does not leave" "full=1 bar=0 leaves=0" "$S"
rkey 0x29
shot full3
color "full screen: focus ring on Return to Sentinel after Esc" "$OUT/full3.png" 1259 43 e8ecf1 24
has "full screen: the window live with the header up" "state=live" "$(run video)"
rkey 0x04
has "full screen: header away again" "bar=0 leaves=0" "$(run vstat)"
rkey 0x29
rkey 0x29
S=$(run vstat)
has "full screen: Esc, Esc leaves" "full=0 bar=0 leaves=1" "$S"
run vfull on >/dev/null
run tap 640 500 >/dev/null
sleep 0.8
run tap 1120 44 >/dev/null
sleep 0.8
S=$(run vstat)
has "full screen: a tap on Return to Sentinel leaves" "full=0 bar=0 leaves=2" "$S"
run vstop >/dev/null

# A slow stream (1920x1080 RGB565, about 11 fps: more than 80 ms between pictures) under the header:
# the window neither steps aside as it shows nor as it hides (the covered count stays).
run vfull on >/dev/null
run vplay 60 rgb565 1920 1080 >/dev/null
sleep 2
C0=$(field "$(run video)" covered)
run tap 640 500 >/dev/null
sleep 0.8
V=$(run video)
has "slow stream: live under the header" "state=live" "$V"
sleep 3.5
V=$(run video)
has "slow stream: live after the header hides" "state=live" "$V"
C1=$(field "$V" covered)
[ "${C1:-x}" = "${C0:-y}" ] && pass "slow stream: the window never stepped aside (covered=$C1)" \
    || fail "slow stream: the window never stepped aside" "covered $C0 -> $C1"
run vstop >/dev/null
run vfull off >/dev/null
has "slow stream: the view closed without leaving" "full=0 bar=0 leaves=2" "$(run vstat)"

# ---- the same view drawn with LVGL paused (recipe B: the app reads its taps and calls the peek itself)
has "paused view opens" "ok: vfull paused" "$(run vfull paused)"
sleep 1.5
S=$(run vstat)
has "paused: LVGL paused, header away" "full=1 bar=0 leaves=2 paused=1" "$S"
P1=$(field "$S" pframes)
[ "${P1:-0}" -gt 3 ] 2>/dev/null && pass "paused: the app draws frames ($P1)" || fail "paused: the app draws frames" "$S"
run vpeek >/dev/null
sleep 0.8
S=$(run vstat)
has "paused: a peek shows the header and unpauses LVGL" "bar=1 leaves=2 paused=0" "$S"
shot paused1
color "paused: header drawn" "$OUT/paused1.png" 700 36 0d1014 12
sleep 3.5
S=$(run vstat)
has "paused: header hides after 3 s, LVGL paused again" "bar=0 leaves=2 paused=1" "$S"
P2=$(field "$S" pframes)
sleep 1
P3=$(field "$(run vstat)" pframes)
[ "${P3:-0}" -gt "${P2:-0}" ] 2>/dev/null && pass "paused: the app draws again ($P2 -> $P3)" || fail "paused: the app draws again" "$P2 -> $P3"
run vpeek hold >/dev/null
sleep 1.2
S=$(run vstat)
has "paused: the lift of the finger that showed it does not hide it" "bar=1 leaves=2 paused=0" "$S"
rkey 0x29
S=$(run vstat)
has "paused: Esc leaves" "full=0 bar=0 leaves=3 paused=0" "$S"

# ---- frame rates, full screen
for spec in "yuv420 640 360" "yuv420 1280 720" "rgb565 1280 720" "rgb565 1920 1080" "rgb888 640 360"; do
    run vstop >/dev/null
    run video reset >/dev/null
    run vopen 0 0 1280 720 >/dev/null
    run vplay 5 $spec >/dev/null
    sleep 6
    V=$(runall video); S=$(run vstat)
    F=$(fps_of "$(echo "$V" | grep "^frames")")
    echo "INFO $spec: $(echo "$V" | grep "^frames") $(echo "$S" | sed "s/^ok: //")"
    [ "$(field "$S" failed)" = 0 ] && [ "$(field "$S" shown)" -gt 0 ] 2>/dev/null \
        && pass "$spec full screen shown without errors ($F fps)" || fail "$spec full screen" "$S"
    if [ "$spec" = "yuv420 640 360" ]; then
        [ "${F:-0}" -ge "$MIN_FPS" ] 2>/dev/null && pass "640x360 YUV full screen at $F fps (>= $MIN_FPS)" \
            || fail "640x360 YUV full screen at ${F:-?} fps (< $MIN_FPS)"
    fi
    run vclose >/dev/null
done
run vstop >/dev/null

# ---- sapp_gfx demo, then LVGL alone again
D=$(timeout 60 $C --timeout 30 cmd -- video demo 3 2>&1 | tail -1)
has "video demo runs" "ok: video demo shown=" "$D"
echo "INFO $D"
has "demo closed its window" "state=closed" "$(run video)"
run perf reset >/dev/null
sleep 1.5
P=$(runall perf)
echo "$P" | grep -q "^frames" && pass "LVGL keeps refreshing after the window closed" || fail "LVGL refreshes" "$P"

$C launcher >/dev/null 2>&1
exit $R
'
