#!/usr/bin/env python3
"""Creates a GitHub repository and pushes quest-mod to it.

Needs a GitHub token with "repo" scope in the GITHUB_TOKEN environment variable
(Freebuff: Settings -> Project settings -> Secrets). Optional: GITHUB_REPO (default
HyperViper-Menu), GITHUB_PRIVATE=1 for a private repository, GITHUB_USER to skip the
account lookup. The token is used only for this run and is never written to a file.
"""
import json
import os
import stat
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def api(url, token, method="GET", data=None):
    req = urllib.request.Request(url, method=method)
    req.add_header("Authorization", "Bearer " + token)
    req.add_header("Accept", "application/vnd.github+json")
    req.add_header("X-GitHub-Api-Version", "2022-11-28")
    req.add_header("User-Agent", "HyperViper-publish")
    body = None
    if data is not None:
        body = json.dumps(data).encode("utf-8")
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, data=body, timeout=30) as r:
            return r.status, json.loads(r.read().decode("utf-8") or "{}")
    except urllib.error.HTTPError as e:
        raw = e.read().decode("utf-8", "replace")
        try:
            return e.code, json.loads(raw)
        except json.JSONDecodeError:
            return e.code, {"message": raw}


def run(args, env=None, cwd=ROOT):
    r = subprocess.run(args, cwd=cwd, env=env, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit(f"{args[0]} failed")


def main():
    token = os.environ.get("GITHUB_TOKEN", "").strip()
    if not token:
        raise SystemExit("GITHUB_TOKEN is missing. Save a GitHub token (repo scope) in Settings -> Project settings -> Secrets.")
    name = os.environ.get("GITHUB_REPO", "HyperViper-Menu").strip() or "HyperViper-Menu"
    private = os.environ.get("GITHUB_PRIVATE", "") == "1"
    user = os.environ.get("GITHUB_USER", "").strip()
    if not user:
        code, me = api("https://api.github.com/user", token)
        if code != 200 or not me.get("login"):
            raise SystemExit(f"GitHub login failed ({code}): {me.get('message', 'check the token')}")
        user = me["login"]
    code, repo = api("https://api.github.com/user/repos", token, "POST", {
        "name": name,
        "description": "HyperViper Root Menu for Gorilla Tag - Quest mod menu, launcher, ESP, swing, soundboard and more",
        "private": private,
        "has_issues": True,
        "has_wiki": False,
    })
    if code == 422:
        code2, repo = api(f"https://api.github.com/repos/{user}/{name}", token)
        if code2 != 200:
            raise SystemExit(f"Repository {user}/{name} exists but could not be read: {repo.get('message', code2)}")
        print(f"Using existing repository https://github.com/{user}/{name}")
    elif code == 201:
        print(f"Created https://github.com/{user}/{name}")
    else:
        raise SystemExit(f"Could not create repository ({code}): {repo.get('message', '')}")

    git_dir = ROOT / ".git"
    if not git_dir.exists():
        run(["git", "init", "-b", "main"])
    if not (ROOT / ".gitignore").exists():
        (ROOT / ".gitignore").write_text("build/\ndist/\n__pycache__/\n*.pyc\n*.o\n*.so\n*.apk\nidsig\n.hyperviper/\n/*.tsv\n/letters.raw\n/letters.txt\n/window-*.mesh\n", encoding="utf-8")
    run(["git", "config", "user.name", "HyperViper"])
    run(["git", "config", "user.email", "hyperviper@users.noreply.github.com"])
    run(["git", "add", "-A"])
    has_head = subprocess.run(["git", "rev-parse", "--verify", "HEAD"], cwd=ROOT, capture_output=True).returncode == 0
    staged = subprocess.run(["git", "diff", "--cached", "--quiet"], cwd=ROOT, capture_output=True).returncode != 0
    if staged:
        message = os.environ.get("GITHUB_COMMIT_MSG") or ("Update HyperViper Root Menu" if has_head else "HyperViper Root Menu: ESP, Spider Swing, soundboard, graphics presets and menu designs")
        run(["git", "commit", "-m", message])
    elif not has_head:
        raise SystemExit("Nothing to commit")
    # Token goes through a temporary askpass script, not the remote URL or the git config.
    fd, askpass = tempfile.mkstemp(prefix="hv-askpass-")
    os.close(fd)
    Path(askpass).write_text("#!/bin/sh\ncase \"$1\" in *Username*) echo \"x-access-token\";; *) echo \"$HV_GITHUB_TOKEN\";; esac\n", encoding="utf-8")
    os.chmod(askpass, stat.S_IRWXU)
    env = dict(os.environ, HV_GITHUB_TOKEN=token, GIT_ASKPASS=askpass, GIT_TERMINAL_PROMPT="0")
    try:
        url = f"https://github.com/{user}/{name}.git"
        run(["git", "remote", "remove", "origin"], env=env) if "origin" in subprocess.run(
            ["git", "remote"], cwd=ROOT, capture_output=True, text=True).stdout.split() else None
        run(["git", "remote", "add", "origin", url], env=env)
        run(["git", "push", "-u", "origin", "HEAD:main"], env=env)
    finally:
        try:
            os.unlink(askpass)
        except OSError:
            pass
    print(f"Pushed to https://github.com/{user}/{name}")


if __name__ == "__main__":
    main()
