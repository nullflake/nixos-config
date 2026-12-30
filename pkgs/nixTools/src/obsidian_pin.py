"""Update the Obsidian pin from the desktop release list and GitHub digests."""

import argparse
import base64
import json
import os
import re
import subprocess
import sys
from http.client import HTTPException
from pathlib import Path

from claude_pin import replace_pin
from upstream import MAX_JSON_BYTES, Upstream, open_metadata

PIN = Path("pkgs/obsidian/source.json")
REPOSITORY = "obsidianmd/obsidian-releases"
# GitHub releases can also be mobile only, so the desktop list decides the version.
RELEASES = f"https://raw.githubusercontent.com/{REPOSITORY}/master/desktop-releases.json"
HOSTS = {"raw.githubusercontent.com"}


def validate_version(version):
    if not isinstance(version, str) or not re.fullmatch(
        r"[0-9]+\.[0-9]+\.[0-9]+", version
    ):
        raise ValueError("expected an Obsidian version such as 1.16.2")
    return version


def latest_version():
    """Return the newest public desktop version, ignoring the beta channel."""
    try:
        with open_metadata(RELEASES, timeout=20, hosts=HOSTS) as response:
            data = response.read(MAX_JSON_BYTES + 1)
    except HTTPException as error:
        raise ValueError("failed to read Obsidian release metadata") from error
    if len(data) > MAX_JSON_BYTES:
        raise ValueError("Obsidian release metadata too large")
    return validate_version(json.loads(data)["latestVersion"])


def fetch_source(version):
    name = f"obsidian_{version}_amd64.deb"
    release = Upstream().release(REPOSITORY, f"v{version}")
    asset = next((item for item in release["assets"] if item["name"] == name), None)
    if asset is None:
        raise ValueError(f"Obsidian {version} has no {name}")
    checksum = re.fullmatch(r"sha256:([0-9a-fA-F]{64})", asset.get("digest") or "")
    if checksum is None:
        raise ValueError("missing or invalid Obsidian SHA-256 digest")
    expected = f"sha256-{base64.b64encode(bytes.fromhex(checksum[1])).decode()}"
    # The default store name matches fetchurl, so the build can reuse the download.
    # The URL must match the source URL in the package definition.
    subprocess.run(
        [
            "nix",
            "store",
            "prefetch-file",
            "--expected-hash",
            expected,
            f"https://github.com/{REPOSITORY}/releases/download/v{version}/{name}",
        ],
        check=True,
        timeout=600,
    )
    return {"version": version, "hash": expected}


def update_pin(path):
    original = path.read_bytes()
    current = validate_version(json.loads(original)["version"])
    version = latest_version()
    if current == version:
        print(f"Obsidian already pinned to {current}")
        return
    if tuple(map(int, version.split("."))) < tuple(map(int, current.split("."))):
        print(f"Keeping Obsidian {current}, ahead of latest release {version}")
        return
    replace_pin(path, original, fetch_source(version), "Obsidian")
    print(f"Obsidian pin updated from {current} to {version}")


def main():
    parser = argparse.ArgumentParser(prog="obsidian-pin", description=__doc__)
    parser.parse_args()
    if not os.environ.get("FLAKE"):
        parser.error("$FLAKE is unset")
    try:
        update_pin(Path(os.environ["FLAKE"]) / PIN)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print(f"Obsidian pin update failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
