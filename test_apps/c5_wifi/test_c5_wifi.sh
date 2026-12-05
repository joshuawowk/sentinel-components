#!/usr/bin/env bash
# Device test of sapp_net's two Wi-Fi radios (sapp_net.h, "Two Wi-Fi radios") with the C5 Wi-Fi
# probe on a Tab5 plugged into this Linux PC (USB-C). Needs:
#   - a C5 running the C5 radio service (firmware/c5_radio) on the Tab5: by default a Waveshare C5
#     kit's CH343 port on the Tab5's USB-A (RADIO_USB=1a86:55d3; the kit runs the default build,
#     link on UART0); RADIO_USB= (empty) for the wiring from Kconfig
#   - the Tab5's saved network (the launcher's shared one) in reach, and this PC on it
#
#   test_apps/c5_wifi/test_c5_wifi.sh [build/sentinel-c5-wifi-probe.bin]
#
# Needs Sentinel KVM's development tools (devrun.py, sappctl.py) in $KVM_TOOLS (default
# ~/Repos/sentinel-kvm/tools). With more than one Tab5 on USB, set SAPP_PORT and SENTINEL_PORT to
# the one to use (its /dev/serial/by-id path). The probe's own settings keep what it learned.
set -u
cd "$(dirname "$0")"
KVM_TOOLS=${KVM_TOOLS:-$HOME/Repos/sentinel-kvm/tools}
BIN=${1:-build/sentinel-c5-wifi-probe.bin}
RADIO_USB=${RADIO_USB-1a86:55d3}
SINK_PORT=${SINK_PORT:-5299}
export KVM_TOOLS RADIO_USB SINK_PORT

exec python3 "$KVM_TOOLS/devrun.py" "$BIN" "C5 Wi-Fi probe" -- bash -c '
set -u
C="python3 $KVM_TOOLS/sappctl.py"
R=0
pass() { echo "PASS $1"; }
fail() { echo "FAIL $1"; R=1; }
cmd() { timeout 90 $C --timeout 30 cmd -- "$@" 2>&1 | tail -1; }
all() { timeout 90 $C --timeout 30 cmd -- "$@" 2>&1; }
word() { echo "$1" | awk -v k="$2" "{for (i = 1; i < NF; i++) if (\$i == k) { print \$(i + 1); exit }}"; }
gt() { awk -v a="$1" -v b="$2" "BEGIN{exit !(a>b)}"; }

# wait_wifi RADIO SECONDS: until Wi-Fi is connected on RADIO (c6, c5 or any); prints the wifi line
wait_wifi() {
    local end=$(( $(date +%s) + $2 )) S=""
    while [ "$(date +%s)" -lt "$end" ]; do
        S=$(cmd wifi)
        if [ "$(word "$S" wifi)" = connected ] && { [ "$1" = any ] || [ "$(word "$S" radio)" = "$1" ]; }; then
            echo "$S"
            return 0
        fi
        sleep 2
    done
    echo "$S"
    return 1
}

