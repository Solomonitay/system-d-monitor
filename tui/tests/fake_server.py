#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A stand-in for everything sdm-tui reads, for the end-to-end test and for demo screenshots.

  fake_server.py [--mode busy|idle|stuck] [--metrics-port N] [--health-port N] [--bridge-port N]
                 [--token KEY] [--health-token T]

Three local HTTP servers (port 0 = any free port), all on 127.0.0.1:
  metrics  a TensorFold-shaped engine: /health, /v1/models, /metrics (with the App. A stream series)
  health   nv-monitor's /metrics, from test/fixtures/nv-monitor-dgx-spark/metrics.txt
  bridge   the agent grid bridge's read-only endpoints (/agents, /models, /swap), which check the
           request signature and sign their replies exactly as agent_grid.py does

The first line printed is a JSON object with the three ports. GET /_mode?m=NAME on the metrics port
switches mode while running:
  busy   two requests generating, counters moving
  idle   nothing running
  stuck  one request running and every counter frozen (the monitor's STUCK condition)
  hot    busy, with the hottest thermal zone past the warning threshold
  done   one request finishes between polls, then its slot goes idle
  paused / down  metrics answers 503, with or without X-SDM-Paused: hold
Every name and number here is invented.
"""
import argparse
import hashlib
import hmac
import json
import math
import os
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
NV_FIXTURE = os.path.join(HERE, "..", "..", "test", "fixtures", "nv-monitor-dgx-spark", "metrics.txt")

STATE = {"mode": "busy", "t0": time.time(), "frozen_at": None, "token": "", "health_token": "", "metrics_calls": 0}

AGENTS = [  # key, state, type, name, flags, age_s, choices, use, task, text
    ("a1b2c3d4", "B", "claude", "deploy-api", "CX", 95, "approve;deny", "ctx 41%", "Ship the rate limiter to staging",
     "wants to run: kubectl apply -f deploy/staging/ratelimit.yaml"),
    ("b2c3d4e5", "Q", "codex", "docs-refresh", "C", 420, "", "", "Refresh the API reference for v2",
     "Which changelog format do you want: keep-a-changelog or plain?"),
    ("c3d4e5f6", "W", "claude", "parser-fuzz", "C", 1260, "", "ctx 28% 134 turns", "Fuzz the config parser and fix what breaks",
     "Running the fuzzer on the TOML subset; 3 crashes fixed so far, 0 open."),
    ("d4e5f6a7", "W", "claude", "bench-kv", "CP", 310, "", "", "Benchmark KV cache reuse across restarts",
     "Collecting the third run; the first two agree within 2%."),
    ("e5f6a7b8", "W", "omp", "nightly-evals", "C", 5400, "", "", "Run the nightly eval suite on the new checkpoint",
     "On task 212 of 480; pass rate 91.3% so far."),
    ("f6a7b8c9", "D", "claude", "lint-sweep", "C", 7300, "", "ctx 63%", "Remove unused imports across the repo",
     "Done: 48 files changed, tests pass, PR opened."),
    ("a7b8c9d0", "D", "codex", "readme-typos", "C", 86400, "", "", "Fix typos in the README", "Done: 6 typos fixed."),
]

MODELS = [  # label, state, flags, note
    ("Demo Flash 27B", "serving", "", "chat"),
    ("Demo Flash 27B fp8", "loaded", "C", "chat"),
    ("Demo Coder 30B", "ready", "C", "chat"),
    ("Demo Vision 12B", "ready", "C", "image"),
    ("Demo Giant 120B", "ready", "", "chat - no room"),
    ("demo-embed:latest", "idle", "C", "ollama 0.3 GB"),
]


def now():
    """Seconds of simulated activity: stops advancing while stuck."""
    if STATE["frozen_at"] is not None:
        return STATE["frozen_at"]
    return time.time() - STATE["t0"]


def set_mode(mode):
    if mode not in ("busy", "idle", "stuck", "hot", "done", "paused", "down"):
        return
    if mode == "stuck" and STATE["frozen_at"] is None:
        STATE["frozen_at"] = time.time() - STATE["t0"]
    elif mode != "stuck" and STATE["frozen_at"] is not None:
        STATE["t0"] = time.time() - STATE["frozen_at"]
        STATE["frozen_at"] = None
    STATE["metrics_calls"] = 0
    STATE["mode"] = mode


def done_metrics_text():
    """One request finishes between polls, then its slot goes idle."""
    call = STATE["metrics_calls"]
    if call == 1:
        state, kv, generated_tokens, ttft, start = "decoding", 0.10, 10, 0.50, 7
        running, ttft_sum, ttft_count = 1, 0.50, 1
    elif call == 2:
        state, kv, generated_tokens, ttft, start = "done", 0.25, 40, 0.61, 7
        running, ttft_sum, ttft_count = 0, 1.11, 2
    else:
        state, kv, generated_tokens, ttft, start = "idle", 0, 0, 0.61, 0
        running, ttft_sum, ttft_count = 0, 1.11, 2
    lines = [
        "tensorfold:num_requests_running %d" % running,
        "tensorfold:num_requests_waiting 0",
        "tensorfold:prompt_tokens_total 5000",
        "tensorfold:generation_tokens_total 1000",
        "tensorfold:generation_tokens_running 0",
        "tensorfold:time_to_first_token_seconds_sum %.3f" % ttft_sum,
        "tensorfold:time_to_first_token_seconds_count %d" % ttft_count,
    ]
    for slot in range(4):
        if slot == 0:
            slot_state, slot_kv, slot_gen, slot_ttft, slot_start = state, kv, generated_tokens, ttft, start
        else:
            slot_state, slot_kv, slot_gen, slot_ttft, slot_start = "idle", 0, 0, "NaN", 0
        lines += [
            'tensorfold:stream_state{stream="%d",state="%s"} 1' % (slot, slot_state),
            'tensorfold:stream_generation_tokens{stream="%d"} %d' % (slot, slot_gen),
            'tensorfold:stream_ttft_seconds{stream="%d"} %s' % (slot, slot_ttft if isinstance(slot_ttft, str) else "%.3f" % slot_ttft),
            'tensorfold:stream_request_start_seconds{stream="%d"} %.2f' % (slot, slot_start),
            'tensorfold:kv_cache_usage_perc{stream="%d"} %.4f' % (slot, slot_kv),
        ]
    return "\n".join(lines) + "\n"


def generated(t):
    """Tokens generated by time t: a rate that wanders between 70 and 110 tok/s, so never decreasing."""
    return 90 * t - 140 * math.cos(t / 7)


def metrics_text():
    if STATE["mode"] == "done":
        return done_metrics_text()
    mode, t = STATE["mode"], now()
    busy = mode != "idle"
    minute = math.floor(t / 60) * 60  # requests "finish" on the minute: their tokens move to the total
    running = generated(t) - generated(minute) if busy else 0
    reqs = 400 + int(t / 60) * 2
    lines = [
        "tensorfold:num_requests_running %d" % (0 if not busy else 1 if mode == "stuck" else 2),
        "tensorfold:num_requests_waiting %d" % (1 if mode in ("busy", "hot") and int(t / 15) % 2 else 0),
        "tensorfold:prompt_tokens_total %d" % (4200000 + reqs * 5200),
        "tensorfold:prompt_tokens_cached_total %d" % (3100000 + reqs * 4100),
        "tensorfold:generation_tokens_total %d" % (250000 + generated(minute if busy else t)),
        "tensorfold:generation_tokens_running %d" % running,
        "tensorfold:request_prefill_time_seconds_sum %.3f" % (reqs * 1.6),
        "tensorfold:request_decode_time_seconds_sum %.3f" % (reqs * 7.1),
        "tensorfold:time_to_first_token_seconds_sum %.3f" % (reqs * 0.42),
        "tensorfold:time_to_first_token_seconds_count %d" % reqs,
        "tensorfold:e2e_request_latency_seconds_sum %.3f" % (reqs * 8.9),
        "tensorfold:e2e_request_latency_seconds_count %d" % reqs,
        "tensorfold:spec_decode_num_draft_tokens_total %d" % (180000 + reqs * 900),
        "tensorfold:spec_decode_num_accepted_tokens_total %d" % (130000 + reqs * 660),
        "tensorfold:preemptions_total 0",
    ]
    for slot in range(4):
        active = busy and (slot == 0 or (slot == 1 and mode != "stuck"))
        prefilling = active and slot == 1 and t - minute < 5
        state = "idle" if not active else "prefilling" if prefilling else "decoding"
        tokens = 0 if not active or prefilling else int(running * (0.58 if slot == 0 else 0.42))
        lines += [
            'tensorfold:stream_state{stream="%d",state="%s"} 1' % (slot, state),
            'tensorfold:stream_generation_tokens{stream="%d"} %d' % (slot, tokens),
            'tensorfold:stream_ttft_seconds{stream="%d"} %s' % (slot, "NaN" if not active or prefilling else "%.3f" % (0.31 + 0.2 * slot)),
            'tensorfold:stream_request_start_seconds{stream="%d"} %.2f' % (slot, STATE["t0"] + minute + slot if active else 0),
            'tensorfold:kv_cache_usage_perc{stream="%d"} %.4f' % (slot, (0.08 + 0.05 * slot + (t - minute) / 900) if active else 0),
        ]
    return "\n".join(lines) + "\n"


def health_text():
    """nv-monitor's reply. The fixture was recorded with a warm thermal zone (86 C, past the warning
    threshold): that is the "hot" mode; the others cool it. "stuck" adds the stuck hint's other half,
    a GPU pinned at high utilisation while drawing little power."""
    mode = STATE["mode"]
    put = {}
    if mode != "hot":
        put["nv_cpu_temperature_celsius"] = "71"
    if mode == "stuck":
        put["nv_gpu_utilization_percent"] = "98"
        put["nv_gpu_power_watts"] = "14.2"
    if mode == "idle":
        put["nv_gpu_utilization_percent"] = "0"
        put["nv_gpu_power_watts"] = "11.8"
    out = []
    for line in open(NV_FIXTURE).read().splitlines():
        name = line.split("{")[0].split(" ")[0]
        if name in put:
            line = line.rsplit(" ", 1)[0] + " " + put[name]
        out.append(line)
    return "\n".join(out) + "\n"


def agents_text(offset, flt):
    rows = [a for a in AGENTS if flt == "all" or (flt == "need" and a[1] in "BQ") or (flt == "work" and a[1] == "W") or (flt == "done" and a[1] == "D")]
    need = sum(1 for a in AGENTS if a[1] in "BQ")
    out = ["#3|total=%d|need=%d|health=" % (len(rows), need)]
    for a in rows[offset:offset + 16]:
        out.append("|".join(str(x) for x in a))
    return "\n".join(out) + "\n"


def models_text():
    state = "serving " + MODELS[0][0]
    out = ["#M1|id=0badcafe|state=" + state]
    for i, m in enumerate(MODELS):
        out.append("%d|%s|%s|%s|%s" % (i + 1, m[0], m[1], m[2], m[3]))
    return "\n".join(out) + "\n"


class Quiet(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *args):
        pass

    def reply(self, status, body, ctype="text/plain", headers=()):
        data = body.encode()
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        for k, v in headers:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)


class Metrics(Quiet):
    server_version = "TensorFold"

    def do_GET(self):
        url = urlparse(self.path)
        if url.path == "/_mode":
            set_mode(parse_qs(url.query).get("m", ["busy"])[0])
            self.reply(200, STATE["mode"] + "\n")
        elif url.path == "/health":
            self.reply(200, json.dumps({"status": "ok", "version": "1.1.8", "max_batch_size": 4, "warming": False}), "application/json")
        elif url.path == "/v1/models":
            self.reply(200, json.dumps({"object": "list", "data": [{"id": "demo-flash-27b", "context_length": 262144}]}), "application/json")
        elif url.path == "/metrics":
            if STATE["mode"] in ("paused", "down"):
                headers = [("X-SDM-Paused", "hold")] if STATE["mode"] == "paused" else []
                self.reply(503, "hold" if STATE["mode"] == "paused" else "down", headers=headers)
            else:
                STATE["metrics_calls"] += 1
                self.reply(200, metrics_text())
        else:
            self.reply(404, "not found")


class Health(Quiet):
    def do_GET(self):
        want = STATE["health_token"]
        if want and self.headers.get("Authorization") != "Bearer " + want:
            self.reply(401, "unauthorized")
        elif urlparse(self.path).path == "/metrics":
            self.reply(200, health_text())
        else:
            self.reply(404, "not found")


class Bridge(Quiet):
    def do_GET(self):
        key = STATE["token"].encode()
        signed, sep, sig = self.path.rpartition("&s=")
        q = parse_qs(urlparse(self.path).query)
        want = hmac.new(key, signed.encode(), hashlib.sha256).hexdigest()[:32]
        if not sep or not hmac.compare_digest(want, sig):
            return self.reply(403, "bad signature")  # unsigned: the caller reads it as "wrong token"

        def signed_reply(status, body):
            mac = hmac.new(key, ("%s\n%d\n" % (sig, status)).encode() + body.encode(), hashlib.sha256).hexdigest()[:32]
            self.reply(status, body, headers=[("X-Mac", mac)])

        try:
            ts = int(q.get("ts", ["0"])[0])
        except ValueError:
            ts = 0
        if abs(ts - time.time()) > 30:
            return signed_reply(403, "clock off %d" % time.time())
        path = urlparse(self.path).path
        if path == "/agents":
            signed_reply(200, agents_text(int(q.get("o", ["0"])[0]), q.get("f", ["all"])[0]))
        elif path == "/models":
            signed_reply(200, models_text())
        elif path == "/swap":
            signed_reply(200, "#W1|phase=idle|label=|min=0|ttft=|tps=|why=\n")
        else:
            signed_reply(404, "not found")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", default="busy", choices=["busy", "idle", "stuck", "hot", "done", "paused", "down"])
    ap.add_argument("--metrics-port", type=int, default=0)
    ap.add_argument("--health-port", type=int, default=0)
    ap.add_argument("--bridge-port", type=int, default=0)
    ap.add_argument("--token", default="demo-signing-key")
    ap.add_argument("--health-token", default="")
    args = ap.parse_args()
    STATE["token"], STATE["health_token"] = args.token, args.health_token
    set_mode(args.mode)
    servers = [ThreadingHTTPServer(("127.0.0.1", p), h)
               for p, h in ((args.metrics_port, Metrics), (args.health_port, Health), (args.bridge_port, Bridge))]
    print(json.dumps(dict(zip(("metrics", "health", "bridge"), (s.server_address[1] for s in servers)))), flush=True)
    for s in servers[1:]:
        threading.Thread(target=s.serve_forever, daemon=True).start()
    try:
        servers[0].serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())
