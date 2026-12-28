#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""End-to-end test of the built sdm-tui against tests/fake_server.py: real HTTP through curl, the real
signed bridge requests, every page, a forced stuck and a forced down state, the config file's
permission rule, and the interactive screen in a pseudo-terminal (keys, clean exit, exit on a signal,
and the terminal put back after a crash).

  end_to_end.py PATH/TO/sdm-tui
"""
import json
import os
import shutil
import pty
import select
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TOKEN = "e2e-signing-key"
checks = failed = 0


def check(cond, what):
    global checks, failed
    checks += 1
    if not cond:
        failed += 1
        print("FAIL:", what)


def main():
    exe = os.path.abspath(sys.argv[1])
    server = subprocess.Popen([sys.executable, os.path.join(HERE, "fake_server.py"), "--token", TOKEN, "--health-token", "nv-token"],
                              stdout=subprocess.PIPE, text=True)
    try:
        run(exe, json.loads(server.stdout.readline()))
    finally:
        server.terminate()
    print("%d end-to-end checks, %d failed" % (checks, failed))
    return 1 if failed else 0


def run(exe, ports):
    tmp = tempfile.mkdtemp(prefix="sdm-tui-e2e-")
    # A HOME with no Omarchy in it, so "auto" has to fall back quietly.
    env = dict(os.environ, HOME=tmp, XDG_CONFIG_HOME=os.path.join(tmp, "cfg"), TERM="xterm-256color", COLORTERM="truecolor")
    env.pop("NO_COLOR", None)
    env.pop("XDG_STATE_HOME", None)
    config = os.path.join(tmp, "cfg", "sdm-tui", "config.toml")

    def tui(*args, timeout=40):
        return subprocess.run([exe, *args], env=env, capture_output=True, text=True, timeout=timeout)

    def mode(name):
        urllib.request.urlopen("http://127.0.0.1:%d/_mode?m=%s" % (ports["metrics"], name), timeout=5).read()

    # No config yet: says how to get one, and --init writes a private example that parses.
    r = tui("--once")
    check(r.returncode == 1 and "--init" in r.stderr, "no config: points at --init")
    r = tui("--init")
    check(r.returncode == 0 and os.path.exists(config), "--init writes the example")
    check(os.stat(config).st_mode & 0o777 == 0o600, "--init: mode 0600")
    check(os.stat(os.path.dirname(config)).st_mode & 0o777 == 0o700, "--init: directory 0700")
    r = tui("--init")
    check(r.returncode == 1 and "already exists" in r.stderr, "--init never overwrites")

    text = """poll_s = 1
