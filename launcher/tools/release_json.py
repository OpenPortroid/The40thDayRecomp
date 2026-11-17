"""Adds a release to versions.json (the repository root), which every launcher reads on start.

Game build (a branch's version):
    python launcher/tools/release_json.py game --branch main --version 0.2 \
        --zip out/ArmyOfTwo40thDay-v0.2.zip \
        --url https://github.com/OpenPortroid/The40thDayRecomp/releases/download/v0.2/ArmyOfTwo40thDay-v0.2.zip

  Before hashing, the archive gets ao40recomp.version (branch, version) next to ao40recomp.exe, so a package
  extracted by hand is known to the launcher too. Upload the archive AFTER running this (its SHA-256 is of the
  file as changed here). A version already in the branch is replaced.

Launcher (every launcher replaces itself with this one, newer or older):
    python launcher/tools/release_json.py launcher --version 0.2 --exe launcher/bin/ArmyOfTwo40thDayLauncher.exe \
        --url https://github.com/OpenPortroid/The40thDayRecomp/releases/download/launcher-v0.2/ArmyOfTwo40thDayLauncher.exe

  --version must be Updates.Version of that build (launcher/src/Updates.cs), or launchers would restart forever
  (they stop after one try).

Then commit versions.json and push to main.
"""
import argparse
import datetime
import hashlib
import json
import os
import shutil
import sys
import tempfile
import zipfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
MANIFEST = os.path.join(ROOT, "versions.json")
VERSION_FILE = "ao40recomp.version"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def stamp_zip(path, branch, version):
    """Writes ao40recomp.version into the archive, next to ao40recomp.exe (replacing an old one)."""
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
    exe = [n for n in names if n.replace("\\", "/").split("/")[-1].lower() == "ao40recomp.exe"]
    if not exe:
        sys.exit("error: %s has no ao40recomp.exe" % path)
    folder = exe[0].replace("\\", "/").rpartition("/")[0]
    target = (folder + "/" if folder else "") + VERSION_FILE
    text = "branch = %s\r\nversion = %s\r\n" % (branch, version)
    fd, tmp = tempfile.mkstemp(suffix=".zip", dir=os.path.dirname(os.path.abspath(path)))
    os.close(fd)
    with zipfile.ZipFile(path) as src, zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as dst:
        for info in src.infolist():
            if info.filename.replace("\\", "/") == target:
                continue
            dst.writestr(info, src.read(info.filename), compress_type=info.compress_type)
        dst.writestr(target, text)
    shutil.move(tmp, path)


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def save(m, path):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(m, f, indent=2, ensure_ascii=False)
        f.write("\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--manifest", default=MANIFEST, help="the versions.json to change (default: the repository's)")
    sub = ap.add_subparsers(dest="what", required=True)
    g = sub.add_parser("game")
    g.add_argument("--branch", required=True)
    g.add_argument("--version", required=True)
    g.add_argument("--zip", required=True)
    g.add_argument("--url", required=True)
    g.add_argument("--date", default=datetime.date.today().isoformat())
    g.add_argument("--no-stamp", action="store_true", help="do not write ao40recomp.version into the archive")
    lp = sub.add_parser("launcher")
    lp.add_argument("--version", required=True)
    lp.add_argument("--exe", required=True)
    lp.add_argument("--url", required=True)
    a = ap.parse_args()

    m = load(a.manifest)
    version = a.version.lstrip("vV")
    if a.what == "launcher":
        with open(a.exe, "rb") as f:
            if f.read(2) != b"MZ":
                sys.exit("error: %s is not a program" % a.exe)
        m["launcher"] = {"version": version, "url": a.url, "sha256": sha256(a.exe)}
        print("launcher %s  sha256 %s" % (version, m["launcher"]["sha256"]))
    else:
        branch = next((b for b in m.get("branches", []) if b.get("id") == a.branch), None)
        if branch is None:
            sys.exit("error: no branch %r in versions.json (add it by hand: id, name, requires)" % a.branch)
        if not a.no_stamp:
            stamp_zip(a.zip, a.branch, version)
        entry = {"version": version, "date": a.date, "url": a.url, "sha256": sha256(a.zip)}
        versions = [v for v in branch.setdefault("versions", []) if v.get("version", "").lstrip("vV") != version]
        versions.insert(0, entry)
        branch["versions"] = versions
        print("%s %s  sha256 %s" % (a.branch, version, entry["sha256"]))
    save(m, a.manifest)
    print("updated", a.manifest)


if __name__ == "__main__":
    main()
