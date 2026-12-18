"""Verify a local Windows build and its ZIP without publishing or launching the game."""
import hashlib
from pathlib import Path
import tempfile
import zipfile

import release


def check(directory):
    build = release.ROOT / "port/out/build/win-amd64-release"
    tag = "local-" + release.run("git", "rev-parse", "--short=12", "HEAD", capture=True).strip()
    marker = (build / release.MARKER).read_bytes()
    if f"release_version = {tag}".encode() not in marker.splitlines() or b"origin = local" not in marker.splitlines():
        raise ValueError("local marker does not match HEAD")
    release.check_exe(build / "ao40recomp.exe", tag)
    if "#define AO40_HAS_MP 1" not in (build / "mp_config.h").read_text():
        raise ValueError("Versus was not included in the local build")
    names = release.run("git", "ls-files", "port/localization/rus/*.int", capture=True).splitlines()
    if not names:
        raise ValueError("no Russian localization files tracked")
    allowed = release.REQUIRED_FILES | release.SETTINGS | {n.removeprefix("port/") for n in names}
    expected = allowed | {release.MARKER} | {n for n in release.OPTIONAL_FILES if (build / n).is_file()}
    path = directory / "test-local.zip"
    release.write_game_archive(path, build, allowed, marker)
    with zipfile.ZipFile(path) as archive:
        if sorted(archive.namelist()) != sorted(expected):
            raise ValueError("unexpected, missing or duplicate files")
        for name in sorted(expected):
            source = (release.ROOT / "port" if name in release.SETTINGS else build) / name
            with archive.open(name) as stream:
                sha = hashlib.sha256()
                for block in iter(lambda: stream.read(1024 * 1024), b""):
                    sha.update(block)
            if sha.hexdigest() != release.digest(source):
                raise ValueError(f"{name} differs from the local source")
    print(f"PASS {tag}, Versus enabled, {len(expected)} ZIP entries, CRC and SHA-256")
    print("ao40recomp.exe", release.digest(build / "ao40recomp.exe"))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        check(Path(temp))
