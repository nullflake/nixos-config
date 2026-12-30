"""Check direct flake inputs and independent pins without changing them."""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import textwrap
import urllib.parse
from dataclasses import dataclass
from datetime import UTC, datetime
from functools import partial
from pathlib import Path

import claude_pin
import obsidian_pin
import proton_pin
from upstream import Upstream, release_revision, same_revision

HELIUM_REPOSITORY = "imputnet/helium-linux"
PINS = ("helium", "claude", "obsidian", *proton_pin.APPS)


@dataclass
class Result:
    name: str
    status: str
    detail: str
    compact: str | None = None
    # Repository, locked revision, latest revision and missing commit count.
    history: tuple[str, str, str, int] | None = None


def discover_inputs(lock):
    """Discover root inputs only, checking shared follows targets once."""
    nodes = lock["nodes"]
    root = lock["root"]

    def resolve(reference, following=()):
        if isinstance(reference, str):
            return reference
        path = tuple(reference)
        if path in following:
            raise ValueError("cyclic input follows path")
        key = root
        for part in path:
            key = resolve(nodes[key]["inputs"][part], (*following, path))
        return key

    inputs = nodes[root].get("inputs", {})
    # Prefer concrete input names over follows aliases of the same node.
    entries = sorted(inputs.items(), key=lambda item: not isinstance(item[1], str))
    seen = {root}
    for name, reference in entries:
        key = resolve(reference)
        if key in seen:
            continue
        seen.add(key)
        yield name, nodes[key]


def github_repository(source):
    if source.get("type") == "github":
        if source.get("host", "github.com") != "github.com":
            return None
        return f"{source['owner']}/{source['repo']}"
    if source.get("type") == "git":
        url = urllib.parse.urlsplit(source.get("url", ""))
        if (
            url.scheme == "https"
            and url.hostname == "github.com"
            and not url.username
            and not url.password
        ):
            return url.path.strip("/").removesuffix(".git")
    return None


def compare_revision(client, name, repository, current, latest, target):
    transition = f"{current[:12]} -> {latest[:12]} ({target})"
    if same_revision(current, latest):
        return Result(name, "current", f"{current[:12]} ({target})")
    if repository:
        try:
            relation, ahead, behind = client.compare(repository, current, latest)
        except (OSError, TypeError, ValueError) as error:
            return Result(
                name, "changed", f"{transition}; commit count unavailable: {error}"
            )
        history = (repository, current, latest, ahead)
        if relation == "ahead":
            unit = "commit" if ahead == 1 else "commits"
            return Result(
                name,
                "update",
                f"{ahead} {unit} behind; {transition}",
                history=history,
            )
        if relation == "behind":
            unit = "commit" if behind == 1 else "commits"
            return Result(
                name, "ahead", f"{behind} {unit} ahead of {target}; {current[:12]}"
            )
        if relation == "diverged":
            return Result(
                name,
                "diverged",
                f"{ahead} upstream / {behind} local commits; {transition}",
                history=history,
            )
        return Result(name, "current", f"{current[:12]} ({target})")
    return Result(
        name, "changed", f"{transition}; commit count unavailable for this source"
    )


def check_input(client, name, node):
    source = node.get("original", {})
    locked = node.get("locked", {})
    kind = source.get("type")
    current = locked.get("rev", "")
    if kind == "path":
        return Result(name, "local", "local path; no upstream to check")
    if source.get("rev"):
        return Result(
            name,
            "pinned",
            f"explicit revision {source['rev'][:12]}; change the input to advance it",
        )
    repository = github_repository(source)
    if repository:
        if not current:
            raise ValueError("missing locked revision")
        ref = source.get("ref")
        latest = client.github_revision(repository, ref)
        result = compare_revision(
            client, name, repository, current, latest, ref or "default branch"
        )
        if repository.lower() == "nixos/nixpkgs" and result.status == "update":
            result.detail = result.detail.split("; ", 1)[1]
            result.compact = "new revision"
            latest_date = client.github_revision_date(repository, latest)
            timestamp = locked.get("lastModified")
            if type(timestamp) is int and isinstance(latest_date, str):
                try:
                    current_date = (
                        datetime.fromtimestamp(timestamp, UTC).date().isoformat()
                    )
                except (ValueError, OverflowError, OSError):
                    pass
                else:
                    result.compact = (
                        f"{current_date} → {latest_date}"
                        if current_date != latest_date
                        else f"new revision · {latest_date}"
                    )
        return result
    if kind == "git":
        if not current:
            raise ValueError("missing locked revision")
        ref = source.get("ref")
        latest = client.git_revision(source["url"], ref)
        return compare_revision(
            client, name, None, current, latest, ref or "default branch"
        )
    if kind == "tarball":
        url = source.get("url", "")
        parsed = urllib.parse.urlsplit(url)
        if parsed.scheme == "https" and parsed.hostname == "channels.nixos.org":
            latest = release_revision(client.channel(url))
            current = current or release_revision(locked.get("url", ""))
            channel = parsed.path.strip("/").split("/")[0]
            return compare_revision(
                client, name, "NixOS/nixpkgs", current, latest, channel
            )
    raise ValueError(
        f"unsupported source type: {kind or 'unknown'}; upstream needs an explicit check"
    )


