#!/usr/bin/env python3
"""Bind trial-only ISO/repo transfers and successful boot receipts to one assembly.

The workflow downloads immutable artifact IDs with digest-mismatch:error. This
helper independently checks the extracted, allowlisted payload. It is not a
signer or a substitute for the existing signed-repo and guest boot checks.
"""
import argparse
import contextlib
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys

MANIFEST = "trial-manifest.json"
SCHEMA = 1
ROLES = ("desktop", "standard", "repo")
HEX = re.compile(r"[0-9a-f]{64}")
COMMIT = re.compile(r"[0-9a-f]{40}")
DECIMAL = re.compile(r"[1-9][0-9]*")
VERSION = re.compile(r"[0-9][A-Za-z0-9._-]*")
QPK = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*\.qpk")
META_LIMIT = 8 * 1024**2
INDEX_LIMIT = 32 * 1024**2


class Invalid(ValueError):
    pass


def require(ok, why):
    if not ok:
        raise Invalid(why)


def pattern(value, regex, label):
    require(isinstance(value, str) and regex.fullmatch(value) is not None, f"invalid {label}")
    return value


def digest(value):
    if isinstance(value, str) and value.startswith("sha256:"):
        value = value[7:]
    return pattern(value, HEX, "SHA256 digest")


def identity(args):
    return {"commit": pattern(args.commit, COMMIT, "commit"),
            "run_id": pattern(args.run, DECIMAL, "run ID"),
            "producer_attempt": pattern(args.attempt, DECIMAL, "producer attempt"),
            "version": pattern(args.version, VERSION, "distribution version")}


def image_names(version):
    return {"desktop": f"andesite-{version}-x86_64.iso",
            "standard": f"andesite-{version}-standard-x86_64.iso"}


def image_paths(version, profile):
    iso = "images/" + image_names(version)[profile]
    return {iso, iso + ".sha256"}


def valid_repo(path):
    if path in ("repo/andesite.db", "repo/andesite.db.sig"):
        return True
    return isinstance(path, str) and path.startswith("repo/") and QPK.fullmatch(path[5:]) is not None


def directory(path):
    # lstat, not is_dir: artifact-supplied links must not be followed.
    require(stat.S_ISDIR(path.lstat().st_mode), f"not a real directory: {path}")


def root_directory(raw):
    path = Path(raw)
    require(".." not in path.parts, "root path contains traversal")
    path = path.absolute()
    directory(path)
    return path


def stamp(st):
    return (st.st_dev, st.st_ino, st.st_mode, st.st_size, st.st_mtime_ns, st.st_ctime_ns)


@contextlib.contextmanager
def regular(path, limit=None):
    # Downloads are complete and private to this job. Reject symlinks, FIFOs,
    # devices and files changed during hashing; no arbitrary manifest paths.
    st = path.lstat()
    require(stat.S_ISREG(st.st_mode), f"not a regular file: {path}")
    require(st.st_size > 0 and (limit is None or st.st_size <= limit), f"invalid file size: {path}")
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as stream:
        require(stamp(os.fstat(stream.fileno())) == stamp(st), f"file changed: {path}")
        yield stream, st.st_size
        require(stamp(os.fstat(stream.fileno())) == stamp(st) == stamp(path.lstat()),
                f"file changed while reading: {path}")


def payload_file(root, name):
    # Only the fixed two-level paths created/validated by this script reach here.
    parent, basename = name.split("/", 1)
    require(parent in ("images", "repo") and "/" not in basename and basename not in ("", ".", ".."),
            "invalid payload path")
    directory(root / parent)
    return root / parent / basename


def file_info(root, name):
    with regular(payload_file(root, name)) as (stream, size):
        return {"size": size, "sha256": hashlib.file_digest(stream, "sha256").hexdigest()}


def read_small(path, limit=META_LIMIT):
    with regular(path, limit) as (stream, size):
        data = stream.read(limit + 1)
        require(len(data) == size, f"file changed while reading: {path}")
        return data


def unique_pairs(items):
    result = {}
    for key, value in items:
        require(key not in result, f"duplicate JSON key: {key}")
        result[key] = value
    return result


