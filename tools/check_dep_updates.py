#!/usr/bin/env python3
"""
Check the dependency versions pinned in deps.lock for upstream updates, and update them.

Every version (X_VERSION) is checked against the upstream of the URLs that use it:
  - GitHub tag/release URLs: newest stable tag matching the URL's tag pattern
    (tags whose GitHub release is marked as a prerelease are skipped)
  - GitHub commit URLs: commits behind the default branch, plus the newest release tag
  - any other URL whose file name holds the version: the parent directory's listing
Alternative URLs for the same version (mirrors/fallbacks) are tried in order.

--update NAME moves NAME_VERSION to the latest upstream version (NAME=VERSION to a given one) and records the new
hashes of all files that use it. Without names it moves every version that has an update. An entry without a version
(only NAME_URL) gets its hash recorded again. deps.lock is only written once every download succeeded.

Uses `gh auth token` or $GITHUB_TOKEN for the GitHub API if available (unauthenticated requests are rate limited to 60/hour).
"""

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import subprocess
import sys
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOCK = os.path.join(ROOT, "deps.lock")
HTTP_TIMEOUT = 20
USER_AGENT = "neomod-check-dep-updates"
PRERELEASE_WORDS = {"pre", "prerelease", "preview", "rc", "alpha", "beta", "dev", "snapshot", "test", "nightly"}
GITHUB_RE = re.compile(
    r"^https://github\.com/(?P<repo>[^/]+/[^/]+)/"
    r"(?:archive/(?P<tags>refs/tags/)?(?P<ref>.+?)\.(?:tar\.gz|tar\.xz|tar\.bz2|zip)$|releases/download/(?P<tag>[^/]+)/)"
)
REF_RE = re.compile(r"\$\((\w+)\)")
SUBST_RE = re.compile(r"\$\(subst ([^,]*),([^,]*),([^()]*)\)")


class CheckError(Exception):
    pass


def version_core(value):
    """Pattern for version cores written like the one in `value`: dates (2026-12-03) also separate with dashes."""
    return r"(\d+(?:[-._]\d+)*)" if re.search(r"\d-\d", value) else r"(\d+(?:[._]\d+)*)"


def version_key(core):
    parts = [int(p) for p in re.split(r"[-._]", core)]
    while len(parts) > 1 and parts[-1] == 0:
        parts.pop()
    return tuple(parts)


def same_style(core, like):
    """`core` with the separators of the version core `like` (tags may write 8.24.0 as 8_24_0)."""
    sep = re.search(r"[-._]", like)
    return re.sub(r"[-._]", sep.group(), core) if sep else core


def is_commit(value):
    return re.fullmatch(r"(?=.*[a-f])[0-9a-f]{7,40}", value) is not None


### deps.lock


def parse_lock(path):
    """Returns {name: (raw value, line)} for the `NAME := value` lines."""
    defs = {}
    with open(path, encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            m = re.match(r"(\w+) *:= *(.*)$", line.rstrip("\n"))
            if m:
                defs[m.group(1)] = (m.group(2), lineno)
    return defs


def expand(raw, defs, overrides):
    """A raw value the way make expands it, with `overrides` ({name: value}) replacing the values of those names."""

    def ref(m):
        name = m.group(1)
        if name in overrides:
            return overrides[name]
        if name not in defs:
            sys.exit(f"deps.lock: $({name}) is not defined")
        return expand(defs[name][0], defs, overrides)

    value = REF_RE.sub(ref, raw)
    return SUBST_RE.sub(lambda m: m.group(3).replace(m.group(1), m.group(2)), value)


def discover(defs):
    """Returns {version name: dep dict}, each with the current version and the URL templates that use it, in file order."""
    deps = {}
    for name, (raw, _) in defs.items():
        versions = [r for r in REF_RE.findall(raw) if r.endswith("_VERSION")]
        if not name.endswith("_URL") or not versions:
            continue
        vname = versions[0]
        dep = deps.setdefault(
            vname,
            {
                "name": vname.removesuffix("_VERSION"),
                "value": expand(defs[vname][0], defs, {}),
                "loc": f"deps.lock:{defs[vname][1]}",
                "templates": [],
            },
        )
        for template in expand(raw, defs, {vname: "{V}"}).split():
            if template not in dep["templates"]:
                dep["templates"].append(template)
    return deps


### upstream queries


def http_get(url, headers=None):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, **(headers or {})})
    try:
        with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT) as resp:
            return resp.read().decode("utf-8", "replace")
    except (urllib.error.URLError, TimeoutError, OSError) as e:
        if isinstance(e, urllib.error.HTTPError) and e.code == 404:
            return None
        raise CheckError(f"{url}: {e}")


