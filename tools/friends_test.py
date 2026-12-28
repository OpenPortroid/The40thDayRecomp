"""Run against an isolated, disposable FESL server on 127.0.0.2. Restart between phases."""
import socket
import sys
from contextlib import ExitStack
from lan_data_test import request


def run(phase):
    with ExitStack() as stack:
        def login(uid, name):
            sock = stack.enter_context(socket.create_connection(("127.0.0.2", 18131), timeout=5))
            stream = stack.enter_context(sock.makefile("rb"))
            def call(action="List", target=0, query=""):
                return request(sock, stream, b"frnd", TXN=action, target=target, query=query)
            assert call()["status"] == "unavailable"
            assert request(sock, stream, b"acct", TXN="XBL360Login", gamertag=name,
                           xuid=uid)["friendService"] == "1"
            return call

        alice = login(901, "Alice")
        bob = login(902, "Боб")
        if phase == "invite":
            from versus_lobby_test import Client

            def visible(client):
                count = int(client.request("GLST", **{"FILTER-NOT-PRIVATE": 1})["NUM-GAMES"])
                return [client.receive("GDAT")["GID"] for _ in range(count)]

            host = Client(stack, 901)
            assert alice("Invite", 902)["status"] == "noMatch"
            gid = host.request("CGAM", LID=1, **{"MAX-PLAYERS": 4, "B-U-Mode": "VERSUS",
                                                "B-U-Private": "true"})["GID"]
            assert alice("Invite", 902)["status"] == "notOnline"
            guest, other = Client(stack, 902), Client(stack, 903)
            assert visible(guest) == []
            assert alice("Invite", alice(query="боб")["0.id"])["status"] == "invited"
            assert bob()["inviter"] == "Test901"
            assert visible(guest) == [gid] and visible(other) == []
            guest.close()
            assert visible(Client(stack, 902)) == []
            assert "inviter" not in bob()
            print("PASS", phase)
            return
        if phase == "send":
            assert alice(query="бОБ")["0.id"] == "902"
            assert alice("Request", 901)["status"] == "invalid"
            assert alice("Request", 999)["status"] == "invalid"
            assert alice("Request", 902)["0.kind"] == "sent"
            assert alice("Accept", 902)["status"] == "changed"
            assert bob("Decline", 901)["count"] == "0"
            assert alice("Request", 902)["0.kind"] == "sent"
            assert alice("Cancel", 902)["count"] == "0"
            assert alice("Request", 902)["0.kind"] == "sent"
            assert alice("Request", 902)["status"] == "changed"
            assert bob("Request", 901)["status"] == "changed"
        elif phase == "accept":
            assert bob()["0.kind"] == "incoming"
            assert bob("Accept", 901)["0.kind"] == "friend"
        elif phase != "read":
            raise ValueError(phase)
        if phase != "send":
            for user in (alice, bob):
                data = user()
                assert data["count"] == "1" and data["0.kind"] == "friend", data
            assert bob("Decline", 901)["status"] == "changed"
        print("PASS", phase)


if __name__ == "__main__":
    run(sys.argv[1])
