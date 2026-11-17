"""The end of a cutscene, from cutscene_skip.log (the game's working folder).

The game logs every matinee (Kismet SeqAct_Interp) that starts or stops
playing ("cinematic: matinee start|end <address> <name>"). A level has
matinees that loop all along (moving cars, ...) and never end; they start
with the level, before the first matinee end (the checkpoint's intro). A
cutscene is the matinees that start after that; it is over when all of them
have ended again (a cutscene may run several, the camera one longer).
A cutscene that was already over when the watch was made does not count.

  watch = CutsceneEnd(run_dir)   # before the cutscene ends
  ...
  if watch.over(): ...
"""
import os
import re

LINE = re.compile(rb"cinematic: matinee (start|end) ([0-9A-F]{8}) (.*)")


class CutsceneEnd:
    def __init__(self, run_dir):
        self.log = os.path.join(run_dir, "cutscene_skip.log")
        self.ended = None  # name of the cutscene's last matinee once it ended
        try:
            self.skip = os.path.getsize(self.log)  # ends logged before the watch
        except OSError:
            self.skip = 0

    def over(self):
        if self.ended:
            return True
        try:
            with open(self.log, "rb") as f:
                data = f.read()
        except OSError:
            return False
        data = data[:data.rfind(b"\n") + 1]  # whole lines only
        intro_over = False
        playing = {}  # cutscene matinees: address -> name
        last = None
        for m in LINE.finditer(data):
            if m.group(1) == b"end":
                intro_over = True
                if playing.pop(m.group(2), None) and m.start() >= self.skip:
                    last = m.group(3)
            elif intro_over:
                playing[m.group(2)] = m.group(3)
        if last and not playing:
            self.ended = last.decode(errors="replace").strip()
            return True
        return False