def parse_json(data):
    result = json.loads(data, object_pairs_hook=unique_pairs)
    require(isinstance(result, dict), "expected JSON object")
    return result


def write_json(path, obj):
    # No overwrite, including an existing symlink or stale prior receipt.
    data = (json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=True) + "\n").encode()
    with Path(path).open("xb") as f:
        f.write(data)


def manifest_paths(files, version):
    require(isinstance(files, dict), "invalid manifest files")
    paths = set(files)
    images = image_paths(version, "desktop") | image_paths(version, "standard")
    repo = paths - images
    require(images <= paths and {"repo/andesite.db", "repo/andesite.db.sig"} <= repo,
            "manifest missing required image or signed repository files")
    require(all(valid_repo(k) for k in repo) and any(QPK.fullmatch(k[5:]) for k in repo),
            "manifest contains invalid repository files or no packages")
    for name, record in files.items():
        require(isinstance(record, dict) and set(record) == {"size", "sha256"}, f"invalid file record: {name}")
        require(type(record["size"]) is int and record["size"] > 0, f"invalid size: {name}")
        pattern(record["sha256"], HEX, "file SHA256")
    return images, repo


def verify_sidecar(root, files, version, profile):
    name = image_names(version)[profile]
    image = "images/" + name
    expected = f"{files[image]['sha256']}  {name}\n".encode()
    require(read_small(payload_file(root, image + ".sha256"), 4096) == expected,
            f"ISO SHA256 sidecar does not match {name}")


def verify_index(root, files):
    # The assembly signs this exact index. Independently ensure its referenced
    # archive bytes agree with csize/sha256. The normal repository artifact
    # includes all *.qpk (including any unreferenced older archives); retain
    # those exact files too. Signature cryptography remains in the guest tests.
    text = read_small(payload_file(root, "repo/andesite.db"), INDEX_LIMIT).decode("utf-8")
    names, archives = set(), set()
    for block in text.split("\n\n"):
        fields = {}
        for line in block.splitlines():
            key, sep, value = line.partition(" = ")
            if sep:
                fields.setdefault(key, []).append(value)
        if "name" not in fields and "file" not in fields:
            continue
        require(all(len(fields.get(k, [])) == 1 for k in ("name", "file", "csize", "sha256")),
                "malformed package index record")
        name, archive, size, sha = (fields[k][0] for k in ("name", "file", "csize", "sha256"))
        require(name and name not in names and archive not in archives, "duplicate package index record")
        require(QPK.fullmatch(archive) is not None, "invalid indexed archive filename")
        pattern(size, DECIMAL, "indexed archive size")
        pattern(sha, HEX, "indexed archive digest")
        require(files.get("repo/" + archive) == {"size": int(size), "sha256": sha},
                f"indexed package missing or changed: {archive}")
        names.add(name)
        archives.add(archive)
    require(bool(archives), "empty package index")


def create(args):
    ident = identity(args)
    root = root_directory(args.root)
    directory(root / "images")
    directory(root / "repo")
    paths = image_paths(ident["version"], "desktop") | image_paths(ident["version"], "standard")
    require({"images/" + p.name for p in (root / "images").iterdir()} == paths,
            "image directory does not contain exactly the two ISOs and sidecars")
    paths |= {"repo/andesite.db", "repo/andesite.db.sig"}
    # Only these files are uploaded. Repo metadata such as .seed-built and
    # .cache.json stays on the assembly runner, not in the transfer artifact.
    for p in (root / "repo").iterdir():
        if p.name.endswith(".qpk"):
            require(QPK.fullmatch(p.name) is not None, "invalid package archive filename")
            paths.add("repo/" + p.name)
    files = {name: file_info(root, name) for name in sorted(paths)}
    manifest_paths(files, ident["version"])
    for profile in ("desktop", "standard"):
        verify_sidecar(root, files, ident["version"], profile)
    verify_index(root, files)
    require(Path(args.output).absolute() == root / MANIFEST, "manifest output must be at the build root")
    write_json(args.output, {"schema": SCHEMA, **ident, "files": files})