def github_token():
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if token:
        return token
    try:
        return subprocess.run(["gh", "auth", "token"], capture_output=True, text=True, timeout=10).stdout.strip() or None
    except (OSError, subprocess.TimeoutExpired):
        return None


GITHUB_TOKEN = None


def github_api(path):
    headers = {"Accept": "application/vnd.github+json"}
    if GITHUB_TOKEN:
        headers["Authorization"] = f"Bearer {GITHUB_TOKEN}"
    body = http_get(f"https://api.github.com/{path}", headers)
    return json.loads(body) if body is not None else None


def github_refs(repo):
    """Returns (default branch, {branch: sha}, {tag: sha}) via git ls-remote, which isn't rate limited."""
    try:
        proc = subprocess.run(
            ["git", "ls-remote", "--symref", f"https://github.com/{repo}.git", "HEAD", "refs/heads/*", "refs/tags/*"],
            capture_output=True,
            text=True,
            timeout=60,
            env={**os.environ, "GIT_TERMINAL_PROMPT": "0"},
        )
    except subprocess.TimeoutExpired:
        raise CheckError(f"git ls-remote {repo}: timed out")
    if proc.returncode != 0:
        raise CheckError(f"git ls-remote {repo}: {proc.stderr.strip()}")
    branch = None
    heads = {}
    tags = {}
    for line in proc.stdout.splitlines():
        lhs, _, ref = line.partition("\t")
        if lhs.startswith("ref: ") and ref == "HEAD":
            branch = lhs[len("ref: refs/heads/") :]
        elif ref.startswith("refs/heads/"):
            heads[ref[len("refs/heads/") :]] = lhs
        elif ref.startswith("refs/tags/") and not ref.endswith("^{}"):
            tags[ref[len("refs/tags/") :]] = lhs
    return branch, heads, tags


def github_stable_release(repo, tags_desc):
    """First of the given tags whose GitHub release (if it has one) isn't a prerelease. Returns (tag, date)."""
    for tag in tags_desc[:5]:
        rel = github_api(f"repos/{repo}/releases/tags/{tag}")
        if rel is None:
            return tag, None
        if not rel.get("prerelease"):
            return tag, (rel.get("published_at") or "")[:10] or None
    return None, None


def split_template(segment, value):
    """Splits a URL segment around {V} into (prefix, suffix, core), moving the value's leading non-digits into the prefix."""
    prefix, _, suffix = segment.partition("{V}")
    m = re.fullmatch(r"(\D*)" + version_core(value), value)
    if not m:
        return None
    return prefix + m.group(1), suffix, m.group(2)


def check_github_versioned(repo, segment, value):
    split = split_template(segment, value)
    if not split:
        raise CheckError(f"unrecognized version format '{value}'")
    prefix, suffix, core = split
    rx = re.compile(re.escape(prefix) + version_core(value) + re.escape(suffix))
    _, _, tags = github_refs(repo)
    versions = {}
    for tag in tags:
        m = rx.fullmatch(tag)
        if m:
            versions.setdefault(version_key(m.group(1)), (tag, m.group(1)))
    cur = version_key(core)
    if cur not in versions:
        return None
    newer = dict(versions[k] for k in sorted(versions, reverse=True) if k > cur)
    if not newer:
        return {"status": "ok", "latest": value, "new": value}
    tag, date = github_stable_release(repo, list(newer))
    if not tag:
        return {"status": "ok", "latest": value, "new": value, "note": f"only prereleases newer ({next(iter(newer))})"}
    new = value[: len(value) - len(core)] + same_style(newer[tag], core)
    return {"status": "update", "latest": new, "new": new, "note": f"released {date}" if date else ""}