stuck_after_s = 4
[[server]]
name = "demo-box"
host = "127.0.0.1"
port = %(metrics)d
health_host = "127.0.0.1"
health_port = %(health)d
health_token = "nv-token"
[agents]
port = %(bridge)d
token = "%(token)s"
[health]
stuck_s = 3
""" % dict(ports, token=TOKEN)
    with open(config, "w") as f:
        f.write(text)

    # A token in a file others can read: refused, with the fix, and without echoing the token.
    os.chmod(config, 0o644)
    r = tui("--once", "--plain")
    check(r.returncode == 1 and "chmod 600" in r.stderr, "0644 config with tokens is refused")
    check(TOKEN not in r.stderr and "nv-token" not in r.stderr and r.stdout == "", "the refusal shows no token")
    os.chmod(config, 0o600)

    pages = {}
    for name in ("dash", "streams", "graphs", "health", "agents", "models"):
        r = tui("--once", "--plain", "--size", "80x24", "--page", name, "--wait", "4")
        check(r.returncode == 0, name + ": exit 0")
        pages[name] = r.stdout
        lines = r.stdout.split("\n")
        check(len(lines) == 25 and all(len(l) <= 80 for l in lines), name + ": 24 lines of at most 80 columns")
        check("demo-box" in r.stdout and "demo-flash-27b" in r.stdout and "OK BUSY" in r.stdout, name + ": server, model and state")
        check("\x1b" not in r.stdout, name + ": --plain has no escape codes")
        check(TOKEN not in r.stdout and "nv-token" not in r.stdout, name + ": no token on screen")
    d = pages["dash"]
    check("GENERATING" in d and "tok/s" in d and "run 2/4" in d, "dash: live activity")
    check("#0  decoding" in d, "dash: streams")
    check("NVIDIA GB10" in d and "Temp  72°C" in d and "Power 48.5W" in d, "dash: GPU health, read with the bearer token")
    check("3 working · 2 need you" in d and "APPROVE?" in d and "deploy-api" in d, "dash: agents, from the signed bridge")

    # Tokens never appear in a command line (where `ps` would show them to any local user): a curl that
    # logs its arguments stands in front of the real one. And no curl at all is an error on screen, not a crash.
    real_curl = shutil.which("curl")
    shim = os.path.join(tmp, "shim")
    os.makedirs(shim)
    with open(os.path.join(shim, "curl"), "w") as f:
        f.write('#!/bin/sh\necho "$@" >> "%s/argv.log"\nexec "%s" "$@"\n' % (shim, real_curl))
    os.chmod(os.path.join(shim, "curl"), 0o755)
    r = subprocess.run([exe, "--once", "--size", "80x24", "--plain"], env=dict(env, PATH=shim + os.pathsep + env.get("PATH", os.environ["PATH"])),
                       capture_output=True, text=True, timeout=40)
    argv_log = open(os.path.join(shim, "argv.log")).read()
    check("NVIDIA GB10" in r.stdout and ":%d/metrics" % ports["health"] in argv_log, "curl shim: the health read went through it")
    check("nv-token" not in argv_log and TOKEN not in argv_log and "Bearer" not in argv_log, "no token in any curl command line")
    empty = os.path.join(tmp, "nocurl")
    os.makedirs(empty)
    r = subprocess.run([exe, "--once", "--size", "80x24", "--plain"], env=dict(env, PATH=empty), capture_output=True, text=True, timeout=40)
    check(r.returncode == 0 and "DOWN" in r.stdout, "no curl installed: shown as down, not a crash")
    check("TG  live" in pages["streams"] and "Averages" in pages["streams"], "streams page")
    check("TG live tok/s" in pages["graphs"] and "KV %" in pages["graphs"], "graphs page")
    check("Machine" in pages["health"] and "RAM    94.2G/128G" in pages["health"], "health page")
    check("f filter: all (7)" in pages["agents"] and "kubectl apply" in pages["agents"] and "RISKY" in pages["agents"], "agents page")
    check("serving Demo Flash 27B" in pages["models"] and "Models (6) · 2 loaded" in pages["models"], "models page")
    check("SYSTEM-D  q quit" in d, "no Omarchy theme: the default theme, quietly")

    # Colour depths of the same frame.
    r = tui("--once", "--size", "80x24", "--color", "truecolor")
    check("\x1b[0;1;38;2;" in r.stdout and "38;5;" not in r.stdout, "truecolor output")
    r = tui("--once", "--size", "80x24", "--color", "256")
    check(";38;5;" in r.stdout and "38;2;" not in r.stdout, "256-colour output")
    r = tui("--once", "--size", "80x24", "--color", "none")
    check("38;" not in r.stdout and "48;" not in r.stdout and "\x1b[0;1;7m" in r.stdout, "no-colour output keeps bold and reverse")
    r = tui("--once", "--theme", "no-such-theme")
    check(r.returncode == 2 and "unknown theme" in r.stderr, "unknown theme is an error")
    r = tui("--list-themes")
    names = r.stdout.split()
    check(names[0] == "auto" and len(names) == 49, "49 theme names: auto, 6 original, SYSTEM-D and 41 btop")
    check(names[1:7] == ["dark-cockpit", "cyanotype", "bench-scope", "drafting-film", "night-watch", "okabe-ito"], "the six original themes first")
    check("SYSTEM-D" in names and "nord" in names and "tokyo-night" in names, "btop themes listed")

    # Following Omarchy: a current theme appears under ~/.local/state and the next start uses it.
    theme_dir = os.path.join(tmp, ".local", "state", "omarchy", "current", "theme")
    os.makedirs(theme_dir)
    with open(os.path.join(theme_dir, "colors.toml"), "w") as f:
        f.write('background = "#1a1b26"\nforeground = "#a9b1d6"\naccent = "#7aa2f7"\nmuted = "#414868"\n')
    with open(os.path.join(os.path.dirname(theme_dir), "theme.name"), "w") as f:
        f.write("tokyo-night\n")
    r = tui("--once", "--size", "80x24", "--color", "truecolor")
    check("omarchy: tokyo-night" in r.stdout, "omarchy theme: named in the footer")
    check(";48;2;26;27;38m" in r.stdout, "omarchy theme: its background colour is the page's")
    r = tui("--once", "--size", "80x24", "--color", "truecolor", "--theme", "nord")
    check("nord  " in r.stdout and "omarchy:" not in r.stdout and ";48;2;26;27;38m" not in r.stdout, "--theme overrides it")

    # Forced stuck: a request running and every counter frozen for longer than stuck_after_s.
    mode("stuck")
    r = tui("--once", "--plain", "--size", "80x24", "--wait", "9")
    check(" ! REQUEST STUCK" in r.stdout and "! STUCK" in r.stdout and "no token progress" in r.stdout, "stuck: band and activity line")
    check("demo-flash-27b" in r.stdout, "stuck: the model is still named")
    check("STUCK?" in r.stdout and "14.2" in r.stdout, "stuck: the GPU hint (busy GPU, low power)")
    r = tui("--once", "--size", "80x24", "--wait", "9", "--color", "none")
    check("\x1b[0;1;7m ! REQUEST STUCK" in r.stdout, "stuck without colour: a bold reverse-video band")
    mode("hot")
    r = tui("--once", "--plain", "--size", "80x24", "--wait", "4")
    check(" ! ZONE HOT 86C ! " in r.stdout and "OK BUSY" in r.stdout, "hot zone: alert band, state still shown")
    mode("busy")

    # A request finishes between polls: final figures and the last TTFT stay visible after the feed goes idle.
    mode("done")
    r = tui("--once", "--plain", "--size", "80x24", "--page", "streams", "--wait", "4")
    check(r.returncode == 0, "done: exit 0")
    check("done" in r.stdout and "25.0%" in r.stdout and "610ms" in r.stdout, "done: final figures and TTFT")
    check("run 0/4" in r.stdout and "OK IDLE" in r.stdout, "done: nothing running")
    check("recent 610ms" in r.stdout, "done: last TTFT remains between requests")

    mode("paused")
    r = tui("--once", "--plain", "--size", "80x24", "--wait", "4")
    check("PAUSED" in r.stdout and "DOWN" not in r.stdout and "hold" in r.stdout, "paused: 503 hold is PAUSED")
    mode("down")
    r = tui("--once", "--plain", "--size", "80x24", "--wait", "4")
    check("!! DOWN" in r.stdout and "PAUSED" not in r.stdout, "503 without pause header is DOWN")
    mode("busy")

    # The interactive screen, in a pseudo-terminal.
    out, status = interactive(exe, env, [(2.5, b"5"), (1.0, b"j"), (0.5, b"?"), (0.5, b" "), (0.5, b"t"), (0.5, b"j"), (0.5, b"\r"), (0.5, b"\x1b[C"), (0.8, b"q")])
    check(os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0, "interactive: q exits 0")
    check(out.startswith("\x1b[?1049h\x1b[?25l"), "interactive: enters the alternate screen, hides the cursor")
    check(out.rstrip().endswith("\x1b[?25h\x1b[?1049l"), "interactive: leaves it and shows the cursor again")
    check("f filter: all (7)" in out, "interactive: key 5 opened the agents page")
    check("Read-only: nothing here approves an agent" in out, "interactive: ? opened the help")
    check("dark-cockpit" in out and "Enter keeps" in out, "interactive: t opened the theme picker")
    check("Models (6)" in out, "interactive: right arrow moved on to the models page")
    check("\x1b[?2026h" in out, "interactive: frames are synchronised updates")

    for sig, name in ((signal.SIGTERM, "SIGTERM"), (signal.SIGHUP, "SIGHUP"), (signal.SIGINT, "SIGINT")):
        out, status = interactive(exe, env, [], kill_after=(2.0, sig))
        check(os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0, name + ": clean exit")
        check(out.rstrip().endswith("\x1b[?25h\x1b[?1049l"), name + ": terminal restored")
    out, status = interactive(exe, env, [], kill_after=(2.0, signal.SIGSEGV))
    check(os.WIFSIGNALED(status) and os.WTERMSIG(status) == signal.SIGSEGV, "crash: still dies of the signal")
    check(out.rstrip().endswith("\x1b[?25h\x1b[?1049l"), "crash: terminal restored first")
    out, status = interactive(exe, env, [], kill_after=(2.0, signal.SIGSEGV), check_tty=True)
    check("TTY-RESTORED" in out, "crash: the terminal is back in cooked mode with echo")

    # Not a terminal: says so instead of writing escape codes into a pipe.
    r = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=20, stdin=subprocess.DEVNULL)
    check(r.returncode == 2 and "needs a terminal" in r.stderr and r.stdout == "", "no terminal: refuses")

    # Forced down: nothing listening any more.
    with open(config, "w") as f:
        f.write('poll_s = 1\n[[server]]\nname = "demo-box"\nhost = "127.0.0.1"\nport = 1\n')
    r = tui("--once", "--plain", "--size", "80x24", "--wait", "5")
    check(" !! SERVER DOWN !! " in r.stdout and "refused" in r.stdout and "!! DOWN" in r.stdout, "down: band, reason and state")
    r = tui("--once", "--size", "80x24", "--wait", "5", "--color", "none")
    check("\x1b[0;1;7m !! SERVER DOWN" in r.stdout, "down without colour: a bold reverse-video band")
    r = tui("--host", "127.0.0.1:%d" % ports["metrics"], "--once", "--plain", "--size", "80x24")
    check("demo-flash-27b" in r.stdout and "no health endpoint configured" in r.stdout and "agent grid not configured" in r.stdout,
          "--host: works with no config file")


def interactive(exe, env, keys, kill_after=None, check_tty=False):
    """Runs sdm-tui on a pty, sends keys [(delay_s, bytes)], returns (output, wait status)."""
    pid, fd = pty.fork()
    if pid == 0:
        if check_tty:
            # A shell runs it, then reports whether the terminal it left behind echoes and is canonical.
            os.execvpe("sh", ["sh", "-c", '"$0"; s=$(stty -a); case "$s" in *" echo "*) case "$s" in *" icanon "*) echo TTY-RESTORED;; esac;; esac; exit 0', exe], env)
        os.execve(exe, [exe], env)
    import fcntl, struct, termios
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
    out = b""

    def pump(seconds):
        nonlocal out
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    data = os.read(fd, 65536)
                except OSError:
                    return False
                if not data:
                    return False
                out += data
        return True

    for delay, key in keys:
        pump(delay)
        os.write(fd, key)
    if kill_after:
        pump(kill_after[0])
        if check_tty:
            # The signal goes to sdm-tui (the shell's child), found through its process group.
            subprocess.run(["pkill", "-%d" % kill_after[1], "-P", str(pid)], check=False)
        else:
            os.kill(pid, kill_after[1])
    deadline = time.time() + 15
    status = None
    while time.time() < deadline:
        alive = pump(0.1)
        done, st = os.waitpid(pid, os.WNOHANG)
        if done:
            status = st
            pump(0.2)
            break
        if not alive:
            _, status = os.waitpid(pid, 0)
            break
    if status is None:
        os.kill(pid, signal.SIGKILL)
        _, status = os.waitpid(pid, 0)
        check(False, "sdm-tui did not exit")
    os.close(fd)
    return out.decode("utf-8", "replace"), status


if __name__ == "__main__":
    sys.exit(main())