def compare_pin(name, current, latest):
    if not isinstance(current, str) or not current:
        raise ValueError(f"missing {name} version")
    if current == latest:
        return Result(name, "current", current)
    if all(re.fullmatch(r"[0-9]+(?:\.[0-9]+)+", value) for value in (current, latest)):
        first, second = [
            tuple(map(int, value.split("."))) for value in (current, latest)
        ]
        width = max(len(first), len(second))
        if first + (0,) * (width - len(first)) > second + (0,) * (width - len(second)):
            return Result(name, "ahead", f"{current}; latest release is {latest}")
    return Result(name, "update", f"{current} -> {latest}")


CHECK_ERRORS = (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError)


def load_sources(directory):
    """List flake inputs with their lock nodes, and pins with None."""
    with (directory / "flake.lock").open() as file:
        inputs = list(discover_inputs(json.load(file)))
    inputs.extend((name, None) for name in PINS)
    inputs.sort(key=lambda item: (item[0] != "nixpkgs", item[0].casefold()))
    return inputs


def collect_results(directory, client, only=None):
    pins = {
        "helium": (
            directory / "pkgs/helium/source.json",
            lambda: client.release(HELIUM_REPOSITORY)["tag_name"],
        ),
        "claude": (directory / claude_pin.PIN, claude_pin.latest_version),
        "obsidian": (directory / obsidian_pin.PIN, obsidian_pin.latest_version),
        **{
            name: (directory / app.pin, partial(proton_pin.latest_version, name))
            for name, app in proton_pin.APPS.items()
        },
    }
    for name, node in load_sources(directory):
        if only is not None and name != only:
            continue
        try:
            if node is None:
                path, latest = pins[name]
                current = json.loads(path.read_text())["version"]
                result = compare_pin(name, current, latest())
            else:
                result = check_input(client, name, node)
        except CHECK_ERRORS as error:
            result = Result(name, "unknown", str(error))
        yield result


def clean(text):
    return " ".join("".join(c if c.isprintable() else " " for c in str(text)).split())


def notify_results(results, icon):
    updates = [
        result
        for result in results
        if result.status in {"update", "changed", "diverged"}
    ]
    failed = any(result.status == "unknown" for result in results)
    selected = [result for result in results if result.status != "current"]
    if updates:
        title = (
            "Source updates available; check incomplete"
            if failed
            else "Source updates available"
        )
    elif failed:
        title = "Source update check incomplete"
    elif selected:
        title = "Source update check complete"
    else:
        title = "Sources are up to date"
    try:
        subprocess.run(
            [
                "notify-send",
                "--app-name=nixctl",
                "--urgency=normal",
                "--icon",
                str(icon),
                "--",
                title,
            ],
            check=True,
            capture_output=True,
            text=True,
            timeout=10,
        )
    except (OSError, subprocess.SubprocessError) as error:
        print(f"Notification unavailable: {clean(error)}", file=sys.stderr)


def result_detail(result):
    """Keep revisions out of the compact report without hiding failures."""
    if result.compact is not None:
        return result.compact
    detail = clean(result.detail).replace(" -> ", " → ")
    if result.status in {"current", "local"}:
        return ""
    if result.status == "pinned":
        return "explicit revision; change the input to advance it"
    if result.status == "changed":
        _, _, reason = detail.partition("; ")
        return "revision differs" + (f"; {reason}" if reason else "")
    if result.status in {"update", "diverged"}:
        return detail.split("; ", 1)[0]
    if result.status == "ahead" and result.name not in PINS:
        return detail.split("; ", 1)[0]
    return detail