# blast: TCP from the Tab5 to this PC for 5 s; prints the tcpblast line
blast() {
    local ip pc
    ip=$(word "$(cmd wifi)" ip)
    pc=$(ip -4 route get "$ip" 2>/dev/null | sed -n "s/.* src \([0-9.]*\).*/\1/p")
    timeout 30 python3 -c "
import socket
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((\"\", $SINK_PORT)); s.listen(1); s.settimeout(25)
c, _ = s.accept(); c.settimeout(10)
while c.recv(65536): pass
" &
    local sink=$!
    sleep 1
    cmd tcpblast "$pc" "$SINK_PORT" 5 4096
    wait $sink 2>/dev/null
}

timeout 60 $C wait 30 >/dev/null || { echo "FAIL app did not answer"; exit 1; }
if [ -n "$RADIO_USB" ]; then cmd cfg radio_usb "$RADIO_USB" >/dev/null; else cmd cfg -d radio_usb >/dev/null; fi
cmd cfg -d c5_off >/dev/null
cmd restart >/dev/null
sleep 4
timeout 60 $C wait 30 >/dev/null || { echo "FAIL app did not answer after the restart"; exit 1; }

# ---- the C5 is sapp_net second radio
S=$(all netif); echo "$S" | sed "s/^/INFO /"
echo "$S" | grep -q "extra 0 \"C5 Wi-Fi\"" && pass "the C5 bridge is registered" || fail "the C5 bridge is registered"
S=$(all radio); echo "$S" | sed "s/^/INFO /"

# ---- start: the saved network comes up (the C6 first in auto)
S=$(wait_wifi any 90) && pass "Wi-Fi up at start on $(word "$S" radio)" || { fail "Wi-Fi up at start"; echo "INFO $S"; }
all wifi | grep "^link" | sed "s/^/INFO /"

# ---- pinned to the C5
cmd wifi radio c5 >/dev/null
S=$(wait_wifi c5 120) && pass "pinned to the C5: it carries the network" || { fail "pinned to the C5"; echo "INFO $S"; }
L=$(all wifi | grep "^link radio"); echo "INFO $L"
echo "$L" | grep -Eq "radio c5 .*band (2.4|5) GHz channel [0-9]+ .*phy 802.11[a-z]+ .*phy_rate [0-9.]+ Mbit/s" \
    && pass "link report: band, channel, PHY and rate" || fail "link report"
all wifi | grep "^link .*link \(UART\|USB\)" | sed "s/^/INFO /"
S=$(cmd netif); echo "INFO $S"
echo "$S" | grep -q "active wifi" && pass "net_active() says wifi for the C5" || fail "net_active() for the C5"
B=$(blast); echo "INFO $B"
gt "$(echo "$B" | sed -n "s/.*tcpblast \([0-9]*\) bytes.*/\1/p")" 0 && pass "TCP through the C5" || fail "TCP through the C5"
S=$(cmd wifi radio); echo "INFO $S"

# ---- auto keeps a radio that works
cmd wifi radio auto >/dev/null
sleep 25
S=$(cmd wifi); [ "$(word "$S" radio)" = c5 ] && [ "$(word "$S" wifi)" = connected ] \
    && pass "auto keeps the working C5" || { fail "auto keeps the working C5"; echo "INFO $S"; }

# ---- the C5 restarts: the network comes back (on either radio)
cmd radio reboot >/dev/null
sleep 3
S=$(wait_wifi any 90) && pass "after a C5 restart Wi-Fi is back on $(word "$S" radio)" || { fail "Wi-Fi back after a C5 restart"; echo "INFO $S"; }

# ---- pinned to the C6, then auto
cmd wifi radio c6 >/dev/null
S=$(wait_wifi c6 90) && pass "pinned to the C6: it carries the network" || { fail "pinned to the C6"; echo "INFO $S"; }
S=$(all netif); echo "$S" | grep -q "extra 0 \"C5 Wi-Fi\" down" && pass "the C5 left" || { fail "the C5 left"; echo "$S"; }
cmd wifi radio auto >/dev/null

# ---- the C6 fails: the C5 takes over
cmd wifi c6 off >/dev/null
S=$(wait_wifi c5 120) && pass "C6 down: the C5 takes over" || { fail "C6 down: the C5 takes over"; echo "INFO $S"; }
B=$(blast); echo "INFO $B"
gt "$(echo "$B" | sed -n "s/.*tcpblast \([0-9]*\) bytes.*/\1/p")" 0 && pass "TCP through the C5 after the failover" || fail "TCP after the failover"
cmd wifi c6 on >/dev/null
sleep 20
S=$(cmd wifi); [ "$(word "$S" radio)" = c5 ] && pass "the C6 back: the C5 keeps the network" || { fail "C6 back"; echo "INFO $S"; }
all cfg | grep "wr_" | sed "s/^/INFO /"
all cfg | grep -q "wr_.* auto c5" && pass "learned: the network came up on the C5" || fail "learned setting"

[ $R = 0 ] || all log 80 | sed "s/^/LOG /"
$C launcher >/dev/null 2>&1
exit $R
'
