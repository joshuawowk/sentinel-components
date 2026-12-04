#!/usr/bin/env bash
# Device test of tab5_audio, tab5_camera, tab5_imu and sapp_scan, with the AV probe on a Tab5
# plugged into this Linux PC (USB-C). Nothing in the headphone jack; the speaker plays tones for a
# few seconds (acoustic loopback into the built-in microphones). The camera may face anything; the
# Tab5 lies still.
#
#   test_apps/av_probe/test_av.sh [build/sentinel-av-probe.bin]
#
# Needs Sentinel KVM's development tools (devrun.py, sappctl.py) in $KVM_TOOLS (default
# ~/Repos/sentinel-kvm/tools). With more than one Tab5 on USB, set SAPP_PORT and SENTINEL_PORT to
# the one to use (its /dev/serial/by-id path).
set -u
cd "$(dirname "$0")"
KVM_TOOLS=${KVM_TOOLS:-$HOME/Repos/sentinel-kvm/tools}
BIN=${1:-build/sentinel-av-probe.bin}
export KVM_TOOLS

exec python3 "$KVM_TOOLS/devrun.py" "$BIN" "AV probe" -- bash -c '
set -u
C="python3 $KVM_TOOLS/sappctl.py"
$C wait 30 >/dev/null || { echo "FAIL app did not answer"; exit 1; }
R=0
pass() { echo "PASS $1"; }
fail() { echo "FAIL $1"; R=1; }
field() { echo "$1" | tr " " "\n" | sed -n "s/^$2=//p" | head -1; }
nth() { echo "$1" | cut -d, -f"$2"; }
gt() { awk -v a="$1" -v b="$2" "BEGIN{exit !(a>b)}"; }
cmd() { $C --timeout 15 cmd -- "$@" 2>&1 | tail -1; }

# ---- barcode decoder on the P4 (no hardware)
S=$(cmd scantest); echo "INFO $S"
echo "$S" | grep -q "codes=1 .*text=SENTINEL-ASSET-0001" && pass "scantest reads the QR code" || fail "scantest"

# ---- audio
S=$(cmd ainit); echo "$S" | grep -q "^ok: audio rate=48000" && pass "codecs start at 48 kHz" || { fail "ainit"; echo "$S"; }
S=$(cmd astat); echo "INFO $S"
[ "$(field "$S" speaker)" = 0 ] && [ "$(field "$S" vol)" = 0 ] && pass "starts muted, speaker off" || fail "starts muted"
HP=$(field "$S" hp_raw)
[ "$HP" = 0 ] || [ "$HP" = 1 ] && pass "headphone detect line reads $HP (nothing plugged in)" || fail "headphone detect line ($HP)"
cmd again 30 >/dev/null; cmd avol 70 >/dev/null; cmd aspk on >/dev/null

Q=$(cmd aloop 0 -100 1500); echo "INFO silence $Q"
T=$(cmd aloop 1000 -12 2000 lr); echo "INFO 1 kHz both $T"
QL=$(nth "$(field "$Q" tone)" 1); QR=$(nth "$(field "$Q" tone)" 3)
TL=$(nth "$(field "$T" tone)" 1); TR=$(nth "$(field "$T" tone)" 3); OL=$(nth "$(field "$T" off)" 1)
gt "$TL" "$(awk -v q="$QL" "BEGIN{print q+20}")" && pass "left mic hears 1 kHz ($QL -> $TL dBFS)" || fail "left mic hears 1 kHz ($QL -> $TL)"
gt "$TR" "$(awk -v q="$QR" "BEGIN{print q+20}")" && pass "right mic hears 1 kHz ($QR -> $TR dBFS)" || fail "right mic hears 1 kHz ($QR -> $TR)"
gt "$TL" "$(awk -v o="$OL" "BEGIN{print o+15}")" && pass "the level is at the tone, not broadband ($TL vs $OL)" || fail "tone vs off-tone ($TL vs $OL)"
W=$(field "$T" written); RD=$(field "$T" read)
gt "$W" 90000 && gt "$RD" 90000 && pass "full duplex: $W frames written, $RD read in 2 s" || fail "full duplex ($W written, $RD read)"

T3=$(cmd aloop 3000 -12 1500 lr); echo "INFO 3 kHz $T3"
gt "$(nth "$(field "$T3" tone)" 1)" "$(awk -v q="$QL" "BEGIN{print q+20}")" && pass "3 kHz heard" || fail "3 kHz heard"
TLO=$(cmd aloop 1000 -12 1500 l); echo "INFO left channel only $TLO"
TRO=$(cmd aloop 1000 -12 1500 r); echo "INFO right channel only $TRO"
LL=$(nth "$(field "$TLO" tone)" 1); RL=$(nth "$(field "$TRO" tone)" 1)
gt "$LL" "$(awk -v t="$TL" "BEGIN{print t-3}")" && gt "$(awk -v t="$TL" "BEGIN{print t-30}")" "$RL" \
    && pass "the speaker plays the left channel ($LL dBFS left only, $RL right only)" || fail "speaker channel ($LL left, $RL right)"

