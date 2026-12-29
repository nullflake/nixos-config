"""Update the Proton Mail and Proton Pass pins from Proton's release metadata."""

import argparse
import base64
import json
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from http.client import HTTPException
from pathlib import Path

from claude_pin import replace_pin
from upstream import MAX_JSON_BYTES, open_metadata

HOSTS = {"proton.me"}


@dataclass(frozen=True)
class App:
    label: str
    pin: Path
    metadata: str
    # Must match the source URL in the package definition.
    url: str


APPS = {
    "proton-mail": App(
        "Proton Mail",
        Path("pkgs/protonMail/source.json"),
        "https://proton.me/download/mail/linux/version.json",
        "https://proton.me/download/mail/linux/{version}/ProtonMail-desktop-beta.deb",
    ),
    "proton-pass": App(
        "Proton Pass",
        Path("pkgs/protonPass/source.json"),
        "https://proton.me/download/PassDesktop/linux/x64/version.json",
        "https://proton.me/download/pass/linux/proton-pass_{version}_amd64.deb",
    ),
}


def validate_version(version):
    if not isinstance(version, str) or not re.fullmatch(
        r"[0-9]+\.[0-9]+\.[0-9]+", version
    ):
        raise ValueError("expected a Proton version such as 1.46.0")
    return version


def latest_release(app):
    """Return the newest stable release; Proton lists releases newest first."""
    try:
        with open_metadata(app.metadata, timeout=20, hosts=HOSTS) as response:
            data = response.read(MAX_JSON_BYTES + 1)
    except HTTPException as error:
        raise ValueError(f"failed to read {app.label} release metadata") from error
    if len(data) > MAX_JSON_BYTES:
        raise ValueError(f"{app.label} release metadata too large")
    for release in json.loads(data)["Releases"]:
        if release["CategoryName"] == "Stable":
            validate_version(release["Version"])
            return release
    raise ValueError(f"no stable {app.label} release found")


def latest_version(name):
    return latest_release(APPS[name])["Version"]


def fetch_source(app, release):
    version = release["Version"]
    url = app.url.format(version=version)
    checksum = next(
        (file["Sha512CheckSum"] for file in release["File"] if file["Url"] == url), None
    )
    if checksum is None:
        raise ValueError(f"{app.label} {version} does not list {url}")
    if not re.fullmatch(r"[0-9a-fA-F]{128}", checksum):
        raise ValueError(f"invalid {app.label} SHA-512 checksum")
    expected = f"sha512-{base64.b64encode(bytes.fromhex(checksum)).decode()}"
    # The default store name matches fetchurl, so the build can reuse the download.
    subprocess.run(
        [
            "nix",
            "store",
            "prefetch-file",
            "--hash-type",
            "sha512",
            "--expected-hash",
            expected,
            url,
        ],
        check=True,
        timeout=600,
    )
    return {"version": version, "hash": expected}


def update_pin(app, path):
    original = path.read_bytes()
    current = validate_version(json.loads(original)["version"])
    release = latest_release(app)
    version = release["Version"]
    if current == version:
        print(f"{app.label} already pinned to {current}")
        return
    if tuple(map(int, version.split("."))) < tuple(map(int, current.split("."))):
        print(f"Keeping {app.label} {current}, ahead of latest release {version}")
        return
    replace_pin(path, original, fetch_source(app, release), app.label)
    print(f"{app.label} pin updated from {current} to {version}")


def main():
    parser = argparse.ArgumentParser(prog="proton-pin", description=__doc__)
    parser.add_argument(
        "app", nargs="?", choices=APPS, help="update only this pin (default: both)"
    )
    args = parser.parse_args()
    if not os.environ.get("FLAKE"):
        parser.error("$FLAKE is unset")
    status = 0
    for name in [args.app] if args.app else APPS:
        app = APPS[name]
        try:
            update_pin(app, Path(os.environ["FLAKE"]) / app.pin)
        except (
            OSError,
            ValueError,
            KeyError,
            TypeError,
            subprocess.SubprocessError,
        ) as error:
            print(f"{app.label} pin update failed: {error}", file=sys.stderr)
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
