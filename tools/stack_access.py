"""Rewrites the recompiled code's stack accesses to plain memory accesses.

  python stack_access.py [--undo] [--mp]

The generated code reads and writes guest memory through volatile pointers,
with the 4 KB shift of the 0xE0000000 physical range added at run time
(REX_LOAD_U32 and the others in ao40recomp_pch.h). Accesses relative to r1
(the stack pointer) need neither: the stack lies below 0xE0000000 and only
its own thread touches it while the code runs. As plain accesses the
compiler forwards a store to the load that follows it (a float moved to an
integer register through the stack, a spill and its reload) and computes
no shift.

The rewrite is idempotent and runs after every codegen (build.cmd codegen);
--undo puts the original macros back.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, "port", "generated", "default")
NAME = "ao40recomp"
# --mp: the multiplayer executable's code (port/mp, Versus).
if "--mp" in sys.argv[1:]:
    GEN = os.path.join(ROOT, "port", "mp", "generated", "default")
    NAME = "ao40mp"
PCH = os.path.join(GEN, NAME + "_pch.h")

MARK = "// Stack (r1) accesses (tools/stack_access.py)"
MACROS = MARK + r"""
// Below 0xE0000000 and private to the thread: no volatile, no shift. The
// types may alias anything (the same bytes are also read through other
// registers, and at other widths).
typedef u16 __attribute__((may_alias, aligned(1))) rex_stack_u16;
typedef u32 __attribute__((may_alias, aligned(1))) rex_stack_u32;
typedef u64 __attribute__((may_alias, aligned(1))) rex_stack_u64;
#define REX_LOAD_STACK_U8(x) (*(u8*)(base + (u32)(x)))
#define REX_LOAD_STACK_U16(x) __builtin_bswap16(*(rex_stack_u16*)(base + (u32)(x)))
#define REX_LOAD_STACK_U32(x) __builtin_bswap32(*(rex_stack_u32*)(base + (u32)(x)))
#define REX_LOAD_STACK_U64(x) __builtin_bswap64(*(rex_stack_u64*)(base + (u32)(x)))
#define REX_STORE_STACK_U8(x, y) (*(u8*)(base + (u32)(x)) = (y))
#define REX_STORE_STACK_U16(x, y) (*(rex_stack_u16*)(base + (u32)(x)) = __builtin_bswap16(y))
#define REX_STORE_STACK_U32(x, y) (*(rex_stack_u32*)(base + (u32)(x)) = __builtin_bswap32(y))
#define REX_STORE_STACK_U64(x, y) (*(rex_stack_u64*)(base + (u32)(x)) = __builtin_bswap64(y))
"""
ANCHOR = "#define REX_MEMORY_SIZE"

TO_STACK = re.compile(r"REX_(LOAD|STORE)_(U8|U16|U32|U64)\(ctx\.r1\.u32\b")
FROM_STACK = re.compile(r"REX_(LOAD|STORE)_STACK_(U8|U16|U32|U64)\(")


def rewrite(path, pattern, repl):
    with open(path, encoding="utf-8", newline="") as f:
        text = f.read()
    new, count = pattern.subn(repl, text)
    if count:
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(new)
    return count


def main():
    undo = "--undo" in sys.argv[1:]
    with open(PCH, encoding="utf-8", newline="") as f:
        pch = old = f.read()
    if undo:
        if MARK in pch:
            start = pch.index(MARK)
            pch = pch[:start] + pch[start + len(MACROS):]
    elif MARK not in pch:
        if ANCHOR not in pch:
            sys.exit("no %s in %s" % (ANCHOR, PCH))
        pch = pch.replace(ANCHOR, MACROS + "\n" + ANCHOR, 1)
    if pch != old:
        with open(PCH, "w", encoding="utf-8", newline="") as f:
            f.write(pch)
    total = 0
    for path in sorted(glob.glob(os.path.join(GEN, NAME + "_recomp.*.cpp"))):
        if undo:
            total += rewrite(path, FROM_STACK, lambda m: "REX_%s_%s(" % (m.group(1), m.group(2)))
        else:
            total += rewrite(path, TO_STACK, lambda m: "REX_%s_STACK_%s(ctx.r1.u32" % (m.group(1), m.group(2)))
    print("%s %d stack accesses" % ("restored" if undo else "rewrote", total))


main()