def exact_subset(root, expected):
    # A download root has only its role's payload and the manifest. Reject
    # hidden files, extra directories, symlinks and unintended path layouts.
    dirs = {p.split("/", 1)[0] for p in expected}
    require({p.name for p in root.iterdir()} == dirs | {MANIFEST}, "unexpected or missing artifact root entries")
    actual = set()
    for name in dirs:
        directory(root / name)
        for path in (root / name).iterdir():
            require(stat.S_ISREG(path.lstat().st_mode), f"not a regular payload file: {path}")
            actual.add(name + "/" + path.name)
    require(actual == expected, "unexpected or missing artifact payload files")


def verify(args):
    ident = identity(args)
    root = root_directory(args.root)
    require(Path(args.manifest).absolute() == root / MANIFEST, "manifest must be at the artifact root")
    data = read_small(root / MANIFEST)
    require(hashlib.sha256(data).hexdigest() == digest(args.manifest_sha256), "manifest SHA256 mismatch")
    manifest = parse_json(data)
    require(set(manifest) == {"schema", *ident, "files"} and type(manifest["schema"]) is int and manifest["schema"] == SCHEMA,
            "invalid manifest schema")
    require(all(manifest[k] == v for k, v in ident.items()), "assembly identity mismatch")
    files = manifest["files"]
    images, repo = manifest_paths(files, ident["version"])
    expected = images | repo if args.profile == "all" else repo if args.profile == "repo" else image_paths(ident["version"], args.profile)
    exact_subset(root, expected)
    for name in sorted(expected):
        require(file_info(root, name) == files[name], f"payload SHA256 or size mismatch: {name}")
    if args.profile in ("desktop", "standard", "all"):
        for profile in ("desktop", "standard") if args.profile == "all" else (args.profile,):
            verify_sidecar(root, files, ident["version"], profile)
    if args.profile in ("repo", "all"):
        verify_index(root, files)


def binding(args):
    expected = {"schema": SCHEMA, **identity(args), "manifest_sha256": digest(args.manifest_sha256), "artifacts": {}}
    for role in ROLES:
        expected["artifacts"][role] = {"id": pattern(getattr(args, role + "_id"), DECIMAL, "artifact ID"),
                                       "sha256": digest(getattr(args, role + "_digest"))}
    require(len({v["id"] for v in expected["artifacts"].values()}) == len(ROLES), "duplicate artifact IDs")
    return expected


def valid_attempt(value, producer, label):
    attempt = pattern(value, DECIMAL, label)
    require(int(attempt) >= int(producer), f"{label} precedes assembly")
    return attempt


def check_producer(args):
    # Empty artifact-ids would make the download action select all artifacts.
    # Check every ID/digest before invoking it, not only after extraction.
    expected = binding(args)
    if args.boot_attempt is not None:
        valid_attempt(args.boot_attempt, expected["producer_attempt"], "consumer attempt")


def receipt(args):
    expected = binding(args)
    attempt = valid_attempt(args.boot_attempt, expected["producer_attempt"], "boot attempt")
    write_json(args.output, {**expected, "profile": args.profile, "result": "success", "boot_attempt": attempt})


def validate_receipt(obj, profile, expected, verification_attempt):
    require(isinstance(obj, dict) and set(obj) == {*expected, "profile", "result", "boot_attempt"} and
            type(obj["schema"]) is int and all(obj[k] == v for k, v in expected.items()),
            f"{profile} receipt does not match the assembly")
    require(obj["profile"] == profile and obj["result"] == "success", f"invalid {profile} receipt result")
    attempt = valid_attempt(obj["boot_attempt"], expected["producer_attempt"], "boot attempt")
    require(int(attempt) <= int(verification_attempt), "boot receipt is from a later attempt")


def verify_receipts(args):
    expected = binding(args)
    attempt = valid_attempt(args.verification_attempt, expected["producer_attempt"], "verification attempt")
    receipts = {}
    for profile in ("desktop", "standard"):
        obj = parse_json(read_small(Path(getattr(args, profile + "_receipt"))))
        validate_receipt(obj, profile, expected, attempt)
        receipts[profile] = obj
    write_json(args.output, {**expected, "verification_attempt": attempt, "receipts": receipts})


