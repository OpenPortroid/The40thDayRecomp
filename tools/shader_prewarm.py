"""Build a local startup shader catalog from native renderer pipeline captures."""

import argparse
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="shader_prewarm.bin in the game data directory")
    parser.add_argument("captures", nargs="+", type=Path, help="pipelines.bin files from the same game mode")
    args = parser.parse_args()
    shaders = {}
    pipelines = set()
    try:
        for path in args.captures:
            if path.resolve() == args.output.resolve():
                raise ValueError("the catalog must be separate from the source captures")
            for key, record in read_shaders(path, pipelines):
                if shaders.setdefault(key, record) != record:
                    raise ValueError(f"{path}: conflicting microcode for {key}")
        if not shaders:
            raise ValueError("no shaders found")
        # Replace the catalog only after all inputs have been validated.
        temporary = args.output.with_suffix(f".{os.getpid()}.tmp")
        try:
            with temporary.open("wb") as target:
                target.write(HEADER.pack(MAGIC, VERSION, PIPELINE_KEY_SIZE))
                for key in sorted(shaders):
                    target.write(b"S" + shaders[key])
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
