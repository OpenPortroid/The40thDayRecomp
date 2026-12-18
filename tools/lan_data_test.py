"""Regression cases for an isolated test LAN server. Run write, restart, then read.

Use only with a fresh test directory. Both phases check the two test users
against the local FESL server and exercise the advertised presence port.
"""
import argparse
import os
import socket
import struct
import time
from contextlib import ExitStack
from pathlib import Path


def request(sock, stream, kind, **fields):
    body = "".join(f"{key}={value}\n" for key, value in fields.items()).encode() + b"\0"
    sock.sendall(struct.pack("!4sII", kind, 0xC0000001, len(body) + 12) + body)
    while True:
        reply, flags, size = struct.unpack("!4sII", stream.read(12))
        if not 12 <= size <= 1024 * 1024:
            raise ValueError(f"invalid packet length {size}")
        data = stream.read(size - 12).rstrip(b"\0").decode()
        values = dict(line.split("=", 1) for line in data.splitlines() if "=" in line)
        if reply == b"fsys" and values.get("TXN") in ("MemCheck", "Ping"):
            continue
        assert reply == kind and flags == (0 if kind == b"AUTH" else 0x80000001), (reply, flags)
        return values


def run(write):
    with ExitStack() as stack:
        def connect(port):
            sock = stack.enter_context(socket.create_connection(("127.0.0.2", port), timeout=5))
            return sock, stack.enter_context(sock.makefile("rb"))

        users = []
        for uid, total in ((901, "12"), (902, "35")):
            conn = connect(18131)
            hello = request(*conn, b"fsys", TXN="Hello")
            port = int(hello["messengerPort"])
            presence = connect(port)
            auth = request(*presence, b"AUTH", ID=uid)
            assert auth["ID"] == str(uid)
            login = request(*conn, b"acct", TXN="XBL360Login", gamertag=f"Test{uid}", xuid=uid)
            assert login["userId"] == str(uid)
            users.append((conn, uid, total))
            if write:
                for _ in range(2):
                    request(*conn, b"rank", TXN="UpdateStats", **{
                        "u.[]": 1, "u.0.o": uid, "u.0.s.[]": 1, "u.0.s.0.k": "sp_qa",
                        "u.0.s.0.v": total, "u.0.s.0.ut": 0})
                    request(*conn, b"acct", TXN="NuGrantEntitlement", groupName="qa",
                            entitlementTag=f"test_{uid}")

        for conn, uid, total in users:
            stats = request(*conn, b"rank", TXN="GetStats", **{"keys.[]": 1, "keys.0": "sp_qa"})
            assert stats["stats.0.value"] == total, stats
            grants = request(*conn, b"acct", TXN="NuGetEntitlements", groupName="qa")
            assert grants["entitlements.[]"] == "1", grants
            assert grants["entitlements.0.entitlementTag"] == f"test_{uid}", grants
            assert grants["entitlements.0.userId"] == str(uid), grants
        print(f"PASS presence {port}, stats, grants, user isolation")


def check_retry(directory):
    """Hold the Windows snapshot open across the writes and the first retry."""
    if os.name != "nt":
        raise SystemExit("locked-write requires Windows file sharing semantics")
    snapshot = directory / "ea_server_data.txt"
    # Create only in a fresh test directory, before the first client connects.
    with snapshot.open("x+") as locked:
        locked.write("S\t901\tsp_qa\t3\n")
        locked.flush()
        run(True)
        time.sleep(1.3)
        assert snapshot.read_text().splitlines() == ["S\t901\tsp_qa\t3"]
    # No more network requests. Check the disk before restarting the server.
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        lines = snapshot.read_text().splitlines()
        if len(lines) == 4:
            assert sorted(line.split("\t")[:4] for line in lines) == [
                ["E", "901", "qa", "test_901"], ["E", "902", "qa", "test_902"],
                ["S", "901", "sp_qa", "12"], ["S", "902", "sp_qa", "35"]]
            print("PASS automatic save after disconnect")
            return
        time.sleep(0.1)
    raise AssertionError(f"snapshot did not recover: {lines}")


def check_locked_start(directory):
    """Run before the first login on a fresh Windows test server."""
    if os.name != "nt":
        raise SystemExit("locked-start requires Windows file sharing semantics")
    import msvcrt
    import _winapi

    snapshot = directory / "ea_server_data.txt"
    original = ["S\t901\tsp_qa\t3", "S\t903\tsp_qa\t77", "E\t901\tqa\ttest_901\told\tproject\toriginal"]
    with snapshot.open("x") as out:
        out.write("\n".join(original) + "\n")
    handle = _winapi.CreateFile(str(snapshot), _winapi.GENERIC_READ, 0, 0, _winapi.OPEN_EXISTING, 0, 0)
    with os.fdopen(msvcrt.open_osfhandle(handle, os.O_RDONLY)) as locked:
        run(True)
        assert locked.read().splitlines() == original
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        lines = snapshot.read_text().splitlines()
        if "S\t902\tsp_qa\t35" in lines:
            assert len(lines) == 5 and "S\t901\tsp_qa\t12" in lines, lines
            assert original[1] in lines and original[2] in lines, lines
            assert sum(line.startswith("E\t902\tqa\ttest_902\t") for line in lines) == 1, lines
            print("PASS startup lock, updated totals, untouched user and original grant")
            return
        time.sleep(0.1)
    raise AssertionError(f"snapshot did not recover: {lines}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=("write", "read", "locked-write", "locked-start"))
    parser.add_argument("--server-dir", type=Path, help="fresh test server working directory for lock tests")
    args = parser.parse_args()
    if args.phase.startswith("locked-"):
        if not args.server_dir:
            parser.error(f"{args.phase} requires --server-dir")
        if args.phase == "locked-start":
            check_locked_start(args.server_dir)
        else:
            check_retry(args.server_dir)
    else:
        run(args.phase == "write")
