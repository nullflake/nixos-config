"""Update the Claude Code pin from Anthropic's native Linux release manifest."""

import argparse
import base64
import fcntl
import json
import os
import re
import subprocess
import sys
from http.client import HTTPException
from pathlib import Path
from tempfile import NamedTemporaryFile

from upstream import MAX_JSON_BYTES, open_metadata

PIN = Path("pkgs/claude/source.json")
RELEASES = "https://downloads.claude.ai/claude-code-releases"
HOSTS = {"downloads.claude.ai", "storage.googleapis.com"}


def read_release(path):
    try:
        with open_metadata(f"{RELEASES}/{path}", timeout=20, hosts=HOSTS) as response:
            data = response.read(MAX_JSON_BYTES + 1)
    except HTTPException as error:
        raise ValueError("failed to read Claude Code release metadata") from error
    if len(data) > MAX_JSON_BYTES:
        raise ValueError("Claude Code release metadata too large")
    return data


def validate_version(version):
    if not isinstance(version, str) or not re.fullmatch(
        r"[0-9]+\.[0-9]+\.[0-9]+", version
    ):
        raise ValueError("expected a Claude Code version such as 2.1.355")
    return version


def latest_version():
    return validate_version(read_release("latest").decode().strip())


def fetch_source(version):
    manifest = json.loads(read_release(f"{version}/manifest.json"))
    entry = manifest["platforms"]["linux-x64"]
    if manifest["version"] != version or entry["binary"] != "claude":
        raise ValueError("unexpected Claude Code manifest version or binary")
    checksum = entry["checksum"]
    if not re.fullmatch(r"[0-9a-fA-F]{64}", checksum):
        raise ValueError("invalid Claude Code SHA-256 checksum")
    digest = base64.b64encode(bytes.fromhex(checksum)).decode()
    expected = f"sha256-{digest}"
    # Use the same store name as fetchurl so the build can reuse the download.
    subprocess.run(
        [
            "nix",
            "store",
            "prefetch-file",
            "--name",
            "claude",
            "--expected-hash",
            expected,
            f"{RELEASES}/{version}/linux-x64/claude",
        ],
        check=True,
        timeout=600,
    )
    return {"version": version, "hash": expected}


def replace_pin(path, original, source, label):
    """Write a pin atomically unless it changed since original was read."""
    with NamedTemporaryFile(dir=path.parent, mode="w", delete_on_close=False) as temp:
        json.dump(source, temp, indent=2)
        temp.write("\n")
        temp.close()
        # A second updater may have finished while the binary was downloading.
        with path.open("rb") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if path.read_bytes() != original:
                raise ValueError(f"{label} pin changed during download; retry")
            os.chmod(temp.name, path.stat().st_mode)
            os.replace(temp.name, path)


def update_pin(path, version):
    original = path.read_bytes()
    current = validate_version(json.loads(original)["version"])
    if version is None:
        version = latest_version()
        if tuple(map(int, version.split("."))) < tuple(map(int, current.split("."))):
            print(f"Keeping {current}, ahead of latest release {version}")
            return
    else:
        validate_version(version)
    if current == version:
        print(f"Claude Code already pinned to {current}")
        return

    replace_pin(path, original, fetch_source(version), "Claude Code")
    print(f"Claude Code pin updated from {current} to {version}")


def main():
    parser = argparse.ArgumentParser(prog="claude-pin", description=__doc__)
    parser.add_argument("version", nargs="?", help="release version (default: latest)")
    args = parser.parse_args()
    if not os.environ.get("FLAKE"):
        parser.error("$FLAKE is unset")
    try:
        update_pin(Path(os.environ["FLAKE"]) / PIN, args.version)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print(f"Claude Code pin update failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