class Terminal:
    STYLES = {
        "muted": "90",
        "current": "32",
        "update": "1;33",
        "changed": "33",
        "unknown": "1;31",
        "diverged": "1;33",
        "ahead": "36",
        "pinned": "90",
        "local": "90",
        "command": "36",
    }

    def __init__(self):
        self.width = max(1, shutil.get_terminal_size().columns)
        self.use_color = (
            sys.stdout.isatty()
            and "NO_COLOR" not in os.environ
            and os.environ.get("TERM") != "dumb"
        )

    def paint(self, value, style=None):
        if self.use_color and style:
            return f"\033[{self.STYLES[style]}m{value}\033[0m"
        return value

    def line(self, value, style=None, indent=0):
        padding = " " * min(indent, self.width - 1)
        for part in textwrap.wrap(
            clean(value), width=max(1, self.width - len(padding))
        ):
            print(padding + self.paint(part, style), flush=True)

    def divider(self):
        print(self.paint("─" * min(60, self.width), "muted"), flush=True)

    def result(self, result, details=False):
        width = self.width
        name = clean(result.name)
        detail = result_detail(result)
        label = "failed" if result.status == "unknown" else result.status
        name_width = max(16, len(name))
        heading_width = name_width + 2 + 8
        if heading_width <= width:
            heading = f"{name:<{name_width}}  {self.paint(f'{label:<8}', result.status)}"
            lines = textwrap.wrap(detail, width=max(1, width - heading_width - 2))
            if detail and heading_width + 3 <= width:
                print(f"{heading}  {lines[0]}", flush=True)
                for continuation in lines[1:]:
                    print(" " * (heading_width + 2) + continuation, flush=True)
            else:
                print(
                    f"{name:<{name_width}}  {self.paint(label, result.status)}",
                    flush=True,
                )
                self.line(detail, indent=2)
        else:
            self.line(name)
            self.line(label, result.status, indent=2)
            self.line(detail, indent=2)
        if details:
            expanded = clean(result.detail).replace(" -> ", " → ")
            if expanded != detail:
                if result.status in {
                    "update",
                    "diverged",
                    "ahead",
                } and expanded.startswith(detail + "; "):
                    expanded = expanded[len(detail) + 2 :]
                self.line(expanded, "muted", indent=2)

    def commit_title(self, commit, indent=0):
        revision = commit.revision[:7]
        column = indent + len(revision) + 2
        lines = textwrap.wrap(clean(commit.title), width=max(20, self.width - column))
        print(
            f"{' ' * indent}{self.paint(revision, 'update')}  {lines[0] if lines else ''}",
            flush=True,
        )
        for continuation in lines[1:]:
            print(" " * column + continuation, flush=True)

    def body(self, value, indent=0):
        """Print a commit message body, keeping its line breaks and indentation."""
        for source in value.splitlines():
            text = "".join(
                c if c.isprintable() else " " for c in source.expandtabs(4)
            ).rstrip()
            margin = " " * (indent + len(text) - len(text.lstrip()))
            for part in textwrap.wrap(
                text.lstrip(), width=max(20, self.width - len(margin))
            ) or [""]:
                print((margin + part).rstrip(), flush=True)


def show_input(directory, client, name, details=False):
    """Check one source and list the commits it is missing."""
    terminal = Terminal()
    result = next(collect_results(directory, client, name))
    print()
    terminal.result(result, details)
    failed = result.status == "unknown"
    if result.history is not None:
        repository, current, latest, total = result.history
        try:
            commits = client.newest_commits(repository, current, latest, total)
        except CHECK_ERRORS as error:
            print(f"Commit list unavailable: {clean(error)}", file=sys.stderr)
            failed = True
        else:
            print()
            for commit in commits:
                terminal.commit_title(commit, indent=2)
                if details:
                    terminal.line(commit.date, "muted", indent=11)
                    if commit.body:
                        terminal.body(commit.body, indent=11)
                    print()
            if total > len(commits):
                older = total - len(commits)
                unit = "commit" if older == 1 else "commits"
                terminal.line(f"… {older} older {unit}", "muted", 2)
    print()
    return int(failed)


