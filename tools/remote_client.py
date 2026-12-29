#!/usr/bin/env python3
"""Talk to a Tab5's web control from a script: the launcher, or an app built with sapp_remote.

    export SN_PASSWORD=...            # web control's password; asked for when not set
    remote_client.py HOST fp          # the certificate's fingerprint, to compare with the Tab5's screen
    remote_client.py HOST --fp HEX status
    remote_client.py HOST --fp HEX location 40.0 -100.0 --acc 8 --repeat 6
    remote_client.py HOST --fp HEX alerts --watch 60
    remote_client.py HOST --fp HEX start sentinel-tak
    remote_client.py HOST --fp HEX return           # exit code 3: the app asks first, and says why
    remote_client.py HOST --fp HEX return --yes     # goes on when it asks (start and tour have it too)
    remote_client.py HOST --fp HEX check            # while an app runs: what must be refused is
    remote_client.py HOST --fp HEX tour sentinel-tak sentinel-cctv

tour: from the launcher, start the first app, wait for it, start the second one from there, return to Sentinel, with one
sign-in for all of it. Every command signs out at the end. The password is sent only to a device whose certificate
has the fingerprint given with --fp. Exit code 0 when everything was as expected, 3 when an app would lose something by a
return or a start and asks first (sapp_remote_set_busy(); it goes on running), 1 for everything else, such as an app
that refuses to be left from afar (sapp_remote_set_refuse(); --yes changes nothing). Python 3.9 or later, no packages.
"""
import argparse
import getpass
import hashlib
import http.client
import json
import os
import ssl
import sys
import time


class Refused(Exception):
    def __init__(self, status, text):
        super().__init__(f"{status}: {text}")
        self.status, self.text = status, text


class Asks(Refused):
    """409 with "confirm": the app says what a return or a start would interrupt, and goes on with a yes."""


class Pinned(http.client.HTTPSConnection):
    """HTTPS to a self-signed certificate, checked by its SHA-256 before anything is sent."""

    def __init__(self, host, port, fp, timeout):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        super().__init__(host, port, timeout=timeout, context=ctx)
        self.fp, self.seen = fp, None

    def connect(self):
        super().connect()
        self.seen = hashlib.sha256(self.sock.getpeercert(binary_form=True)).hexdigest()
        if self.fp is not None and self.seen != self.fp:
            self.close()
            raise SystemExit(f"another certificate: {self.seen}. Nothing was sent.")


class Tab5:
    def __init__(self, host, port, fp):
        self.host, self.port, self.fp, self.token = host, port, fp, None
        self.yes = False        # the answer when an app asks before a return or a start

    def leave(self, path, body):
        """A return or a start from an app. When it asks first: again with a yes, or Asks."""
        try:
            return self.call("POST", path, body)
        except Asks as e:
            if not self.yes:
                raise
            print(f"the app asks first: {e.text} Yes.", flush=True)
            return self.call("POST", path, dict(body, confirm=True))

    def call(self, method, path, body=None, auth=True, timeout=15):
        c = Pinned(self.host, self.port, self.fp, timeout)
        try:
            h = {"Connection": "close"}
            if auth and self.token:
                h["Authorization"] = "Bearer " + self.token
            data = None
            if body is not None:
                data = json.dumps(body)
                h["Content-Type"] = "application/json"
            c.request(method, path, data, h)
            r = c.getresponse()
            text = r.read().decode("utf-8", "replace")
        finally:
            c.close()
        if r.status >= 400:
            asks = False
            try:
                j = json.loads(text)
                text = j["error"]
                asks = r.status == 409 and j.get("confirm") is True
            except (ValueError, KeyError, TypeError):
                pass
            raise (Asks if asks else Refused)(r.status, text)
        return json.loads(text) if text else {}

    def login(self, password):
        self.token = self.call("POST", "/api/v1/login", {"password": password, "token": True}, auth=False)["token"]

    def logout(self):
        if self.token:
            self.call("POST", "/api/v1/logout")
            self.token = None

    def info(self, timeout=5):
        return self.call("GET", "/api/v1/info", auth=False, timeout=timeout)

    def status(self):
        return self.call("GET", "/api/v1/status")

    def alerts(self, after=0):
        return self.call("GET", f"/api/v1/alerts?after={after}")

    def start(self, name):
        """From an app: by project or shown name. From the launcher: that app on flash, else in the library."""
        if self.info()["app"] != "launcher":
            return self.leave("/api/v1/apps/start", {"name": name})
        apps = [a for a in self.call("GET", "/api/v1/apps")["apps"] if name in (a.get("project"), a.get("name"))]
        if not apps:
            raise SystemExit(f"{name} is not on this Tab5")
        a = max(apps, key=lambda x: bool(x.get("on_flash")))
        return self.call("POST", "/api/v1/apps/start", {"id": a["id"]} if a.get("on_flash") else {"key": a["key"]})

    def wait_for(self, app, seconds=90):
        """Until `app` ("launcher" or a project name) answers; how long it took."""
        t0 = time.monotonic()
        seen = None
        while time.monotonic() - t0 < seconds:
            try:
                seen = self.info()["app"]
                if seen == app:
                    return time.monotonic() - t0
            except (OSError, http.client.HTTPException, Refused, ValueError):
                pass            # it restarts
            time.sleep(1)
        raise SystemExit(f"{app} did not answer within {seconds} s (last seen: {seen})")


def show(x):
    print(json.dumps(x, indent=2, ensure_ascii=False))


