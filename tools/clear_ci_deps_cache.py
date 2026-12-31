#!/usr/bin/env python3
"""
Delete the cached dependency builds of GitHub Actions, so the next runs build them from scratch.
Needed after changing how a dependency is built, their cache keys only follow the versions.

Needs an authenticated gh.
"""

import argparse
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run(*command, capture=False):
    try:
        result = subprocess.run(command, cwd=ROOT, text=True, stdout=subprocess.PIPE if capture else None)
    except FileNotFoundError:
        sys.exit(f"{command[0]} not found")
    if result.returncode != 0:
        sys.exit(result.returncode)
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-R", "--repo", help="repository as owner/name (default: the one of the origin remote)")
    args = parser.parse_args()

    # gh can't pick one of several remotes by itself when it writes to a terminal
    repo = args.repo or run("git", "remote", "get-url", "origin", capture=True).strip()

    caches = json.loads(run("gh", "cache", "list", "-R", repo, "--key", "deps-", "--limit", "1000",
                            "--json", "id,key", capture=True))
    if not caches:
        print("no dependency caches")

    for cache in caches:
        print(f"deleting {cache['key']}", flush=True)
        run("gh", "cache", "delete", str(cache["id"]), "-R", repo)


if __name__ == "__main__":
    main()