def show_commit(directory, client, name, revision):
    """Show one upstream commit of an input."""
    node = dict(load_sources(directory))[name]
    repository = github_repository(node.get("original", {})) if node else None
    if repository is None:
        raise ValueError(f"{name} has no GitHub commits to show")
    commit, (additions, deletions), files = client.commit(repository, revision)
    terminal = Terminal()
    print()
    terminal.commit_title(commit)
    terminal.line(f"{commit.author} · {commit.date}", "muted")
    if commit.body:
        print()
        terminal.body(commit.body)
    print()
    # GitHub returns at most 300 files per response.
    count = f"{len(files)}{'+' if len(files) >= 300 else ''}"
    unit = "file" if len(files) == 1 else "files"
    terminal.line(f"{count} {unit} changed, +{additions} -{deletions}")
    column = max((len(f"+{added} -{removed}") for _, added, removed in files), default=0)
    for path, added, removed in files:
        print(f"  {f'+{added} -{removed}':<{column}}  {clean(path)}")
    print()
    print(
        terminal.paint(
            f"https://github.com/{repository}/commit/{commit.revision}", "command"
        )
    )
    print()
    return 0


def report(directory, client, notification_icon=None, details=False):
    results = []
    terminal = Terminal()
    width, paint, line = terminal.width, terminal.paint, terminal.line

    print(flush=True)
    line("Sources: flake.lock and pkgs/*/source.json", "muted")
    for result in collect_results(directory, client):
        results.append(result)
        terminal.result(result, details)

    updates = {"update", "changed", "diverged"}
    count = sum(result.status in updates for result in results)
    summary = [
        (
            f"{count} {'update' if count == 1 else 'updates'}",
            "update" if count else None,
        )
    ]
    for status, label in [
        ("current", "current"),
        ("ahead", "ahead"),
        ("pinned", "pinned"),
        ("local", "local"),
        ("unknown", "failed"),
    ]:
        total = sum(result.status == status for result in results)
        if total:
            summary.append((f"{total} {label}", status))
    terminal.divider()
    if len(" · ".join(text for text, _ in summary)) <= width:
        print(" · ".join(paint(text, style) for text, style in summary), flush=True)
    else:
        for text, style in summary:
            line(text, style)
    if count:
        if width >= len("Run: nixctl update"):
            print(
                f"{paint('Run:', 'muted')} {paint('nixctl update', 'command')}",
                flush=True,
            )
        else:
            line("Run:", "muted")
            line("nixctl update", "command", indent=2)
    print()
    if notification_icon is not None:
        notify_results(results, notification_icon)
    if any(result.status == "unknown" for result in results):
        print(
            "Some sources could not be checked; they are not reported as current.",
            file=sys.stderr,
        )
        return 1
    return 0


def main():
    parser = argparse.ArgumentParser(
        prog="nixctl livecheck",
        description=__doc__,
        epilog="Discovers direct locked inputs automatically. No files are updated. Uses GITHUB_TOKEN or the GitHub CLI login when available.",
    )
    parser.add_argument(
        "input", nargs="?", help="check only this source and list its new commits"
    )
    parser.add_argument(
        "commit", nargs="?", help="show this upstream commit of the input in full"
    )
    parser.add_argument(
        "--list-inputs", action="store_true", help=argparse.SUPPRESS
    )
    parser.add_argument(
        "--details",
        action="store_true",
        help="also show revisions and source references, or commit dates and messages",
    )
    parser.add_argument(
        "--notify-icon",
        type=Path,
        help="show a desktop notification after every full check using this icon",
    )
    parser.add_argument(
        "--flake",
        type=Path,
        default=os.environ.get("FLAKE"),
        help="checkout directory (default: $FLAKE)",
    )
    args = parser.parse_args()
    if not args.flake:
        parser.error("$FLAKE is unset; provide --flake <directory>")
    try:
        if args.list_inputs or args.input:
            names = [name for name, _ in load_sources(args.flake)]
            if args.list_inputs:
                print("\n".join(names))
                return 0
            if args.input not in names:
                parser.error(
                    f"unknown input: {args.input} (choose from {', '.join(names)})"
                )
            if args.commit is None:
                return show_input(args.flake, Upstream(use_gh=True), args.input, args.details)
            revision = args.commit.lower()
            if not re.fullmatch(r"[0-9a-f]{7,40}", revision):
                parser.error("commit must be a hash of 7 to 40 hexadecimal digits")
            return show_commit(args.flake, Upstream(use_gh=True), args.input, revision)
        return report(args.flake, Upstream(use_gh=True), args.notify_icon, args.details)
    except CHECK_ERRORS as error:
        print(f"Livecheck error: {clean(error)}", file=sys.stderr)
        if args.notify_icon is not None and not args.input:
            notify_results(
                [Result("livecheck", "unknown", str(error))], args.notify_icon
            )
        return 1


if __name__ == "__main__":
    sys.exit(main())
