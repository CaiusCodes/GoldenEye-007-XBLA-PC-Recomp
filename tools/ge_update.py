#!/usr/bin/env python3
# GoldenEye 007 XBLA PC Recomp - updates for the Linux build (Python 3, standard library only).
#
# The Windows build does this in C++ (src/ge_update.h and the launcher's update window); this is
# the same procedure for the Linux release, shipped as resources/runtime/ge_update.py:
#
#   ge_update.py check <this version>   the game's Help & Options > Check for Updates. Prints
#                                       "latest <version>", "size <bytes>" and one result line:
#                                       "result newer", "result current" or "result error <why>".
#   ge_update.py install <release root> "GoldenEye 007.sh --update" (the game's Update Now):
#                                       downloads, checks and installs the latest release.
#                                       Prints "progress <0-100> <text>" lines, then "done <version>",
#                                       "current <version>" or "error <why>"; exit 0 / 0 / 1.
#   ge_update.py recover <release root> puts back what an update cut off half-way left.
#
# The one source is this project's GitHub releases: the latest release's tag (vX.Y.Z) and its
# asset GoldenEye-007-XBLA-PC-Recomp-vX.Y.Z-linux-x86_64.tar.gz, whose SHA-256 GitHub reports with
# the asset ("digest": "sha256:..."). Without a digest nothing is downloaded. Nothing is sent but
# the requests themselves (User-Agent "GoldenEye 007/<version>"). GE_UPDATE_API (environment, for
# testing) points at another releases URL; plain http is allowed only for 127.0.0.1.
#
# Only the program files are replaced: GoldenEye 007.sh, README.txt, recomplauncher.json,
# licenses/ and resources/runtime/ (not runtime/logs or runtime/screenshots). resources/assets
# (the imported game data) and resources/userdata (saves, ge.toml) are never touched; a release
# holds neither. Each new file is first written beside its target as <name>.update-new, then each
# target becomes <name>.update-old and the new file takes its name; any error puts everything
# back. resources/.update exists from the start of an install to its end, so a cut-off install is
# found and undone by "recover" at the next start: while both *.update-new and *.update-old files are
# there, the swap had not finished, so every old file goes back. GoldenEye 007.sh is replaced last.
import hashlib
import json
import os
import re
import shutil
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request

API = "https://api.github.com/repos/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest"
PREFIX = "GoldenEye-007-XBLA-PC-Recomp-v"
SUFFIX = "-linux-x86_64.tar.gz"
TOP = "GoldenEye 007"
NEW, OLD = ".update-new", ".update-old"
MAX_DOWNLOAD = 1 << 30


# ------------------------------------------------------------- versions --
def compare_natural(a, b):
    """Text with numbers in it, the numbers compared by value ("test9" < "test10")."""
    i = j = 0
    while i < len(a) and j < len(b):
        if a[i].isdigit() and b[j].isdigit():
            x = i
            while i < len(a) and a[i].isdigit():
                i += 1
            y = j
            while j < len(b) and b[j].isdigit():
                j += 1
            if int(a[x:i]) != int(b[y:j]):
                return -1 if int(a[x:i]) < int(b[y:j]) else 1
        else:
            if a[i] != b[j]:
                return -1 if a[i] < b[j] else 1
            i += 1
            j += 1
    return 1 if i < len(a) else -1 if j < len(b) else 0


def compare_versions(a, b):
    """"0.9.7" < "0.9.7a" < "0.9.8"; any "-pre" part is older than none (as src/ge_update.h)."""
    def split(v):
        if v[:1] in ("v", "V"):
            v = v[1:]
        pre = ""
        if "-" in v:
            v, pre = v.split("-", 1)
        m = re.match(r"^([0-9.]*)(.*)$", v)
        nums = [int(n) for n in m.group(1).split(".") if n]
        return nums, m.group(2).lower(), pre.lower()
    na, la, pa = split(a)
    nb, lb, pb = split(b)
    for k in range(max(len(na), len(nb))):
        x = na[k] if k < len(na) else 0
        y = nb[k] if k < len(nb) else 0
        if x != y:
            return -1 if x < y else 1
    c = compare_natural(la, lb)
    if c:
        return c
    if bool(pa) != bool(pb):
        return 1 if not pa else -1
    return compare_natural(pa, pb)


# ----------------------------------------------------------------- HTTP --
def allowed(url):
    u = urllib.parse.urlsplit(url)
    return u.scheme == "https" or (u.scheme == "http" and u.hostname == "127.0.0.1")


class SafeRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not allowed(newurl):
            raise urllib.error.URLError("refused a redirect to " + newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


OPENER = urllib.request.build_opener(SafeRedirect)


def open_url(url, version, accept):
    if not allowed(url):
        raise RuntimeError("only https addresses are used")
    req = urllib.request.Request(url, headers={"User-Agent": "GoldenEye 007/" + version, "Accept": accept})
    return OPENER.open(req, timeout=30)


def latest_release(version):
    """(version, url, size, sha256) of the latest release; url/sha256 are None when missing."""
    api = os.environ.get("GE_UPDATE_API") or API
    try:
        with open_url(api, version, "application/vnd.github+json") as r:
            root = json.loads(r.read(4 << 20).decode("utf-8"))
    except Exception as e:  # no network, GitHub down, rate limit...
        raise RuntimeError("GitHub could not be reached (%s)" % getattr(e, "reason", e))
    tag = str(root.get("tag_name") or "")
    latest = tag[1:] if tag[:1] in ("v", "V") else tag
    if not latest:
        raise RuntimeError("the latest release has no version")
    if not re.fullmatch(r"[0-9A-Za-z._-]+", latest):
        raise RuntimeError("the latest release's version could not be read")
    want = PREFIX + latest + SUFFIX
    url = size = sha = None
    for a in root.get("assets") or []:
        if a.get("name") != want:
            continue
        url = a.get("browser_download_url")
        size = a.get("size")
        digest = str(a.get("digest") or "").lower()
        if digest.startswith("sha256:") and re.fullmatch(r"[0-9a-f]{64}", digest[7:]):
            sha = digest[7:]
    return latest, url, size if isinstance(size, int) else 0, sha


# ---------------------------------------------------------------- check --
def check(current):
    try:
        latest, url, size, sha = latest_release(current)
    except RuntimeError as e:
        print("result error %s" % e)
        return 0
    print("latest %s" % latest)
    print("size %d" % size)
    if compare_versions(latest, current) <= 0:
        print("result current")
    elif not url:
        print("result error release v%s has no Linux download" % latest)
    elif not sha:
        print("result error release v%s has no checksum, so its download could not be checked" % latest)
    else:
        print("result newer")
    return 0


# -------------------------------------------------------------- install --
def progress(pct, text):
    print("progress %d %s" % (pct, text), flush=True)


def program_file(rel):
    """Whether a release-relative path is a program file an update replaces."""
    parts = rel.split("/")
    if len(parts) == 1:
        return parts[0] in ("GoldenEye 007.sh", "README.txt", "recomplauncher.json")
    if parts[0] == "licenses":
        return True
    if len(parts) >= 3 and parts[0] == "resources" and parts[1] == "runtime":
        return not (len(parts) >= 4 and parts[2] in ("logs", "screenshots"))
    return False


def unpack(archive, dest):
    """Unpacks the release's regular files below dest; refuses anything else. Returns rel paths."""
    files = []
    with tarfile.open(archive, "r:gz") as tar:
        for m in tar:
            name = m.name
            if name.startswith("./"):
                name = name[2:]
            parts = name.rstrip("/").split("/")
            if (not name or name.startswith("/") or "\\" in name or any(p in ("", ".", "..") for p in parts)
                    or parts[0] != TOP):
                raise RuntimeError("the download holds an unexpected path (%s)" % m.name)
            if m.isdir():
                continue
            if not m.isfile():
                raise RuntimeError("the download holds a link or device (%s)" % m.name)
            rel = "/".join(parts[1:])
            if not rel:
                continue
            target = os.path.join(dest, rel)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            src = tar.extractfile(m)
            with open(target, "wb") as out:
                shutil.copyfileobj(src, out)
            os.chmod(target, 0o755 if m.mode & 0o111 else 0o644)
            files.append(rel)
    return files


def flush(path):
    """Waits until a file (or a folder's renames) is on the disk, where the system can."""
    try:
        fd = os.open(path, os.O_RDONLY)
    except OSError:
        return
    try:
        os.fsync(fd)
    except OSError:
        pass
    finally:
        os.close(fd)


def install(root):
    root = os.path.abspath(root)
    res = os.path.join(root, "resources")
    runtime = os.path.join(res, "runtime")
    work = os.path.join(res, ".update")
    try:
        with open(os.path.join(runtime, "version.txt")) as f:
            current = f.read().strip()
    except OSError:
        print("error this folder is not a GoldenEye 007 release (resources/runtime/version.txt is missing)")
        return 1
    progress(2, "Asking GitHub for the latest release")
    try:
        latest, url, size, sha = latest_release(current)
    except RuntimeError as e:
        print("error %s" % e)
        return 1
    if compare_versions(latest, current) <= 0:
        print("current %s" % current)
        return 0
    if not url:
        print("error release v%s has no Linux download" % latest)
        return 1
    if not sha:
        print("error release v%s has no checksum, so its download could not be checked" % latest)
        return 1
    if not allowed(url):
        print("error the download address is not https")
        return 1

    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    archive = os.path.join(work, PREFIX + latest + SUFFIX)
    try:
        # 1. Download, hashing as it comes.
        h = hashlib.sha256()
        got = 0
        with open_url(url, current, "application/octet-stream") as r, open(archive, "wb") as out:
            total = int(r.headers.get("Content-Length") or size or 0)
            last = -1
            while True:
                chunk = r.read(1 << 16)
                if not chunk:
                    break
                got += len(chunk)
                if got > MAX_DOWNLOAD:
                    raise RuntimeError("the download is far larger than a release")
                h.update(chunk)
                out.write(chunk)
                pct = 5 + (70 * got // total if total else 0)
                if pct != last:
                    progress(min(pct, 75), "Downloading v%s (%d of %d MB)" % (latest, got >> 20, total >> 20))
                    last = pct
        progress(76, "Checking the download")
        if h.hexdigest() != sha:
            raise RuntimeError("the download does not match GitHub's checksum; nothing was changed")
        # 2. Unpack and check it is a GoldenEye 007 release of that version.
        progress(80, "Unpacking")
        release = os.path.join(work, "release")
        files = unpack(archive, release)
        try:
            with open(os.path.join(release, "resources", "runtime", "version.txt")) as f:
                if f.read().strip() != latest:
                    raise RuntimeError("the download is not release v%s" % latest)
        except OSError:
            raise RuntimeError("the download is not a GoldenEye 007 release")
        for need in ("GoldenEye 007.sh", "resources/runtime/GoldenEye 007"):
            if need not in files:
                raise RuntimeError("the download is not a GoldenEye 007 release (%s is missing)" % need)
        # The start script last: until the rest is in place, the old one starts and undoes a cut-off update.
        files = sorted((f for f in files if program_file(f)), key=lambda f: f == "GoldenEye 007.sh")
        # 3. Every new file beside its target.
        progress(90, "Installing")
        staged = []
        try:
            for rel in files:
                target = os.path.join(root, rel)
                os.makedirs(os.path.dirname(target), exist_ok=True)
                staged.append(target + NEW)
                shutil.copy2(os.path.join(release, rel), target + NEW)
                flush(target + NEW)
        except OSError as e:
            for s in staged:
                try:
                    os.remove(s)
                except OSError:
                    pass
            raise RuntimeError("could not write %s (%s); nothing was changed" % (rel, e.strerror))
        # 4. Swap them in; undo everything on a failure.
        done = []
        try:
            for rel in files:
                target = os.path.join(root, rel)
                had_old = os.path.lexists(target)
                if had_old:
                    os.replace(target, target + OLD)
                try:
                    os.replace(target + NEW, target)
                except OSError:
                    if had_old:
                        os.replace(target + OLD, target)
                    raise
                done.append((target, had_old))
        except OSError as e:
            stuck = False
            for target, had_old in reversed(done):
                try:
                    if had_old:
                        os.replace(target + OLD, target)
                    else:
                        os.remove(target)
                except OSError:
                    stuck = stuck or had_old
            if stuck:  # resources/.update and the new files stay: the next start puts the rest back
                print("error could not replace %s (%s); start GoldenEye 007 again to put the old version back"
                      % (rel, e.strerror))
                return 1
            for s in staged:
                try:
                    os.remove(s)
                except OSError:
                    pass
            raise RuntimeError("could not replace %s (%s); nothing was changed" % (rel, e.strerror))
        for folder in {os.path.dirname(target) for target, _ in done}:
            flush(folder)
        # 5. The old files go.
        for target, had_old in done:
            if had_old:
                try:
                    os.remove(target + OLD)
                except OSError:
                    pass
    except RuntimeError as e:
        shutil.rmtree(work, ignore_errors=True)
        print("error %s" % e)
        return 1
    except Exception as e:  # network cut off mid-download, disk full...
        shutil.rmtree(work, ignore_errors=True)
        print("error %s" % (getattr(e, "reason", None) or e))
        return 1
    shutil.rmtree(work, ignore_errors=True)
    progress(100, "Updated to v%s" % latest)
    print("done %s" % latest)
    return 0


def recover(root):
    """Puts back what a cut-off install left. Every new file is written before the first swap and
    each swap uses one up, so new and old files together mean it stopped between two swaps: all the
    old ones go back then. Otherwise only an old file without its target is restored. The other
    leftovers are removed, and so is resources/.update."""
    root = os.path.abspath(root)
    work = os.path.join(root, "resources", ".update")
    if not os.path.isdir(work):
        return 0
    places = [root, os.path.join(root, "licenses"), os.path.join(root, "resources", "runtime")]
    new, old = [], []
    for place in places:
        walk = os.walk(place) if place != root else [(root, [], os.listdir(root))]
        for folder, _, names in walk:
            new += [os.path.join(folder, n) for n in names if n.endswith(NEW)]
            old += [os.path.join(folder, n) for n in names if n.endswith(OLD)]
    mixed = bool(new and old)
    stuck = False
    for p in old:
        base = p[: -len(OLD)]
        try:
            if mixed or not os.path.lexists(base):
                os.replace(p, base)
                print("put back %s (an update was cut off)" % os.path.relpath(base, root))
            else:
                os.remove(p)
        except OSError:
            stuck = True
    if mixed and stuck:
        return 0  # the new files stay, so the next start tries again
    for p in new:
        try:
            os.remove(p)
        except OSError:
            pass
    shutil.rmtree(work, ignore_errors=True)
    return 0


def main(argv):
    if len(argv) == 3 and argv[1] == "check":
        return check(argv[2])
    if len(argv) == 3 and argv[1] == "install":
        return install(argv[2])
    if len(argv) == 3 and argv[1] == "recover":
        return recover(argv[2])
    print(__doc__ or "usage: ge_update.py check <version> | install <root> | recover <root>", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