cmd avol 35 >/dev/null
V=$(cmd aloop 1000 -12 1500 lr); VL=$(nth "$(field "$V" tone)" 1)
gt "$TL" "$(awk -v v="$VL" "BEGIN{print v+3}")" && pass "volume 70 -> 35 lowers the level ($TL -> $VL)" || fail "volume ($TL -> $VL)"
cmd avol 70 >/dev/null; cmd aspk off >/dev/null
O=$(cmd aloop 1000 -12 1500 lr); OFL=$(nth "$(field "$O" tone)" 1)
gt "$TL" "$(awk -v v="$OFL" "BEGIN{print v+15}")" && pass "speaker off: the mics hear it no more ($TL -> $OFL)" || fail "speaker off ($TL -> $OFL)"
cmd aspk on >/dev/null; cmd avol 0 >/dev/null
M=$(cmd aloop 1000 -12 1500 lr); ML=$(nth "$(field "$M" tone)" 1)
gt "$TL" "$(awk -v v="$ML" "BEGIN{print v+15}")" && pass "volume 0 mutes ($TL -> $ML)" || fail "mute ($TL -> $ML)"

S=$(cmd ainit 16000); echo "$S" | grep -q "rate=16000" && pass "rate change to 16 kHz" || { fail "rate 16000"; echo "$S"; }
cmd avol 70 >/dev/null
S16=$(cmd aloop 1000 -12 1500 lr); echo "INFO 16 kHz $S16"
gt "$(field "$S16" read)" 20000 && gt "$(nth "$(field "$S16" tone)" 1)" "$(awk -v q="$QL" "BEGIN{print q+20}")" \
    && pass "16 kHz loopback" || fail "16 kHz loopback"
cmd ainit 48000 >/dev/null; cmd aspk off >/dev/null; cmd avol 0 >/dev/null

# ---- camera
S=$(cmd cinit rgb565); echo "INFO $S"
echo "$S" | grep -q "^ok: camera .*size=1280x720 fmt=rgb565" && pass "camera opens (RGB565 1280x720)" || { fail "camera opens"; $C -v --timeout 20 cmd -- cinit rgb565 2>&1 | tail -12; }
S=$(cmd cgrab 30); echo "INFO $S"
I=$(field "$S" interval_ms); MEAN=$(field "$S" mean)
gt "$I" 20 && gt 50 "$I" && pass "about 30 fps ($I ms a frame)" || fail "frame interval ($I ms)"
gt "$(field "$S" max)" "$(field "$S" min)" && pass "the picture is not flat (luma $(field "$S" min)..$(field "$S" max), mean $MEAN)" || fail "flat picture"
S=$(cmd cstat); echo "INFO $S"
S=$(cmd cscan 2); echo "INFO $S"
echo "$S" | grep -q "^ok: cscan" && pass "scan a camera frame" || fail "scan a camera frame"
cmd cclose >/dev/null
S=$(cmd cinit uyvy); echo "$S" | grep -q "fmt=uyvy" && pass "reopens as UYVY" || { fail "reopen as UYVY"; echo "$S"; $C -v --timeout 20 cmd -- cinit uyvy 2>&1 | tail -12; }
S=$(cmd cgrab 10); echo "INFO $S"
echo "$S" | grep -q "^ok: cgrab n=10" && gt "$(field "$S" max)" "$(field "$S" min)" && pass "UYVY frames, luma not flat" || fail "UYVY frames"
cmd cclose >/dev/null

# ---- motion sensor (the Tab5 lies still on the bench)
S=$(cmd iinit); echo "INFO $S"
echo "$S" | grep -q "^ok: imu ready=1" && pass "BMI270 starts" || fail "BMI270 starts"
S=$(cmd iread 25); echo "INFO $S"
MAG=$(field "$S" mag); GMAX=$(field "$S" gyro_max); TEMP=$(field "$S" temp)
gt "$MAG" 0.9 && gt 1.1 "$MAG" && pass "gravity reads 1 g ($MAG g)" || fail "gravity ($MAG g)"
gt 5 "$GMAX" && pass "still: rotation under 5 deg/s ($GMAX)" || fail "rotation at rest ($GMAX deg/s)"
gt "$TEMP" 5 && gt 70 "$TEMP" && pass "sensor temperature $TEMP C" || fail "sensor temperature ($TEMP)"

$C launcher >/dev/null 2>&1
exit $R
'