def check_github_commit(repo, value):
    branch, heads, tags = github_refs(repo)
    notes = []
    status = "ok"
    latest = branch
    new = value
    if not any(sha.startswith(value) for sha in heads.values()):
        # compare against the default branch, unless only another branch contains the pin
        cmp = None
        for name in [branch] + [b for b in heads if b != branch][:20]:
            c = github_api(f"repos/{repo}/compare/{value}...{heads[name]}")
            if c is None:  # unknown commit or no common history
                continue
            if cmp is None or (c["behind_by"] == 0 and (cmp[1]["behind_by"] > 0 or c["ahead_by"] < cmp[1]["ahead_by"])):
                cmp = (name, c)
            if cmp[1]["behind_by"] == 0 and cmp[0] == branch:
                break
        if cmp is None:
            raise CheckError(f"pinned commit {value[:12]} not found")
        branch, cmp = cmp
        pinned_date = cmp["base_commit"]["commit"]["committer"]["date"][:10]
        status = "update"
        latest = f"{branch} {heads[branch][:12]}"
        new = heads[branch][: len(value)]
        notes.append(f"{cmp['ahead_by']} commits behind {branch} (pinned commit from {pinned_date})")
        if cmp["behind_by"]:
            notes.append(f"pin has {cmp['behind_by']} commits not on {branch}")

    candidates = []
    for tag in tags:
        m = re.fullmatch(r"(\D*)(\d+(?:[._]\d+)+)", tag)
        if m and not PRERELEASE_WORDS & set(re.split(r"[-_.]", m.group(1).lower())):
            candidates.append((version_key(m.group(2)), tag))
    tag, date = github_stable_release(repo, [t for _, t in sorted(candidates, reverse=True)])
    if tag:
        cmp = github_api(f"repos/{repo}/compare/{tags[tag]}...{value}")
        contained = cmp is not None and cmp["status"] in ("ahead", "identical")
        notes.append(f"latest release {tag}" + (f" ({date})" if date else "") + ("" if contained else ", not in pinned commit"))
    return {"status": status, "latest": latest, "new": new, "note": "; ".join(notes)}


def check_listing(template, value):
    directory, _, filename = template.rpartition("/")
    split = "{V}" not in directory and split_template(filename, value)
    if not split:
        raise CheckError("unsupported URL (the version has to be in the file name only)")
    prefix, suffix, core = split
    body = http_get(directory + "/")
    if body is None:
        raise CheckError(f"{directory}/: not found")
    # an index page that redirects to the actual list
    m = re.search(r"<meta http-equiv=\"refresh\" content=\"\d+;\s*url=([^\"]+)\"", body, re.I)
    if m:
        body = http_get(m.group(1)) or ""
    rx = re.compile(r"(?<![\w.-])" + re.escape(prefix) + version_core(value) + re.escape(suffix) + r"(?![\w.-])")
    versions = {version_key(m.group(1)): m.group(1) for m in rx.finditer(body)}
    cur = version_key(core)
    if cur not in versions:
        return None
    best = max(versions)
    if best > cur:
        new = value[: len(value) - len(core)] + same_style(versions[best], core)
        return {"status": "update", "latest": new, "new": new}
    return {"status": "ok", "latest": value, "new": value}


def check_template(template, value):
    """Result dict, None if upstream doesn't list the current version, or raises CheckError."""
    m = GITHUB_RE.match(template)
    if m:
        segment = m.group("tag") or m.group("ref")
        if segment == "{V}" and is_commit(value):
            return check_github_commit(m.group("repo"), value)
        if "{V}" in segment:
            return check_github_versioned(m.group("repo"), segment, value)
    if is_commit(value):
        raise CheckError("commit pins are only supported for GitHub")
    return check_listing(template, value)


def source_name(template):
    m = GITHUB_RE.match(template)
    return f"github.com/{m.group('repo')}" if m else template.rpartition("/")[0].split("://", 1)[-1]


def check_dep(dep):
    """Checks every source of the dependency (a stale mirror must not hide an update) and reports the newest."""
    errors = []
    found = []
    for template in dep["templates"]:
        try:
            result = check_template(template, dep["value"])
        except CheckError as e:
            error = f"{source_name(template)}: {e}"
        else:
            if result:
                found.append({**dep, "source": source_name(template), **result})
                continue
            error = f"{source_name(template)}: current version not found upstream"
        if error not in errors:
            errors.append(error)
    if not found:
        return {**dep, "source": source_name(dep["templates"][0]), "status": "error", "latest": "?", "note": "; ".join(errors)}

    def rank(r):
        core = re.search(version_core(r["new"]) + "$", r["new"])
        return r["status"] == "update", version_key(core.group(1)) if core and not is_commit(r["new"]) else ()

    best = max(found, key=rank)
    behind = [f"{r['source']} only has {r['latest']}" for r in found if rank(r) < rank(best)]
    return {**best, "note": "; ".join(filter(None, [best.get("note"), *behind]))}


### updating


def download_sha256(urls):
    """SHA-256 of the file behind the URLs. Every mirror that can be downloaded has to serve the same file."""
    digest = None
    for url in urls:
        h = hashlib.sha256()
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT) as resp:
                while chunk := resp.read(1 << 20):
                    h.update(chunk)
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            print(f"warning: {url}: {e}", file=sys.stderr)
            continue
        if digest and h.hexdigest() != digest[1]:
            raise CheckError(f"{url} serves a different file than {digest[0]}")
        digest = digest or (url, h.hexdigest())
    if not digest:
        raise CheckError("no URL could be downloaded")
    return digest[1]


