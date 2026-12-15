#!/usr/bin/env python3
"""Two builds that update tools/deflate_cache.txt at the same time keep each other's streams (optimal_deflate.py's
cache_lock and atomic rename). Four processes, each one generator namespace, update a scratch copy of the cache
in update mode 10 times at once; afterwards the cache holds every namespace's streams and the line it started
with, and no reader saw a cache without that line. Stdlib only; never touches the tracked cache.

  test_deflate_cache_writers.py
"""
import os
import pathlib
import subprocess
import sys
import tempfile

TOOLS = pathlib.Path(__file__).resolve().parent
WRITERS = 4
ROUNDS = 10
KEEP = "keep 00 eJwDAAAAAAE="  # a line of a namespace no writer owns

WRITER = r'''
import pathlib, sys, zlib
sys.path.insert(0, sys.argv[1])
import optimal_deflate
optimal_deflate.CACHE_PATH = pathlib.Path(sys.argv[2])
namespace = sys.argv[3]
for round in range(int(sys.argv[4])):
    cache = optimal_deflate.DeflateCache(namespace)
    if ("keep", "00") not in cache.entries:
        sys.exit("a reader saw the cache without the line it started with")
    for item in range(3):
        cache.stream(f"{namespace} {item}".encode(), lambda data: zlib.compress(data, 9), exact=True)
    cache.save()
'''


def main():
    with tempfile.TemporaryDirectory() as directory:
        cache = pathlib.Path(directory) / "deflate_cache.txt"
        cache.write_text(KEEP + "\n", encoding="ascii", newline="\n")
        environment = dict(os.environ, MAICORD_UPDATE_DEFLATE_CACHE="1")
        environment.pop("MAICORD_REQUIRE_DEFLATE_CACHE", None)
        writers = [subprocess.Popen([sys.executable, "-B", "-c", WRITER, str(TOOLS), str(cache), f"writer{index}",
                                     str(ROUNDS)], env=environment) for index in range(WRITERS)]
        failed = [writer.wait() for writer in writers]
        lines = cache.read_text(encoding="ascii").splitlines()
        namespaces = {}
        for line in lines:
            namespace = line.split(" ")[0]
            namespaces[namespace] = namespaces.get(namespace, 0) + 1
        expected = {"keep": 1, **{f"writer{index}": 3 for index in range(WRITERS)}}
        leftovers = [path.name for path in cache.parent.iterdir() if path.name != cache.name]
        if any(failed) or namespaces != expected or leftovers:
            print(f"FAIL: writers {failed}, streams per namespace {namespaces} (expected {expected}), "
                  f"files left {leftovers}")
            return 1
        print(f"PASS: {WRITERS} concurrent writers x {ROUNDS} updates kept all {len(lines)} lines")
        return 0


if __name__ == "__main__":
    sys.exit(main())
