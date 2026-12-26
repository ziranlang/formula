"""Join the compiled registry to a newline-delimited inventory and synthetic cases.

Run after tests/run.py. Case references show occurrences, not pass results.
"""
import pathlib
import re
import subprocess
import sys
from collections import defaultdict, Counter

HERE = pathlib.Path(__file__).resolve().parent


def main(inventory):
    names = set(pathlib.Path(inventory).read_text().split())
    rows = subprocess.check_output([HERE.parent / 'build/tests/engine', '--functions'], text=True)
    registry = dict(line.split('\t') for line in rows.splitlines())
    cases = defaultdict(set)
    for path in sorted((HERE / 'cases').glob('*.txt')):
        for line in path.read_text().splitlines():
            if line.startswith('#') or '=' not in line:
                continue
            # Exclude string literals and expected results.
            expr = re.sub(r'"(?:[^"]|"")*"', '', line.split('=', 1)[1].split('\t')[0])
            for name in re.findall(r'\b([A-Z_][A-Z_0-9.]*)\s*\(', expr.upper()):
                cases[name.removeprefix('_XLFN.').removeprefix('_XLWS.')].add(path.name)
    totals = Counter()
    print('name\tstate\tcase files')
    for name in sorted(names):
        state = registry.get(name, 'unknown')
        if name == "GETENV" and state == "implemented":
            state = "restricted"  # The document cannot read host variables.
        if name == "ATL_LAST" and state == "implemented":
            state = "host-dependent"  # Requires an explicitly supplied tag feed.
        totals[state] += 1
        print(name, state, ' '.join(sorted(cases[name])), sep='\t')
    print(len(names), dict(totals), file=sys.stderr)


if __name__ == '__main__':
    main(sys.argv[1])
