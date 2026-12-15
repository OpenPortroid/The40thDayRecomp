"""Build the Extraction private-match menu override from the original MP package."""
import argparse
from pathlib import Path


def extraction_menu(original):
    # Both mode arrows enter the Survivor branch. It caps the maximum at four
    # and writes Option3 (minimum) only if the previous maximum exceeded four.
    # Initialize Option3 to one whenever Survivor is selected.
    data = bytearray(original)
    for stringify in (False, True):
        assignment = bytes.fromhex("960400040208084e96020008094e96020008024e96070008030704000000")
        assignment += bytes.fromhex("4b4f" if stringify else "4f")
        branch = bytes.fromhex("960500070400000067129d0200") + len(assignment).to_bytes(2, "little")
        pattern = branch + assignment
        if data.count(pattern) != 1:
            raise ValueError("Unrecognized Survivor mode-selection action")
        start = data.index(pattern)
        data[start + len(branch) - 2:start + len(branch)] = bytes(2)
        data[start + len(branch) + assignment.index(bytes.fromhex("08030704")) + 3] = 1
    return data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    patched = extraction_menu(args.original.read_bytes())
    with args.output.open("xb") as output:
        output.write(patched)