def update(defs, requests):
    """Applies {name: new version, or None to keep it} to deps.lock and records the hashes of the files that use them."""
    versions = {}
    entries = set()
    for name, version in requests.items():
        if f"{name}_VERSION" in defs:
            versions[f"{name}_VERSION"] = version or expand(defs[f"{name}_VERSION"][0], defs, {})
        elif f"{name}_URL" in defs:
            entries.add(name)
        else:
            sys.exit(f"deps.lock has neither {name}_VERSION nor {name}_URL")
    for name, (raw, _) in defs.items():
        if name.endswith("_URL") and versions.keys() & set(REF_RE.findall(raw)):
            entries.add(name.removesuffix("_URL"))

    def job(entry):
        try:
            return entry, download_sha256(expand(defs[f"{entry}_URL"][0], defs, versions).split()), None
        except CheckError as e:
            return entry, None, str(e)

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        results = sorted(pool.map(job, entries))
    failed = [f"{entry}: {error}" for entry, _, error in results if error]
    if failed:
        sys.exit("deps.lock left unchanged, downloads failed:\n  " + "\n  ".join(failed))

    changes = {**versions, **{f"{entry}_SHA256": digest for entry, digest, _ in results}}
    with open(LOCK, encoding="utf-8") as f:
        lines = f.readlines()
    out = []
    for line in lines:
        m = re.match(r"(\w+) *:=", line)
        name = m and m.group(1)
        out.append(f"{name} := {changes[name]}\n" if name in changes else line)
        # a new entry may come without its hash line
        entry = name and name.removesuffix("_URL")
        if name and name.endswith("_URL") and f"{entry}_SHA256" in changes and f"{entry}_SHA256" not in defs:
            out.append(f"{entry}_SHA256 := {changes[entry + '_SHA256']}\n")
    with open(LOCK, "w", encoding="utf-8", newline="\n") as f:
        f.writelines(out)

    for name, value in changes.items():
        old = expand(defs[name][0], defs, {}) if name in defs else ""
        print(f"{name}: " + (f"{old} -> {value}" if old != value else "unchanged"))


### output


def print_report(results):
    def short(v):
        return v[:12] if is_commit(v) else v

    rows = [(r["name"], r["loc"], short(r["value"]), r["latest"], r["status"]) for r in results]
    widths = [max(len(row[i]) for row in rows) for i in range(4)]
    for row, r in zip(rows, results):
        print("  ".join(c.ljust(w) for c, w in zip(row, widths)) + "  " + row[4])
        note = ", ".join(filter(None, [r["status"] == "update" and r["source"], r.get("note")]))
        if note:
            print(" " * 4 + note)

    outdated = sum(r["status"] == "update" for r in results)
    failed = sum(r["status"] == "error" for r in results)
    print(f"\n{outdated} of {len(results)} dependencies have updates" + (f", {failed} could not be checked" if failed else ""))


def main():
    global GITHUB_TOKEN
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--update", nargs="*", metavar="NAME[=VERSION]", help="update versions and hashes in deps.lock")
    args = parser.parse_args()

    defs = parse_lock(LOCK)
    deps = discover(defs)

    # names to update with their new version, None until the check finds the latest one
    requests = {}
    for arg in args.update or []:
        name, eq, version = arg.partition("=")
        requests[name] = version if eq else None
    to_check = [d for d in deps.values() if not args.update or (d["name"] in requests and requests[d["name"]] is None)]

    results = []
    if to_check:
        GITHUB_TOKEN = github_token()
        if not GITHUB_TOKEN:
            print("note: no GitHub token (gh auth token / $GITHUB_TOKEN), API requests are rate limited\n", file=sys.stderr)
        with concurrent.futures.ThreadPoolExecutor(max_workers=16) as pool:
            order = ["update", "error", "ok"]
            results = sorted(pool.map(check_dep, to_check), key=lambda r: (order.index(r["status"]), r["name"].lower()))

    if not args.update:
        print_report(results)
        if args.update is None:
            return
        print()
    for r in results:
        if r["status"] == "update" or (args.update and r["status"] == "ok"):
            requests[r["name"]] = r["new"]
        elif args.update and r["status"] == "error":
            sys.exit(f"{r['name']}: {r['note']}")
    if not requests:
        print("nothing to update")
        return
    update(defs, requests)


if __name__ == "__main__":
    main()
