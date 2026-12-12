#!/usr/bin/env python3
"""
Downloads a file pinned in deps.lock: tries the URLs in order and keeps the first download that has the expected
SHA-256. The file only appears at OUTPUT once it matched, so the cache never holds a broken or unexpected download.
"""

import argparse
import hashlib
import os
import re
import subprocess
import sys


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--curl", default="curl", help="curl program")
    parser.add_argument("name", help="deps.lock entry, for messages")
    parser.add_argument("output")
    parser.add_argument("sha256")
    parser.add_argument("urls", nargs="*")
    args = parser.parse_args()

    if not re.fullmatch(r"[0-9a-f]{64}", args.sha256):
        sys.exit(f"deps.lock: {args.name}_SHA256 is not a SHA-256 hash: '{args.sha256}'")
    if not args.urls:
        sys.exit(f"deps.lock: {args.name}_URL is empty")

    part = args.output + ".part"
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    for url in args.urls:
        curl = [args.curl, "-fsSL", "--retry", "3", "--retry-delay", "5", "--retry-all-errors"]
        curl += ["--connect-timeout", "30", "--max-time", "300", "-o", part, url]
        if subprocess.run(curl).returncode != 0:
            print(f"{args.name}: downloading {url} failed", file=sys.stderr)
            continue
        actual = sha256(part)
        if actual == args.sha256:
            os.replace(part, args.output)
            return
        print(f"{args.name}: {url} has SHA-256 {actual}, deps.lock expects {args.sha256}", file=sys.stderr)
    if os.path.exists(part):
        os.remove(part)
    sys.exit(f"{args.name}: no URL provided the file pinned in deps.lock")


if __name__ == "__main__":
    main()
