# SPDX-License-Identifier: GPL-3.0-or-later
"""Publishes the current build and its source to a public GitHub repository.

  branch "updates": update.bin (manifest line, signature line, then the zip) and the launcher APK
  branch "main":    the source code, so the repository always matches the newest build

Git does the signing in: its own window opens in the browser the first time. Nothing here sees a password.
The repository's name is kept in .hyperviper/github.txt as owner/name.
"""
import os, re, shutil, subprocess, sys
from pathlib import Path

import hyperviper_server as hv

SHARED = [".gitattributes", ".gitignore", "CMakeLists.txt", "HyperViper Server.pyw", "LICENSE", "README.md",
          "dev-build.bat", "launcher", "pc", "scripts", "src", "tests"]
SETTING = "github.txt"


class PublishError(Exception):
    pass


def repository():
    try:
        name = (hv.KEYS / SETTING).read_text().strip()
    except OSError:
        return ""
    return name if valid(name) else ""


def valid(name):
    return re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9._-]{1,100}", name) is not None


def update_url(name):
    return f"https://raw.githubusercontent.com/{name}/updates/update.bin"


def shared_files(root):
    for top in SHARED:
        path = root / top
        for f in sorted(path.rglob("*")) if path.is_dir() else [path]:
            if f.is_file() and "__pycache__" not in f.parts and f.suffix not in (".apk", ".pem", ".keystore", ".pyc"):
                yield f.relative_to(root).as_posix(), f.read_bytes()


def check_private(files):
    """Last line of defence: nothing with a private key or this PC's user folder in it goes public."""
    home = str(Path.home())
    secrets = [b"-----BEGIN " + b"PRIVATE KEY", b"-----BEGIN " + b"EC PRIVATE KEY",
               *(h.lower().encode() for h in (home, home.replace("\\", "/"), home.replace("\\", "\\\\")))]
    for name, data in files.items():
        if any(s in data or s in data.lower() for s in secrets):
            raise PublishError(f"Not published: {name} has private information in it (a key or your user folder's name).")


def publish(builder, name, log=print, apk=None, remote=None):
    if not valid(name):
        raise PublishError("The repository has to look like owner/name.")
    builder.refresh()
    with builder.lock:  # so the build can't change halfway
        if builder.state != "ready":
            raise PublishError("The newest code doesn't compile yet, so nothing was published.")
        manifest, signature, data = builder.manifest, builder.signature, builder.zip
        source = dict(shared_files(builder.root))
    build = {"update.bin": f"{manifest}\n{signature}\n".encode() + data}
    if apk:
        build["HyperViper-Launcher.apk"] = Path(apk).read_bytes()
    check_private({**source, "update.bin": build["update.bin"]})
    remote = remote or f"https://github.com/{name}.git"
    title = "Build " + manifest.split()[0]
    # The source goes first: a build is never public without its source
    changed = push(builder.root / "build/github-main", remote, name, "main", source, title, log)
    changed |= push(builder.root / "build/github-updates", remote, name, "updates", build, title, log, keep=("HyperViper-Launcher.apk",))
    log(f"{title} is public. Launchers get it the next time they check." if changed else f"{title} was already public.")


def push(folder, remote, name, branch, files, title, log, keep=()):
    """Makes `branch` hold only `files`, and those named in `keep` if they are already there. `folder` is only this script's own copy of the branch."""
    env = {**os.environ, "GIT_TERMINAL_PROMPT": "0", "TZ": "UTC"}
    owner = name.split("/")[0]

    def git(*command, ok=(0,)):
        r = subprocess.run(["git", "-c", "core.autocrlf=false", "-c", "core.safecrlf=false", "-c", "commit.gpgsign=false",
                            "-c", f"user.name={owner}", "-c", f"user.email={owner}@users.noreply.github.com", *command],
                           cwd=folder, env=env, capture_output=True, text=True, errors="replace", creationflags=hv.NO_WINDOW)
        if r.returncode not in ok:
            lines = [l for l in r.stderr.splitlines() if l.strip()]
            raise PublishError(f"GitHub: {lines[0] if lines else 'git ' + command[0] + ' failed'}")
        return r

    folder.mkdir(parents=True, exist_ok=True)
    if not (folder / ".git").exists():
        git("init", "-q")
        git("remote", "add", "origin", remote)
    git("remote", "set-url", "origin", remote)
    if git("ls-remote", "--heads", "origin", f"refs/heads/{branch}").stdout.strip():
        git("fetch", "-q", "--depth", "1", "origin", f"refs/heads/{branch}")
        git("checkout", "-q", "-f", "--detach", "FETCH_HEAD")
    else:
        git("checkout", "-q", "--orphan", f"new-{branch}", ok=(0, 128))
    for old in folder.iterdir():
        if old.name != ".git" and old.name not in keep:
            shutil.rmtree(old) if old.is_dir() else old.unlink()
    for path, data in files.items():
        target = folder / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    git("add", "-A", "-f")
    if git("diff", "--cached", "--quiet", ok=(0, 1)).returncode == 0:
        return False
    git("commit", "-q", "-m", title)
    log(f"Sending {'the source code' if branch == 'main' else 'the build'} to GitHub...")
    git("push", "-q", "origin", f"HEAD:refs/heads/{branch}")
    return True


if __name__ == "__main__":  # python pc/publish.py [launcher.apk]
    try:
        publish(hv.Builder(), repository(), apk=sys.argv[1] if len(sys.argv) > 1 else None)
    except PublishError as e:
        sys.exit(str(e))
