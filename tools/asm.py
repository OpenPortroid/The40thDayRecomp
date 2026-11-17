r"""Disassembly (the asm comments) of recompiled functions, straight from the
generated code - no index, so it is never stale after a codegen.

  python asm.py 0x82EC11A0 [0x... ...]
  python asm.py --ao1 0x823E01D0      (the first game's port: %AO1% as in build.cmd,
                                       else ..\ArmyOfTwoRecompilation)
"""
import glob
import os
import sys

GEN = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "port", "generated", "default")


AO1 = os.path.join(os.environ.get("AO1") or
                   os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                                "ArmyOfTwoRecompilation"), "aot", "generated", "default")


def main():
    args = sys.argv[1:]
    gen = GEN
    if args[:1] == ["--ao1"]:
        gen = AO1
        args = args[1:]
    want = {("DEFINE_REX_FUNC(sub_%08X)" % int(a, 16)).encode() for a in args}
    for path in sorted(glob.glob(os.path.join(gen, "*_recomp.*.cpp"))):
        with open(path, "rb") as f:
            data = f.read()
        for key in list(want):
            at = data.find(key)
            if at < 0:
                continue
            want.discard(key)
            end = data.find(b"\nDEFINE_REX_FUNC(", at + 1)
            body = data[at:end if end > 0 else len(data)].decode("utf-8", "replace")
            print(key.decode()[16:-1], os.path.basename(path))
            pc = int(key[20:28], 16)
            for line in body.splitlines():
                if line.startswith("\t// "):
                    print("  %08X  %s" % (pc, line[4:]))
                    pc += 4
                elif line.startswith("loc_") or "Hook(" in line:
                    print(" " + line.strip())
        if not want:
            break


main()
