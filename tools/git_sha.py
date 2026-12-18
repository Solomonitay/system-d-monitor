# PlatformIO pre-script: bake the git short SHA (+ "+" when the tree is dirty) into the firmware as GIT_SHA.
import subprocess
Import("env")  # noqa: F821

def git(*a):
    try:
        return subprocess.check_output(("git",) + a, cwd=env["PROJECT_DIR"], stderr=subprocess.DEVNULL, text=True).strip()  # noqa: F821
    except Exception:
        return ""

sha = git("rev-parse", "--short=7", "HEAD") or "unknown"
if git("status", "--porcelain", "--untracked-files=no"):
    sha += "+"
env.Append(CPPDEFINES=[("GIT_SHA", env.StringifyMacro(sha))])  # noqa: F821
