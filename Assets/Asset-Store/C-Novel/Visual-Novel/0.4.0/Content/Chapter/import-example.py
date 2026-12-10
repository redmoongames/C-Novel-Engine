"""Convert the sample source and retain edits keyed by the original address."""

import argparse
import json
from pathlib import Path
import re


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--edits", type=Path)
    args = parser.parse_args()
    source = json.loads(args.source.read_text(encoding="utf-8"))
    edits = json.loads(args.edits.read_text(encoding="utf-8")) if args.edits else {}
    lines = ["label start:"]
    seen = set()
    for entry in source:
        address = entry["address"]
        if not re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]*", address) or address in seen:
            parser.error(f"Invalid or duplicate source address: {address}")
        seen.add(address)
        text = json.dumps(edits.get(address, entry["text"]), ensure_ascii=False)
        lines.append(f"    {text} id import_{address}")
    if unused := sorted(edits.keys() - seen):
        parser.error(f"Unknown source addresses in edits: {', '.join(unused)}")
    args.output.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
