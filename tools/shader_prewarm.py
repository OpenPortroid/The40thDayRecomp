"""Build a local startup shader catalog from native renderer pipeline captures."""

import argparse
import csv
import os
import struct
from pathlib import Path


HEADER = struct.Struct("<III")
SHADER = struct.Struct("<BQQI")
MAGIC = 0x50324F41  # AO2P
VERSION = 1
PIPELINE_KEY_SIZE = 64


def read_shaders(path, pipelines):
    with path.open("rb") as source:
        if source.read(HEADER.size) != HEADER.pack(MAGIC, VERSION, PIPELINE_KEY_SIZE):
            raise ValueError(f"{path}: unsupported pipeline storage format")

        while tag := source.read(1):
            offset = source.tell() - 1
            if tag == b"P":
                size = PIPELINE_KEY_SIZE + 32  # Four uint64_t shader IDs, then PipelineKey.
                record = source.read(size)
                if len(record) == size:
                    if any(record[32:48]):
                        raise ValueError(f"{path}: non-null shader pointers at offset {offset}")
                    pipelines.add(record)
                    continue
            elif tag == b"S":
                header = source.read(SHADER.size)
                if len(header) == SHADER.size:
                    stage, shader_hash, modification, count = SHADER.unpack(header)
                    if stage in (0, 1) and 0 < count <= 65536:
                        code = source.read(4 * count)
                        if len(code) == 4 * count:
                            yield (stage, shader_hash, modification), header + code
                            continue
            raise ValueError(f"{path}: invalid pipeline record at offset {offset}")


def validate_paths(output, captures):
    # AO2P v1 has no title ID. Check conventional names where available,
    # keeping renamed captures usable for historical comparisons.
    modes = set()
    for path in [output, *captures]:
        name = path.name.lower()
        if name in ("pipelines.bin", "shader_prewarm.bin", "shader_use.csv"):
            modes.add("campaign")
        elif name in ("pipelines_mp.bin", "shader_prewarm_mp.bin", "shader_use_mp.csv"):
            modes.add("Versus")
    if len(modes) > 1:
        raise ValueError("cannot mix campaign and Versus catalogs or captures")
    if any(path.resolve() == output.resolve() for path in captures):
        raise ValueError("the catalog must be separate from the source captures")


def first_uses(path):
    with path.open(encoding="ascii", newline="") as stream:
        for line, row in enumerate(csv.reader(stream), 1):
            try:
                frame, stage, shader, modification = row
                if int(frame) < 0 or stage not in ("0", "1"):
                    raise ValueError
                yield int(stage), int(shader, 16), int(modification, 16)
            except ValueError as error:
                raise ValueError(f"{path}:{line}: invalid first-use record") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--first-use", type=Path, action="append", default=[],
                        help="Prioritize variants from shader_use[_mp].csv before other captures")
    parser.add_argument("--priority-capture", type=Path, action="append", default=[],
                        help="Order known shaders by first use in this capture without adding records")
    parser.add_argument("output", type=Path, help="shader_prewarm.bin in the game data directory")
    parser.add_argument("captures", nargs="+", type=Path, help="campaign pipelines.bin or Versus pipelines_mp.bin files from one mode")
    args = parser.parse_args()
    shaders = {}
    pipelines = set()
    try:
        validate_paths(args.output, args.captures + args.priority_capture + args.first_use)
        for path in args.captures:
            for key, record in read_shaders(path, pipelines):
                if shaders.setdefault(key, record) != record:
                    raise ValueError(f"{path}: conflicting microcode for {key}")
        if not shaders:
            raise ValueError("no shaders found")
        # Workers consume the catalog in order. Sorting by stage and hash
        # previously left pixel shaders behind every vertex shader.
        ordered = {}
        for path in args.first_use:
            keys = dict.fromkeys(first_uses(path))
            matches = keys.keys() & shaders.keys()
            if not matches:
                raise ValueError(f"{path}: no matching shader variants")
            for key in keys:
                if key in matches:
                    ordered.setdefault(key, shaders[key])
            print(f"{path}: matched {len(matches)}/{len(keys)} first-use variants")
        for path in args.priority_capture:
            for key, record in read_shaders(path, set()):
                if key in shaders and shaders[key] == record:
                    ordered.setdefault(key, record)
        ordered.update(shaders)
        # Replace the catalog only after all inputs have been validated.
        temporary = args.output.with_suffix(f".{os.getpid()}.tmp")
        try:
            with temporary.open("wb") as target:
                target.write(HEADER.pack(MAGIC, VERSION, PIPELINE_KEY_SIZE))
                for record in ordered.values():
                    target.write(b"S" + record)
                for record in sorted(pipelines):
                    target.write(b"P" + record)
            temporary.replace(args.output)
        finally:
            temporary.unlink(missing_ok=True)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(f"{len(shaders)} shader variants, {len(pipelines)} pipelines -> {args.output}")


if __name__ == "__main__":
    main()
