"""Isolate the generated MP symbols without editing codegen output or SDK imports."""
import re
import sys
from pathlib import Path

source, output = map(Path, sys.argv[1:])
names = re.findall(r"^DECLARE_REX_FUNC\((\w+)\);", source.read_text(), re.M)
guest = [name for name in names if not name.startswith("__imp__")]
if "xstart" not in guest or "sub_825AAC98" not in guest:
    raise ValueError("Unexpected MP declarations")

# Expand the symbol before the SDK concatenates __imp__ or stringizes the
# weak alias. Leave the DLL imports (Xam etc.) shared between the images.
header = """#pragma once
#define PPCImageConfig MpImageConfig
#define PPCFuncMappings MpFuncMappings
#define DECLARE_REX_FUNC(name) MP_DECLARE(name)
#define MP_DECLARE(name) REX_EXTERN(name); REX_EXTERN(__imp__##name)
#define DEFINE_REX_FUNC(name) MP_DEFINE(name)
#define MP_DEFINE(name) __attribute__((alias("__imp__" #name))) __attribute__((weak, noinline)) extern "C" REX_FUNC(name); REX_EXTERN(__imp__##name)
"""
header += "".join(f"#define {name} mp_{name}\n" for name in guest)
if not output.exists() or output.read_text() != header:
    output.write_text(header, newline="")
