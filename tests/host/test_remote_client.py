"""tools/remote_client.py when an app asks before a return or a start: exit codes, --yes, and what it sends. The script runs as a
user runs it, against a small server; only its TLS is replaced (a plain connection)."""
import contextlib
import http.client
import http.server
import io
import json
import os
import runpy
import sys
import threading

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools", "remote_client.py")
TEXT = "A series is running, 120 of 400 pictures."
sent, state = [], {"app": "sentinel-x", "answer": None, "refuses": False}
ARMED = "Room Sentry is armed. Disarm it on the Tab5 first."


class Tab5(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def reply(self, status, j):
        b = json.dumps(j).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        self.reply(200, {"app": state["app"]})

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or "{}")
        if self.path.endswith("/login"):
            return self.reply(200, {"token": "t"})
        if self.path.endswith("/logout"):
            return self.reply(200, {})
        sent.append((self.path, body))
        if state["answer"] and body.get("confirm") is not True:
            return self.reply(409, state["answer"])
        if state["refuses"]:
            return self.reply(409, {"error": ARMED})
        if self.path.endswith("/return"):
            state["app"] = "launcher"
        self.reply(202, {})


class Plain(http.client.HTTPConnection):
    """In place of the script's HTTPSConnection."""

    def __init__(self, host, port, timeout=None, context=None):
        super().__init__(host, port, timeout=timeout)

    def connect(self):
        super().connect()
        self.sock = Sock(self.sock)


class Sock:
    def __init__(self, s):
        self.s = s

    def getpeercert(self, binary_form):
        return b"cert"

    def __getattr__(self, n):
        return getattr(self.s, n)


def run(*args):
    """Exit code and everything it printed."""
    import hashlib
    sent.clear()
    state["app"] = "sentinel-x"
    sys.argv = ["remote_client.py", "127.0.0.1", "--port", str(srv.server_port), "--fp", hashlib.sha256(b"cert").hexdigest(), *args]
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        try:
            runpy.run_path(TOOL, run_name="__main__")
            code = 0
        except SystemExit as e:
            code = e.code if isinstance(e.code, int) else 0 if e.code is None else 1
            if isinstance(e.code, str):
                print(e.code)
    return code, out.getvalue()


http.client.HTTPSConnection = Plain
os.environ["SN_PASSWORD"] = "x"
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Tab5)
threading.Thread(target=srv.serve_forever, daemon=True).start()

R, S = "/api/v1/return", "/api/v1/apps/start"
state["answer"] = {"error": TEXT, "confirm": True}
code, out = run("return")
assert code == 3 and TEXT in out and sent == [(R, {})], (code, out, sent)
code, out = run("start", "sentinel-y")
assert code == 3 and TEXT in out and sent == [(S, {"name": "sentinel-y"})], (code, out, sent)
code, out = run("return", "--yes")
assert code == 0 and TEXT in out and sent == [(R, {}), (R, {"confirm": True})], (code, out, sent)
code, out = run("start", "sentinel-y", "--yes")
assert code == 0 and sent[1:] == [(S, {"name": "sentinel-y", "confirm": True})], (code, out, sent)
# Another 409 is a refusal: no yes for it, and exit code 1. So is a "confirm" that is not true.
for answer in ({"error": "The app is already leaving."}, {"error": TEXT, "confirm": "true"}):
    state["answer"] = answer
    code, out = run("return", "--yes")
    assert code == 1 and answer["error"] in out and sent == [(R, {})], (code, out, sent)
# The app refuses (sapp_remote_set_refuse()), at once or only at the yes: its sentence, exit code 1, and no further try.
state["refuses"] = True
for args, path, body in ((("return",), R, {}), (("start", "sentinel-y"), S, {"name": "sentinel-y"})):
    for answer, n in ((None, 1), ({"error": TEXT, "confirm": True}, 2)):
        state["answer"] = answer
        code, out = run(*args, "--yes")
        assert code == 1 and ARMED in out and sent == [(path, body), (path, dict(body, confirm=True))][:n], (code, out, sent)
state["refuses"] = False
# Nothing to ask: one request.
state["answer"] = None
code, out = run("return", "--yes")
assert code == 0 and sent == [(R, {})], (code, out, sent)
print("remote_client: ok")
