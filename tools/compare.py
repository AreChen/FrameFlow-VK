"""Compare ABBA marker logs. No DLL, GPU or Python packages required."""

import re
import sys
from pathlib import Path
from statistics import mean


def fields(line):
    return dict(re.findall(r"(\w+)=(\S+)", line))


def parse(block):
    lines = block.splitlines()
    config = fields(lines[1])
    timings = {s.split()[0]: fields(s) for s in lines if "_ms mean=" in s}
    images = [fields(s) for s in lines if s.startswith("output=")]
    if "ordered=1" not in lines or len(images) != int(config["factor"]) - 1:
        raise ValueError("Missing, unordered or invalid marker frames")
    if [int(i["output"]) for i in images] != list(range(len(images))):
        raise ValueError("Wrong pass sequence")
    variant = (config.pop("direct"), config.pop("reuse"))
    return (lines[0], lines[1].split()[0], config), variant, timings, [i["fnv1a64"] for i in images]


def compare(path):
    blocks = re.split(r"(?m)^device=", Path(path).read_text(encoding="utf-8"))[1:]
    if not blocks or len(blocks) % 4:
        raise ValueError("Expected groups of four marker runs")
    print(path)
    print("Size / factor    Submit ms     First ms     Total ms    Total P95 ms   Mean change")
    for pos in range(0, len(blocks), 4):
        runs = [parse(b) for b in blocks[pos:pos+4]]
        key, _, _, hashes = runs[0]
        if [r[1] for r in runs] != [("0", "0"), ("1", "1"), ("1", "1"), ("0", "0")]:
            raise ValueError("Expected direct/reuse = 00 11 11 00")
        if any(k != key or h != hashes for k, _, _, h in runs):
            raise ValueError(f"Configuration or output mismatch at group {pos // 4 + 1}")
        _, size, config = key
        pairs = []
        for name, field in [("submit_ms", "mean"), ("first_ms", "mean"),
                            ("total_ms", "mean"), ("total_ms", "p95")]:
            pairs.append([mean(float(runs[i][2][name][field]) for i in group)
                          for group in [(0, 3), (1, 2)]])
        base, optimized = pairs[2]
        change = 100 * (optimized / base - 1)
        print(f"{size:9} {config['factor']}x  " +
              "  ".join(f"{a:5.3f}/{b:5.3f}" for a, b in pairs) + f"   {change:+.1f}%")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Pass one or more marker log paths")
    for arg in sys.argv[1:]:
        compare(arg)
