"""Exercise Steam lobby publication in an isolated tools/run.py test instance.

Use --ao2_net_mode=steam --ao2_coop_server --net_gamertag=SteamTest
and add --versus for MP. Pass the test directory and campaign or mp here.
A real Steam account creates short-lived friends-only rooms. No invites.
"""
import argparse
import base64
import time
from contextlib import ExitStack
from pathlib import Path

from versus_lobby_test import Client


def wait_for(log, offset, message):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        lines = log.read_bytes()[offset:]
        if message in lines:
            return offset + lines.index(message) + len(message)
        time.sleep(0.1)
    raise AssertionError(f"Missing {message!r} in {log}")


def test_room(log, mode, capacity):
    offset = log.stat().st_size
    with ExitStack() as stack:
        host = Client(stack, 905)
        host.request("USER", NAME="SteamTest", LKEY="AO2LKEY905")
        fields = {"MAX-PLAYERS": capacity, "B-U-Mode": mode, "B-U-Private": "true"}
        if mode == "CAMPAIGN":
            fields.update({"XB360SESS": "-42", "B-U-Friendly": "01_03"})
        else:
            fields["B-version"] = "AO3MP"
        gid = host.request("CGAM", LID=1, **fields)["GID"]
        try:
            host.request("EGAM", LID=1, GID=gid, PORT=1000,
                         **{"R-XNADDR": base64.b64encode(bytes(36)).decode()})
            pid = host.receive("EGRQ")["PID"]
            host.request("EGRS", GID=gid, PID=pid, ALLOWED=1)
            host.receive("EGEG")
            if mode != "CAMPAIGN":
                offset = wait_for(log, offset, f"MP game {gid}: {mode} 1/{capacity}".encode())
            offset = wait_for(log, offset, b"friends only)")
            if mode != "CAMPAIGN":
                offset = wait_for(log, offset, b"MP roster: 1 Steam members, 0 remote peers")
            offset = wait_for(log, offset, b" created")
        finally:
            host.request("RGAM", GID=gid)
        wait_for(log, offset, b"leaving lobby")
        print(mode, "PASS Steam lobby creation and removal")


def test_browser(log):
    """Ask the local server for Steam rooms without joining anyone."""
    with ExitStack() as stack:
        client = Client(stack, 960)
        client.socket.settimeout(8)
        client.request("LLST")
        client.receive("LDAT")
        for mode in ("VERSUS", "EXTRACTION"):
            offset = log.stat().st_size
            reply = client.request("GLST", LID=1, **{
                "FILTER-ATTR-U-Mode": mode, "FILTER-NOT-PRIVATE": 1, "FILTER-MIN-SIZE": 1})
            wait_for(log, offset, b"lobby list:")
            ids = set()
            for _ in range(int(reply["NUM-GAMES"])):
                row = client.receive("GDAT")
                assert row["B-U-Mode"] == mode
                assert int(row["GID"]) >= 0x40000000 and row["GID"] not in ids
                assert 0 < int(row["AP"]) < int(row["MP"]) <= 12
                ids.add(row["GID"])
            print(mode, "PASS native Steam search, rooms:", len(ids))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("title", choices=["campaign", "mp"])
    args = parser.parse_args()
    log = args.directory / "steam.log"
    if args.title == "mp":
        test_browser(log)
        test_room(log, "EXTRACTION", 4)
        test_room(log, "VERSUS", 12)
    else:
        test_room(log, "CAMPAIGN", 2)
