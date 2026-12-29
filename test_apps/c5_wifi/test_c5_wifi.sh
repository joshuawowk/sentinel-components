#!/usr/bin/env bash
# Device test of sapp_net's two Wi-Fi radios (sapp_net.h, "Two Wi-Fi radios") with the C5 Wi-Fi
# probe on a Tab5 plugged into this Linux PC (USB-C). Needs:
#   - a C5 running the C5 radio service (firmware/c5_radio) on the Tab5: any C5 adapter on the
#     Tab5's USB-A (a Waveshare C5 kit's CH343, the kit running the default build, link on UART0;
#     a XIAO's own USB with the bench build), found by sapp_net itself (CONFIG_SAPP_NET_C5);
#     C5_WIFI=uart for the wiring from Kconfig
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
C5_WIFI=${C5_WIFI:-usb}
SINK_PORT=${SINK_PORT:-5299}
export KVM_TOOLS C5_WIFI SINK_PORT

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
cmd cfg c5_wifi "$C5_WIFI" >/dev/null
cmd cfg -d radio_usb >/dev/null
cmd cfg -d c5_off >/dev/null
cmd restart >/dev/null
sleep 4
timeout 60 $C wait 30 >/dev/null || { echo "FAIL app did not answer after the restart"; exit 1; }

# ---- the C5 is sapp_net second radio
S=$(all netif); echo "$S" | sed "s/^/INFO /"
echo "$S" | grep -q "extra 0 \"C5 Wi-Fi\"" && pass "the C5 bridge is registered" || fail "the C5 bridge is registered"
S=$(all radio); echo "$S" | sed "s/^/INFO /"
end=$(( $(date +%s) + 30 )); S=""
while [ "$(date +%s)" -lt "$end" ]; do S=$(all wifi | grep "^c5 "); echo "$S" | grep -q "^c5 ready" && break; sleep 2; done
echo "INFO $S"; echo "$S" | grep -q "^c5 ready" && pass "sapp_net found the C5 by itself (c5 ready)" || fail "c5 ready"

# ---- start: the saved network comes up (the C6 first in auto)
S=$(wait_wifi any 90) && pass "Wi-Fi up at start on $(word "$S" radio)" || { fail "Wi-Fi up at start"; echo "INFO $S"; }
all wifi | grep "^link" | sed "s/^/INFO /"

# ---- the network list includes what the C5 hears (5 GHz too)
S=$(all wifi scan); echo "$S" | grep "^ap " | sed "s/^/INFO /"
echo "$S" | grep -q "^ap .*radios [c6+]*c5 " && pass "wifi scan lists networks from the C5" || fail "wifi scan lists networks from the C5"
echo "$S" | grep -Eq "^ap .*ch +(3[6-9]|[4-9][0-9]|1[0-9][0-9]) " && echo "INFO 5 GHz networks listed" || echo "INFO no 5 GHz network in reach"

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

# ---- the app claims the C5 for another mode: sapp_net lets go, the C6 carries, the C5 keeps the mode
S=$(cmd c5claim); echo "INFO $S"
M=$(word "$S" mode)
echo "$S" | grep -q "claimed 1" && pass "the app claimed the C5 ($M)" || fail "c5claim"
S=$(wait_wifi c6 90) && pass "after the claim the C6 carries the network" || { fail "C6 after the claim"; echo "INFO $S"; }
all wifi | grep "^c5 " | grep -q "^c5 app" && pass "c5 app: sapp_net reports the C5 as the app'"'"'s" || fail "c5 app"
sleep 15
S=$(all radio | grep "mode"); echo "INFO $S"
echo "$S" | grep -q "mode $M" && pass "15 s later the C5 is still in the app'"'"'s mode ($M)" || fail "the C5 kept the app'"'"'s mode"
S=$(all netif); echo "$S" | grep -q "extra 0 \"C5 Wi-Fi\" down" && pass "the C5 bridge is down" || { fail "C5 bridge down after the claim"; echo "$S"; }

[ $R = 0 ] || all log 80 | sed "s/^/LOG /"
$C launcher >/dev/null 2>&1
exit $R
'
