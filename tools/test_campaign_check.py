"""Offline regression tests. Run python tools/test_campaign_check.py on Windows."""
from pathlib import Path
import tempfile
import json
import sys
import subprocess
import test_instance
import unittest
from unittest.mock import patch

import campaign_check as cc
import cp
import waitgame


def event(name):
    return f"travel event (frame 1, 0 player(s) in session): Checkpoint?CheckpointToLoad={name}\n".encode()


class CampaignTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = Path(temp.name)
        self.log = self.directory / "console_cmd.log"
        self.log.write_bytes(event("01_00"))

    def test_log(self):
        offset = self.log.stat().st_size
        self.assertIsNone(cc.latest_travel(self.log, offset))
        self.log.write_bytes(event("01_00") + event("01_01")[:-1])
        self.assertIsNone(cc.latest_travel(self.log, offset))
        self.log.write_bytes(event("01_00") + event("01_01") + event("01_011"))
        self.assertEqual(cc.latest_travel(self.log, offset)[1], b"01_011")
        self.log.write_bytes(event("01_00?checkpointtoload=01_01"))
        self.assertIsNone(cc.latest_travel(self.log, 0)[1])

    def test_coop_override(self):
        old = event("01_00")
        rewrite = b"co-op start: Checkpoint?CheckpointToLoad=01_00 -> Checkpoint?CheckpointToLoad=02_051\n"
        self.log.write_bytes(old + rewrite[:-1])
        self.assertIsNone(cc.latest_travel(self.log, 0, coop=True)[1])
        self.log.write_bytes(old + rewrite)
        offset, target = cc.latest_travel(self.log, len(old), coop=True)
        self.assertEqual(target, b"02_051")
        self.log.write_bytes(old + rewrite + event("01_01"))
        self.assertIsNone(cc.latest_travel(self.log, offset, coop=True)[1])

    def test_coop_rejects_versus(self):
        import coop
        with patch.object(coop, "boot", side_effect=AssertionError("unexpected boot")):
            for name in ("00_00", "00_05", "../01_01", "99_00"):
                with self.assertRaises(SystemExit):
                    coop.mission(name, [])

    def test_read_failure(self):
        with patch.object(waitgame, "u32", side_effect=[100, 200, 1, 300, 400, 500, OSError()]):
            self.assertIsNone(waitgame.gameplay(None))
        with patch.object(waitgame, "u32", side_effect=[100, 200, 1, 300, 400, 500, 128]):
            self.assertEqual(waitgame.gameplay(None), (500, False))

    def test_process_selection(self):
        with self.assertRaises(SystemExit):
            cp.select_pid([1, 2], self.directory, None)
        (self.directory / "game.pid").write_text("2")
        self.assertEqual(cp.select_pid([1, 2], self.directory, None), 2)
        self.assertEqual(cp.select_pid([1, 2], self.directory, 1), 1)
        with self.assertRaises(SystemExit):
            cp.select_pid([1], self.directory, None)

    def simulate(self, samples, interrupt=False):
        tick = 0

        def sleep(_):
            nonlocal tick
            tick += 1
            if interrupt and tick == 2:
                self.log.write_bytes(event("01_00") + event("01_01"))

        def running(handle, code):
            code._obj.value = 259
            return True

        with patch.object(cc.k32, "GetExitCodeProcess", running), \
                patch.object(cc, "gameplay", lambda _: samples[min(tick, len(samples)-1)]), \
                patch.object(cc.time, "monotonic", lambda: tick), patch.object(cc.time, "sleep", sleep):
            return cc.check(None, self.directory, "01_00", True, timeout=7)

    def test_stable_pawn(self):
        self.assertIn("elapsed=5.0s", self.simulate([(0, False), (10, True), None, (11, True)]))
        self.assertIn("elapsed=4.0s", self.simulate([(0, False), (10, True), (11, True)]))

    def test_no_false_completion(self):
        for sample in [None, (10, False)]:
            with self.assertRaisesRegex(SystemExit, "gone=False"):
                self.simulate([sample, (10, True)])
        with self.assertRaisesRegex(SystemExit, "event=False"):
            self.simulate([(0, False), (10, True)], interrupt=True)

    def test_instance_identity(self):
        # Only disposable Python children are used. The game is never started.
        command = [sys.executable, "-c", "import time; time.sleep(30)"]
        a = subprocess.Popen(command)
        b = subprocess.Popen(command)
        try:
            test_instance.record(self.directory, a)
            pid = self.directory / "game.pid"
            marker = self.directory / "game.instance"
            original = marker.read_text()
            pid.write_text(str(b.pid))
            with self.assertRaises(SystemExit):
                test_instance.stop(self.directory)
            pid.write_text(str(a.pid))
            record = json.loads(original)
            record["created"] += 1
            marker.write_text(json.dumps(record))
            with self.assertRaises(SystemExit):
                test_instance.stop(self.directory)
            marker.unlink()
            with self.assertRaises(SystemExit):
                test_instance.stop(self.directory)
            self.assertIsNone(a.poll())
            marker.write_text(original)
            subprocess.check_call([sys.executable, str(Path(__file__).with_name("run.py")),
                                   "stop", "--dir", str(self.directory)])
            self.assertIsNotNone(a.poll())
            self.assertIsNone(b.poll())
            self.assertFalse(pid.exists() or marker.exists())
            test_instance.stop(self.directory)
        finally:
            for process in (a, b):
                if process.poll() is None:
                    process.terminate()
                process.wait()

    def test_existing_command(self):
        command = self.directory / "console.txt"
        command.write_text("pending")
        with self.assertRaises(FileExistsError):
            cc.check(None, self.directory, "01_00", False)
        self.assertEqual(command.read_text(), "pending")
        self.assertEqual(len(list(self.directory.iterdir())), 2)


if __name__ == "__main__":
    unittest.main()
