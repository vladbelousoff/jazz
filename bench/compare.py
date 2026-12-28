#!/usr/bin/env python3
"""Compares two builds of jazz: compare.py [-n RUNS] BASELINE JAZZ [NAME...]"""

import argparse
import math
import pathlib
import resource
import subprocess
import sys


def run(jazz, script):
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    result = subprocess.run([jazz, script], capture_output=True, check=True)
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    seconds = (after.ru_utime - before.ru_utime
               + after.ru_stime - before.ru_stime)
    return seconds, result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline")
    parser.add_argument("jazz")
    parser.add_argument("names", nargs="*", metavar="NAME")
    parser.add_argument("-n", type=int, default=5, metavar="RUNS")
    args = parser.parse_args()

    scripts = sorted(pathlib.Path(__file__).parent.glob("*.jz"))
    if args.names:
        scripts = [s for s in scripts if s.stem in args.names]

    ratios = []
    print(f"{'':10}{'before':>10}{'after':>10}{'speedup':>10}")
    for script in scripts:
        # Taking turns, so that a slow moment of the computer hits both
        old, new = [], []
        for _ in range(args.n):
            old.append(run(args.baseline, script))
            new.append(run(args.jazz, script))
        if len({output for _, output in old + new}) != 1:
            sys.exit(f"{script.stem}: the outputs are different")

        before = min(seconds for seconds, _ in old)
        after = min(seconds for seconds, _ in new)
        ratios.append(before / after)
        print(f"{script.stem:10}{before * 1000:7.1f} ms{after * 1000:7.1f} ms"
              f"{ratios[-1]:9.2f}x")

    mean = math.exp(sum(map(math.log, ratios)) / len(ratios))
    print(f"{'mean':30}{mean:9.2f}x")


if __name__ == "__main__":
    main()
