"""Run against an isolated local Versus LAN server with no active matches."""
import socket
import struct
import time
from contextlib import ExitStack


class Client:
    def __init__(self, stack, uid):
        self.socket = stack.enter_context(socket.create_connection(("127.0.0.1", 18485), timeout=3))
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


def test_lobby():
    with ExitStack() as stack:
        host, guest, extra = (Client(stack, uid) for uid in (901, 902, 903))
        gid = host.request("CGAM", LID=1, **{"MAX-PLAYERS": 2, "B-U-Mode": "VERSUS",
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
        host.request("RGAM", GID=gid)
        count(0)
        print("PASS: capacity, duplicate join, disconnect, slot reuse, duplicate leave, removal")


if __name__ == "__main__":
    test_lobby()
