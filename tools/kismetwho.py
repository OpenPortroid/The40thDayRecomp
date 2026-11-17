"""What in a level's Kismet acts on an actor, and what leads there, back to the events.

  python tools/kismetwho.py --dir work\\run ACTOR [DEPTH]

ACTOR is the object's name (AO2GameplayMechanicsVolume_9). Prints each action that
has the actor in a variable, then the chain of ops whose outputs lead to it, up to
DEPTH steps (5). An event shows its originator and how many times it went. That
answers "why is this door, volume or trigger off, and what turns it on".
"""
import os
import struct
import sys

from ue3probe import Mem, objects

OBJ_VALUE = 148  # SeqVar_Object.ObjValue
INPUTS, OUTPUTS, VARIABLES, EVENTS = 144, 156, 168, 180
ORIGINATOR, TRIGGER_COUNT = 200, 224
REMOTE_EVENT_NAME, REMOTE_ACTION_NAME = 264, 228  # SeqEvent_RemoteEvent, SeqAct_ActivateRemoteEvent: EventName


def nested(m, base, size, stride_guess=64):
    """The pointers in an array of link structs: each struct holds TArrays of linked objects."""
    found = set()
    count = m.u32(base + 4) if size is None else size
    array = m.u32(base)
    if not array or not 0 < count < 64:
        return found
    raw = m.read(array, count * stride_guess)
    if not raw:
        return found
    words = struct.unpack(">%dI" % (len(raw) // 4), raw[:len(raw) // 4 * 4])
    for i in range(len(words) - 2):
        pointer, n, capacity = words[i:i + 3]
        if pointer > 0x10000 and 0 < n <= 32 and n <= capacity <= 256:
            links = m.read(pointer, n * 16)
            if links:
                found.update(struct.unpack(">%dI" % (len(links) // 4), links[:len(links) // 4 * 4]))
    return found


def main():
    args = sys.argv[1:]
    run_dir = "."
    if args and args[0] == "--dir":
        run_dir = args[1]
        args = args[2:]
    m = Mem(int(open(os.path.join(run_dir, "game.pid")).read()))
    name = args[0]
    depth = int(args[1]) if len(args) > 1 else 5
    ops, targets = {}, []
    for o in objects(m):
        cn = m.oname(m.u32(o + 52)) or ""
        path = m.path(o) or ""
        if m.oname(o) == name and "PersistentLevel" in path and "Main_Sequence" not in path:
            targets.append(o)
        if "Main_Sequence" in path and ("Seq" in cn or cn.startswith(("AO2Seq", "Sequence"))):
            ops[o] = (cn, path.split("Main_Sequence.")[-1])
    if not targets:
        sys.exit("no %s in the level" % name)
    variables = {o for o in ops if ops[o][0] == "SeqVar_Object" and m.u32(o + OBJ_VALUE) in targets}
    outputs, uses = {}, {}
    for o, (cn, _) in ops.items():
        if cn.startswith(("SeqVar", "InterpTrack", "InterpData", "InterpGroup")):
            continue
        outputs[o] = nested(m, o + OUTPUTS, None)
        uses[o] = nested(m, o + VARIABLES, None)

    def describe(o):
        cn, path = ops[o]
        if "Event" in cn:
            origin = m.u32(o + ORIGINATOR)
            return "%s, originator %s, went %d" % (path, m.oname(origin) if origin else "-", m.u32(o + TRIGGER_COUNT))
        return path

    seen = set()

    def back(o, level):
        # A remote event: the actions that fire it, by name.
        if ops[o][0] == "SeqEvent_RemoteEvent":
            wanted = m.u32(o + REMOTE_EVENT_NAME)
            print("%s(remote event %s)" % ("  " * level, m.name(wanted)))
            for other, (cn, _) in ops.items():
                if cn == "SeqAct_ActivateRemoteEvent" and m.u32(other + REMOTE_ACTION_NAME) == wanted and other not in seen:
                    seen.add(other)
                    print("%s<= %s" % ("  " * level, describe(other)))
                    if level < depth:
                        back(other, level + 1)
        for other, links in outputs.items():
            if o in links and other not in seen:
                seen.add(other)
                print("%s<- %s" % ("  " * level, describe(other)))
                if level < depth:
                    back(other, level + 1)

    direct = [o for o, links in uses.items() if links & (variables | set(targets))]
    # An event of the actor's own (a touch, a use) acts on nothing but starts things.
    direct += [o for o, (cn, _) in ops.items() if "Event" in cn and m.u32(o + ORIGINATOR) in targets]
    for o in direct:
        print(describe(o))
        back(o, 1)


if __name__ == "__main__":
    main()
