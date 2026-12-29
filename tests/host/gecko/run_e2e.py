#!/usr/bin/env python3
"""Runs test_e2e against the simulator, one case after another:  run_e2e.py <test_e2e binary>"""
import os
import subprocess
import sys
import tempfile
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_gbl     # noqa: E402
import sim_gecko    # noqa: E402

# gecko_result_t (include/gecko_job.h)
OK, FILE_READ, FILE_BAD, REFUSED, NO_BOOTLOADER, PORT_LOST, NOT_CONFIRMED, CANCELLED, NOT_STARTED, \
    UP_CANCELLED, REJECTED, UP_TIMEOUT, UP_LOST, FILE_ERROR, NO_RESULT, NOT_APP, RUN_NOT_SENT = range(17)

GOOD = make_gbl.build()
BADCRC = GOOD[:500] + bytes([GOOD[500] ^ 1]) + GOOD[501:]
# name, image, simulator options, mode, expected result, what the simulator must have logged
CASES = [
    ("in the bootloader", GOOD, [], "-", OK, ["complete", "run"]),
    ("entry by DTR/RTS", GOOD, ["--app-running"], "-", OK, ["entered", "complete", "run"]),
    ("noise and splits", GOOD, ["--noise", "--app-running"], "-", OK, ["entered", "complete", "run"]),
    ("NAK and a lost ACK", GOOD, ["--nak-every", "40", "--lose-ack", "20"], "-", OK, ["complete", "run"]),
    ("past block 255", make_gbl.build(70000), [], "-", OK, ["complete", "run"]),
    ("stays in the menu", GOOD, ["--boot-fails"], "-", NOT_APP, ["complete", "run"]),
    ("CAN halfway", GOOD, ["--reject-at", "50"], "-", REJECTED, ["aborted 04"]),
    ("unplugged at 30 %", GOOD, ["--disconnect-at", "30"], "-", UP_LOST, ["disconnected"]),
    ("unplugged at 90 %", GOOD, ["--disconnect-at", "90"], "-", UP_LOST, ["disconnected"]),
    ("cancelled", GOOD, [], "cancel", UP_CANCELLED, ["cancelled by sender"]),
    ("file changes", GOOD, [], "changed", FILE_ERROR, ["cancelled by sender"]),
    ("declined", GOOD, [], "decline", NOT_CONFIRMED, []),
    ("no bootloader", GOOD, ["--app-running", "--no-entry"], "-", NO_BOOTLOADER, []),
    ("bad CRC file", BADCRC, [], "-", FILE_BAD, []),
    ("bootloader image", make_gbl.build(bootloader=True), [], "-", REFUSED, []),
]


def main():
    failed = 0
    for name, image, extra, mode, want, log in CASES:
        master, slave = sim_gecko.open_pty()
        opts = sim_gecko.options(extra + ["--c-interval", "0.2", "--expect", str(len(image))])
        sim = sim_gecko.Sim(master, opts)
        with tempfile.NamedTemporaryFile(suffix=".gbl") as f:
            f.write(image)
            f.flush()
            path = os.ttyname(slave)

            def serve():
                sim.serve()
                if "disconnected" in sim.log:
                    os.close(master)        # the sender sees the port go

            thread = threading.Thread(target=serve, daemon=True)
            thread.start()
            try:
                run = subprocess.run([sys.argv[1], path, f.name, mode, str(want)], capture_output=True, text=True,
                                     timeout=60)
                out, code = run.stdout + run.stderr, run.returncode
            except subprocess.TimeoutExpired:
                out, code = "timed out\n", 1
        sim.stop = True
        thread.join(5)
        ok = code == 0 and sim.log == log
        if ok and want in (OK, NOT_APP):
            ok = sim.image[:len(image)] == image
        print("%-4s %s" % ("ok" if ok else "FAIL", name))
        if not ok:
            failed += 1
            print(out + "simulator: %s" % sim.log)
        os.close(slave)
        if "disconnected" not in sim.log:
            os.close(master)
    print("%d cases, %d failed" % (len(CASES), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