def seal(args):
    # Called only after both canonical artifact uploads succeeded. A tiny marker
    # identifies those two immutable artifacts and their matching verification.
    # It does not make either upload atomic with the other.
    data = read_small(Path(args.verification))
    require(hashlib.sha256(data).hexdigest() == digest(args.verification_sha256),
            "verification SHA256 mismatch")
    obj = parse_json(data)
    require(set(obj) == {"schema", "commit", "run_id", "producer_attempt", "version",
                         "manifest_sha256", "artifacts", "verification_attempt", "receipts"},
            "invalid verification schema")
    require(isinstance(obj["artifacts"], dict) and set(obj["artifacts"]) == set(ROLES),
            "invalid verification artifacts")
    info = {"commit": obj["commit"], "run": obj["run_id"], "attempt": obj["producer_attempt"],
            "version": obj["version"], "manifest_sha256": obj["manifest_sha256"]}
    for role in ROLES:
        record = obj["artifacts"][role]
        require(isinstance(record, dict) and set(record) == {"id", "sha256"}, "invalid artifact record")
        info[role + "_id"] = record["id"]
        info[role + "_digest"] = record["sha256"]
    expected = binding(argparse.Namespace(**info))
    require(type(obj["schema"]) is int and all(obj[k] == v for k, v in expected.items()),
            "noncanonical verification binding")
    attempt = valid_attempt(obj["verification_attempt"], expected["producer_attempt"], "verification attempt")
    require(isinstance(obj["receipts"], dict) and set(obj["receipts"]) == {"desktop", "standard"},
            "verification must contain two distinct profiles")
    for profile in ("desktop", "standard"):
        validate_receipt(obj["receipts"][profile], profile, expected, attempt)
    final = {role: {"id": pattern(getattr(args, role + "_id"), DECIMAL, "artifact ID"),
                    "sha256": digest(getattr(args, role + "_digest"))} for role in ("images", "repo")}
    ids = [v["id"] for v in expected["artifacts"].values()] + [v["id"] for v in final.values()]
    require(len(set(ids)) == len(ids), "duplicate candidate or verified artifact IDs")
    write_json(args.output, {"schema": SCHEMA, "verification_sha256": hashlib.sha256(data).hexdigest(),
                             "verification": obj, "verified_artifacts": final})


def add_identity(parser):
    for opt in ("version", "commit", "run", "attempt"):
        parser.add_argument("--" + opt, required=True)


def add_binding(parser):
    add_identity(parser)
    parser.add_argument("--manifest-sha256", required=True)
    for role in ROLES:
        parser.add_argument(f"--{role}-id", required=True)
        parser.add_argument(f"--{role}-digest", required=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("create")
    add_identity(p)
    p.add_argument("--root", required=True)
    p.add_argument("--output", required=True)
    p.set_defaults(fn=create)
    p = sub.add_parser("verify")
    add_identity(p)
    p.add_argument("--root", required=True)
    p.add_argument("--manifest", required=True)
    p.add_argument("--manifest-sha256", required=True)
    p.add_argument("--profile", choices=(*ROLES, "all"), required=True)
    p.set_defaults(fn=verify)
    p = sub.add_parser("check-producer")
    add_binding(p)
    p.add_argument("--boot-attempt")
    p.set_defaults(fn=check_producer)
    p = sub.add_parser("receipt")
    add_binding(p)
    p.add_argument("--profile", choices=("desktop", "standard"), required=True)
    p.add_argument("--boot-attempt", required=True)
    p.add_argument("--output", required=True)
    p.set_defaults(fn=receipt)
    p = sub.add_parser("verify-receipts")
    add_binding(p)
    p.add_argument("--desktop-receipt", required=True)
    p.add_argument("--standard-receipt", required=True)
    p.add_argument("--verification-attempt", required=True)
    p.add_argument("--output", required=True)
    p.set_defaults(fn=verify_receipts)
    p = sub.add_parser("seal")
    p.add_argument("--verification", required=True)
    p.add_argument("--verification-sha256", required=True)
    for role in ("images", "repo"):
        p.add_argument(f"--{role}-id", required=True)
        p.add_argument(f"--{role}-digest", required=True)
    p.add_argument("--output", required=True)
    p.set_defaults(fn=seal)
    args = ap.parse_args()
    try:
        args.fn(args)
    except (OSError, ValueError, UnicodeError) as exc:
        print(f"trial handoff: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
