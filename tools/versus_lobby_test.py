"""Run against an isolated local Versus LAN server with no active matches."""
import socket
import struct
import time
from contextlib import ExitStack


class Client:
    def __init__(self, stack, uid):
        # The LAN server binds all interfaces. Avoid the public server's
        # loopback bridge, which listens specifically on 127.0.0.1.
        self.socket = stack.enter_context(socket.create_connection(("127.0.0.2", 18485), timeout=3))
        self.reader = stack.enter_context(self.socket.makefile("rb"))
        self.tid = 0
        self.request("CONN", PROT=2, PROD="ao3-360")
        self.request("USER", NAME=f"Test{uid}", LKEY=f"AO2LKEY{uid}")

    def close(self):
        self.reader.close()
        self.socket.close()

    def receive(self, expected, status=0):
        while True:
            kind, flags, size = struct.unpack("!4sII", self.reader.read(12))
            body = self.reader.read(size - 12).rstrip(b"\0").decode()
            if kind != b"PING":
                break
        assert (kind.decode(), flags) == (expected, status), (kind, flags, body)
        return dict(line.split("=", 1) for line in body.splitlines() if "=" in line)

    def request(self, kind, **fields):
        self.tid += 1
        fields["TID"] = self.tid
        body = "".join(f"{key}={value}\n" for key, value in fields.items()).encode() + b"\0"
        self.socket.sendall(struct.pack("!4sII", kind.encode(), 0x40000000, 12 + len(body)) + body)
        return self.receive(kind)


def test_lobby(mode="VERSUS"):
    with ExitStack() as stack:
        host, guest, extra = (Client(stack, uid) for uid in (901, 902, 903))
        gid = host.request("CGAM", LID=1, **{"MAX-PLAYERS": 2, "B-U-Mode": mode,
                                            "B-version": "AO3MP", "B-U-Private": "true"})["GID"]

        def join(client, denied=False):
            client.request("EGAM", LID=1, GID=gid, PORT=1000)
            pid = host.receive("EGRQ")["PID"]
            host.request("EGRS", GID=gid, PID=pid, ALLOWED=1)
            client.receive("EGEG", int.from_bytes(b"jden", "big") if denied else 0)
            return pid

        def count(n):
            for _ in range(30):
                if host.request("PCNT", LID=1)["COUNT"] == str(n):
                    return
                time.sleep(0.05)
            raise AssertionError(f"Expected {n} players")

        join(host)
        count(1)
        join(guest)
        count(2)
        join(extra, denied=True)
        count(2)
        join(guest)
        count(2)
        guest.close()
        count(1)
        pid = join(extra)
        count(2)
        for _ in range(2):
            host.request("PLVT", GID=gid, PID=pid)
            count(1)

        guest = Client(stack, 902)

        def pending():
            guest.request("EGAM", LID=1, GID=gid, PORT=1000)
            return host.receive("EGRQ")["PID"]

        def answer(pid):
            host.request("EGRS", GID=gid, PID=pid, ALLOWED=1)

        # A late approval after cancellation must not occupy the free slot.
        cancelled = pending()
        guest.request("ECNL", GID=gid)
        answer(cancelled)
        count(1)
        # Replacing a pending request invalidates the first host prompt.
        first, second = pending(), pending()
        answer(first)
        count(1)
        answer(second)
        assert guest.receive("EGEG")["PID"] == second
        count(2)
        host.request("PLVT", GID=gid, PID=second)
        count(1)
        # A guest can leave its own slot without waiting for the host.
        pid = join(guest)
        extra.request("PLVT", GID=gid, PID=pid)
        count(2)
        guest.request("PLVT", GID=gid, PID=pid)
        count(1)
        pending()
        host.request("RGAM", GID=gid)
        guest.receive("EGEG", int.from_bytes(b"jden", "big"))
        count(0)

        def create():
            return host.request("CGAM", LID=1, **{"MAX-PLAYERS": 2, "B-U-Mode": mode})["GID"]

        old = gid = create()
        pending()
        gid = create()
        guest.receive("EGEG", int.from_bytes(b"jden", "big"))
        count(1)
        host.request("RGAM", GID=old)
        count(1)
        join(host)
        pending()
        host.close()
        guest.receive("EGEG", int.from_bytes(b"jden", "big"))
        assert guest.request("PCNT", LID=1)["COUNT"] == "0"
        print(mode, "PASS: capacity, rejoin, cancel, late approval, leave, replacement, host loss")


def test_capacity(mode, capacity):
    """Check a reserved host slot and pending joins answered in reverse order."""
    with ExitStack() as stack:
        host = Client(stack, 910)
        guests = [Client(stack, 911 + i) for i in range(capacity)]
        gid = host.request("CGAM", LID=1, **{"MAX-PLAYERS": capacity, "B-U-Mode": mode})["GID"]
        pending = []
        for client in guests:
            client.request("EGAM", LID=1, GID=gid, PORT=1000)
            pending.append((client, host.receive("EGRQ")["PID"]))
        for index, (client, pid) in enumerate(reversed(pending)):
            host.request("EGRS", GID=gid, PID=pid, ALLOWED=1)
            denied = index == capacity - 1
            reply = client.receive("EGEG", int.from_bytes(b"jden", "big") if denied else 0)
            if not denied:
                assert reply["PID"] == pid
        assert int(host.request("PCNT", LID=1)["COUNT"]) == capacity
        host.request("EGAM", LID=1, GID=gid, PORT=1000)
        pid = host.receive("EGRQ")["PID"]
        host.request("EGRS", GID=gid, PID=pid, ALLOWED=1)
        host.receive("EGEG")
        observer = guests[0]
        assert observer.request("GLST", LID=1)["NUM-GAMES"] == "0"
        info = observer.request("GDAT", GID=gid)
        assert int(info["AP"]) == int(info["MP"]) == capacity
        observer.receive("GDET")
        users = [int(observer.receive("PDAT")["UID"]) for _ in range(capacity)]
        assert sorted(users) == [910] + list(range(912, 911 + capacity)), users
        host.request("RGAM", GID=gid)
        assert host.request("PCNT", LID=1)["COUNT"] == "0"
        print(mode, "PASS: reserved host slot, reverse approvals, full lobby, roster", capacity)


if __name__ == "__main__":
    test_lobby()
    test_lobby("EXTRACTION")
    test_capacity("EXTRACTION", 4)
    test_capacity("VERSUS", 12)
