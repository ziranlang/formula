#!/usr/bin/env python3
"""Builds the engine with the system compiler and calculates every case file.

Address and undefined-behaviour checks are on. Pass file names to run only those.
"""
import concurrent.futures
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
BUILD = ROOT / "build" / "tests"
SOURCES = [
    ROOT / name
    for name in "value.c typed.c parse.c evaluate.c format.c rewrite.c".split()
] + sorted((ROOT / "functions").glob("*.c"))
FLAGS = (
    "-std=c99 -g -O1 -Wall -Wextra -Wno-unused-function"
    " -fsanitize=address,undefined,float-cast-overflow"
    " -fno-sanitize-recover=undefined,float-cast-overflow"
).split()


def build(program: pathlib.Path) -> pathlib.Path:
    """Compiles what changed, four files at a time."""
    BUILD.mkdir(parents=True, exist_ok=True)
    compiler = os.environ.get("CC", "cc")
    headers = list(ROOT.glob("*.h")) + list((ROOT / "functions").glob("*.h"))
    headers.append(ROOT.parent / "text" / "regex.h")
    headers.append(pathlib.Path(__file__))
    newest = max(header.stat().st_mtime for header in headers)

    def compile_one(source: pathlib.Path) -> str:
        output = BUILD / (source.stem + "-" + source.parent.name + ".o")
        changed = max(newest, source.stat().st_mtime)
        if not output.exists() or output.stat().st_mtime < changed:
            subprocess.run(
                [compiler, *FLAGS, "-c", str(source), "-o", str(output)], check=True
            )
        return str(output)

    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, SOURCES + [program]))
    result = BUILD / program.stem
    subprocess.run([compiler, *FLAGS, *objects, "-lm", "-o", str(result)], check=True)
    return result


def main() -> int:
    engine = build(HERE / "engine.c")
    names = sys.argv[1:] or sorted(str(path) for path in (HERE / "cases").glob("*.txt"))
    results = [subprocess.run([str(engine), name]).returncode for name in names]
    return max(results)


if __name__ == "__main__":
    raise SystemExit(main())