def watch(t, seconds):
    """Apps have no live events: ask for the status and fetch the alerts when it counts new ones, as the phone does."""
    end, run, after, n = time.monotonic() + seconds, None, 0, 0
    while True:
        app = t.status().get("app")
        if app and app["alert_seq"] != after:
            b = t.alerts(after)
            if run not in (None, b["run"]):
                b = t.alerts(0)         # the app started again
            run, after = b["run"], b["seq"]
            for a in b["alerts"]:
                n += 1
                print(f"alert {a['seq']}: {a['title']} | {a['text']}", flush=True)
        if time.monotonic() >= end:
            return n
        time.sleep(2)


def check(t):
    """While an app runs. Counts what is not as it should be."""
    bad = 0

    def want(name, status, *call, **kw):
        nonlocal bad
        try:
            t.call(*call, **kw)
            got = 200
        except Refused as e:
            got = e.status
        ok = got in status
        bad += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {name}: {got}")

    fix = {"lat": 40.0, "lon": -100.0, "acc_m": 8, "time": int(time.time())}
    for m, p, b in (("GET", "status", None), ("GET", "alerts", None), ("GET", "session", None), ("POST", "location", fix),
                    ("POST", "return", {}), ("POST", "apps/start", {"name": "x"}), ("POST", "logout", {})):
        want(f"without sign-in, {m} {p}", (401,), m, "/api/v1/" + p, b, auth=False)
    want("without sign-in, an app page", (401,), "GET", "/app/x", auth=False)
    app = t.status()["app"]
    print(f"     {app['name']} {app['version']}, asks for a location: {app['location']}")
    loc = (200,) if app["location"] else (404,)
    want("a location" + ("" if app["location"] else " nobody asked for"), loc, "POST", "/api/v1/location", fix)
    if app["location"]:
        want("a location out of range", (400,), "POST", "/api/v1/location", dict(fix, lat=91))
        want("a location without accuracy", (400,), "POST", "/api/v1/location", {k: fix[k] for k in ("lat", "lon", "time")})
    want("starting nothing", (400, 501), "POST", "/api/v1/apps/start", {"name": ""})
    want("the launcher's app list", (404,), "GET", "/api/v1/apps")
    token = t.token
    t.logout()
    t.token = token
    want("after sign-out", (401,), "GET", "/api/v1/status")
    t.token = None
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("host")
    p.add_argument("--port", type=int, default=443)
    p.add_argument("--fp", help="the certificate's SHA-256, with or without colons")
    s = p.add_subparsers(dest="cmd", required=True)
    for name in ("fp", "status", "check"):
        s.add_parser(name)
    yes = argparse.ArgumentParser(add_help=False)
    yes.add_argument("--yes", action="store_true", help="go on when the app says that this would interrupt something")
    s.add_parser("return", parents=[yes])
    q = s.add_parser("location")
    q.add_argument("lat", type=float)
    q.add_argument("lon", type=float)
    q.add_argument("--acc", type=float, default=10, help="accuracy in meters (0: not known)")
    q.add_argument("--age", type=int, default=0, help="measured this many seconds ago")
    q.add_argument("--repeat", type=int, default=1, help="send it so many times, 5 s apart")
    q = s.add_parser("alerts")
    q.add_argument("--watch", type=int, default=0, metavar="SECONDS")
    q.add_argument("--expect", type=int, default=0, metavar="N", help="fail with fewer alerts than this")
    s.add_parser("start", parents=[yes]).add_argument("name")
    q = s.add_parser("tour", parents=[yes])
    q.add_argument("first")
    q.add_argument("second")
    # A longitude such as -100.0 is a number, not an option: argparse accepts it as no option here looks like one.
    a = p.parse_args()

    fp = a.fp.replace(":", "").lower() if a.fp else None
    t = Tab5(a.host, a.port, fp)
    t.yes = getattr(a, "yes", False)
    if a.cmd == "fp":
        c = Pinned(a.host, a.port, None, 15)
        c.connect()
        c.close()
        print(":".join(c.seen[i:i + 2] for i in range(0, 64, 2)).upper())
        return 0
    if not fp or len(fp) != 64:
        p.error("--fp is needed: compare the fingerprint that `fp` prints with the one on the Tab5's screen")
    t.login(os.environ.get("SN_PASSWORD") or getpass.getpass("Web control password: "))
    bad = 0
    try:
        if a.cmd == "status":
            show(t.status())
        elif a.cmd == "location":
            for i in range(a.repeat):
                time.sleep(5 if i else 0)
                t.call("POST", "/api/v1/location",
                       {"lat": a.lat, "lon": a.lon, "acc_m": a.acc, "time": int(time.time()) - a.age})
                print("location sent", flush=True)
        elif a.cmd == "alerts":
            n = watch(t, a.watch)
            print(f"{n} alerts")
            bad = n < a.expect
        elif a.cmd == "start":
            show(t.start(a.name))
        elif a.cmd == "return":
            t.leave("/api/v1/return", {})
            print(f"the launcher answers after {t.wait_for('launcher'):.0f} s")
        elif a.cmd == "check":
            bad = check(t)
        else:
            for name in (a.first, a.second):
                t.start(name)
                print(f"{name} answers after {t.wait_for(name):.0f} s; signed in still: {t.status()['app']['version']}")
            t.leave("/api/v1/return", {})
            print(f"the launcher answers after {t.wait_for('launcher'):.0f} s; signed in still: "
                  f"{t.status()['launcher']['version']}")
    finally:
        try:
            t.logout()
        except (OSError, http.client.HTTPException, Refused) as e:
            print(f"(not signed out: {e or type(e).__name__})", file=sys.stderr)     # an app is starting: expected after start
    return 1 if bad else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Asks as e:
        print(f"the app asks first: {e.text} Send it again with --yes to go on.", file=sys.stderr)
        sys.exit(3)
    except Refused as e:
        sys.exit(f"refused, {e}")
    except (OSError, http.client.HTTPException) as e:
        sys.exit(f"no answer: {e or type(e).__name__}")
