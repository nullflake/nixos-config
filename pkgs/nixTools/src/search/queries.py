"""Run read-only queries against the local search indexes."""

import re
import sqlite3
from collections import Counter
from collections.abc import Callable, Sequence
from difflib import get_close_matches
from math import log2
from typing import NamedTuple

DEFAULT_PACKAGE_SETS = ("kdePackages",)
# Words after which a description no longer says what the package itself is.
QUALIFIER = re.compile(r"\b(?:for|with|to|that|which|from|in|of|on|by|using|via|like|as)\b")
MODULE = re.compile(
    r"(?:programs|services|(?:.+\.)?(?:windowManager|desktopManager|displayManager))\.([^.]+)\."
)
# Lower is better. Bonuses let widely used packages pass a slightly better text match.
SCORES = {
    # Out of reach of every bonus below.
    "exact": -200.0,
    "program": -100.0,
    "version": -50.0,
    "named": 40.0,
    "prefix": 42.0,
    "described": 35.0,
    "qualified": 55.0,
    "words": 60.0,
    "long phrase": 65.0,
    "related": 70.0,
    "name fragments": 80.0,
    "long words": 85.0,
    # Chance letters inside other words; bonuses must not lift these past real matches.
    "fragments": 110.0,
    "program fragments": 120.0,
}
MODULE_BONUS = 25.0
MENTION_BONUS = 2.5
MENTION_CAP = 8.0
LENGTH_COST = 0.1
# "management" and "manager" share a root; a match may add an ending this long.
ROOT_ENDINGS = ("ement", "ing", "ion", "er", "or", "y")
ROOT_TAIL = 5
# A partial match pays more for skipping a rare term than a common one.
SKIP_COST = 10.0
# Description words seen less often may be typos themselves.
RARE_WORD = 3

type OptionRow = tuple[str, str, str, str | None, str]
type OptionGroup = tuple[str, str, list[OptionRow]]


class PackageRow(NamedTuple):
    """A package result with empty source details when they were not requested."""

    attr: str
    version: str
    description: str
    homepages_json: str = "[]"
    position: str = ""


def package_search_fields(db: sqlite3.Connection, details: bool) -> str:
    """Select display columns, checking legacy schemas only for detailed output."""
    fields = "attr, version, description"
    if details:
        columns = {
            column[1] for column in db.execute("PRAGMA table_info(packages)")
        }
        if not {"homepages", "position"}.issubset(columns):
            raise ValueError(
                "saved index has no package details; run a search without --offline to update it"
            )
        fields += ", homepages, position"
    return fields


def term_stem(term: str) -> str:
    """Drop a plural ending so "readers" also finds "reader"."""
    return term[:-1] if len(term) > 3 and term.endswith("s") and not term.endswith("ss") else term


def term_parts(term: str) -> list[str]:
    """Split a hyphenated term, or keep one made only of hyphens."""
    return [part for part in term.split("-") if part] or [term]


def term_root(term: str) -> str:
    """Drop one more ending so "recording" also finds "recorder" and "record"."""
    stem = term_stem(term)
    for ending in ROOT_ENDINGS:
        if stem.endswith(ending) and len(stem) - len(ending) >= 4:
            return stem.removesuffix(ending)
    return stem


def module_names(db: sqlite3.Connection) -> set[str]:
    """Collect programs with a NixOS or Home Manager module, a sign of common use."""
    tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type = 'table'")}
    names = set()
    for table in ("options", "home_manager_options"):
        if table in tables:
            for (option,) in db.execute(f"SELECT name FROM {table}"):
                if match := MODULE.match(option):
                    names.add(match[1].casefold())
    return names


def whole_word(pattern: str) -> re.Pattern[str]:
    return re.compile(rf"(?<![^\W_]){pattern}(?![^\W_])")


def package_ranker(
    terms: Sequence[str], package_set: str | None, modules: set[str], has_exact: bool
) -> Callable[[str, str, str, str, int], float | None]:
    """Build a sort key where lower is better and None rejects the package."""
    query = " ".join(terms)
    prefix = f"{package_set}.".casefold() if package_set else ""
    stems = [term_stem(term) for term in terms]
    roots = [term_root(term) for term in terms]
    # "note-taking" also matches "note taking".
    patterns = [
        r"[\s-]?".join(map(re.escape, term_parts(stem))) + "s?" for stem in stems
    ]
    phrase = whole_word(r"[\s-]+".join(patterns))
    words = [whole_word(pattern) for pattern in patterns]
    # A short root such as "tex" would also match "text".
    related = [
        whole_word(
            r"[\s-]?".join(map(re.escape, term_parts(root)))
            + (rf"\w{{0,{ROOT_TAIL}}}" if len(root) > 3 else "s?")
        )
        for root in roots
    ]
    # "python" finds python3, which has no unversioned name.
    version = re.compile(rf"{re.escape(query)}[_-]?\d[\d_]*")
    stem_parts = [part for stem in stems for part in term_parts(stem)]

    def text_score(name: str, description: str, long_description: str) -> float | None:
        text = f"{name} {description}"
        if all(part in text for part in stem_parts):
            match = phrase.search(description)
            # "Fast file manager" names the package; "Plugin for a file manager" does not.
            if match and not QUALIFIER.search(description, 0, match.start()):
                return SCORES["described"]
            if all(word.search(name) for word in words):
                return SCORES["named"]
            if name.startswith(query):
                return SCORES["prefix"]
            if match:
                return SCORES["qualified"]
            if all(word.search(text) for word in words):
                return SCORES["words"]
        if phrase.search(long_description):
            return SCORES["long phrase"]
        if all(word.search(text) for word in related):
            return SCORES["related"]
        if all(len(stem) > 3 and stem in name for stem in stems):
            return SCORES["name fragments"]
        # Long descriptions mention much else, so fragments there do not count.
        if all(word.search(f"{text} {long_description}") for word in words):
            return SCORES["long words"]
        if all(stem in text for stem in stems):
            return SCORES["fragments"]
        return None

    def rank(
        attr: str, program: str, description: str, long_description: str, mentions: int
    ) -> float | None:
        name = attr.casefold().removeprefix(prefix)
        leaf = name.rsplit(".", 1)[-1]
        program = program.casefold()
        if name == query:
            score = SCORES["exact"]
        elif query in (leaf, program):
            score = SCORES["program"]
        elif not has_exact and version.fullmatch(leaf):
            score = SCORES["version"]
        else:
            score = text_score(name, description.casefold(), long_description)
            if score is None:
                if not all(stem in f"{name} {program}" for stem in stems):
                    return None
                score = SCORES["program fragments"]
        if leaf in modules:
            score -= MODULE_BONUS
        score -= MENTION_BONUS * min(log2(1 + mentions), MENTION_CAP)
        # Prefer shorter names among equals, without counting the package set.
        return score + LENGTH_COST * len(leaf)

    return rank


def scoped_packages(package_set: str | None, top_level: bool, all_packages: bool) -> tuple[str, list[str]]:
    """Build the SQL condition for the selected package sets."""
    if package_set is not None:
        # A literal attribute prefix: '%' and '_' are not SQL wildcards.
        prefix = package_set + "."
        return "substr(attr, 1, length(?)) = ?", [prefix, prefix]
    if all_packages:
        return "1", []
    scopes = ["instr(attr, '.') = 0"]
    parameters = []
    if not top_level:
        for name in DEFAULT_PACKAGE_SETS:
            prefix = name + "."
            scopes.append("substr(attr, 1, length(?)) = ?")
            parameters.extend([prefix, prefix])
    return "(" + " OR ".join(scopes) + ")", parameters


def partial_variants(
    db: sqlite3.Connection, terms: Sequence[str], scope: str, scope_parameters: Sequence[str]
) -> list[tuple[list[str], float]]:
    """Leave out each term in turn, with a cost that grows with its rarity."""
    counts = []
    for term in terms:
        parts = term_parts(term_root(term))
        condition = " AND ".join("instr(searchable, ?) > 0" for _ in parts)
        counts.append(
            db.execute(
                f"SELECT count(*) FROM packages WHERE {condition} AND {scope}",
                [*parts, *scope_parameters],
            ).fetchone()[0]
        )
    # An unknown term carries the meaning of the query, so do not search without it.
    if not all(counts):
        return []
    return [
        ([*terms[:i], *terms[i + 1 :]], SKIP_COST * log2(max(counts) / count))
        for i, count in enumerate(counts)
    ]


def query_packages(
    db: sqlite3.Connection,
    terms: Sequence[str],
    details: bool,
    limit: int,
    *,
    package_set: str | None,
    top_level: bool,
    all_packages: bool,
    partial: bool = False,
) -> list[PackageRow]:
    """Return ranked matches and at most one extra row to signal truncation.

    A partial search ranks packages that match all terms but one.
    """
    fields = package_search_fields(db, details)
    # Indexes saved before these columns existed stay searchable with --offline.
    columns = {column[1] for column in db.execute("PRAGMA table_info(packages)")}
    program, long_description = (
        name if name in columns else "''" for name in ("program", "long_description")
    )
    mentions = "mentions" if "mentions" in columns else "0"
    scope, scope_parameters = scoped_packages(package_set, top_level, all_packages)
    variants = (
        partial_variants(db, terms, scope, scope_parameters) if partial else [(terms, 0.0)]
    )
    if not variants:
        return []
    # A cheap prefilter; the ranker decides whether a package really matches.
    conditions = []
    parameters = []
    for variant, _ in variants:
        parts = [part for term in variant for part in term_parts(term_root(term))]
        conditions.append(
            " AND ".join(f"(instr(searchable, ?) > 0 OR instr({long_description}, ?) > 0)" for _ in parts)
        )
        parameters.extend(part for part in parts for _ in range(2))
    modules = module_names(db)
    exact = f"{package_set}.{' '.join(terms)}" if package_set else " ".join(terms)
    has_exact = db.execute("SELECT 1 FROM packages WHERE attr = ?", [exact]).fetchone() is not None
    rankers = [(package_ranker(variant, package_set, modules, has_exact), cost) for variant, cost in variants]

    def rank(*row) -> float | None:
        # An exact name matters less when another term is missing.
        return min(
            (
                max(score, 0) + cost if partial else score
                for ranker, cost in rankers
                if (score := ranker(*row)) is not None
            ),
            default=None,
        )

    db.create_function("package_rank", 5, rank, deterministic=True)
    rows = db.execute(
        f"WITH matches AS MATERIALIZED (SELECT {fields}, "
        f"package_rank(attr, {program}, description, {long_description}, {mentions}) AS score "
        f"FROM packages WHERE ({' OR '.join(f'({condition})' for condition in conditions)}) AND {scope}) "
        f"SELECT {fields} FROM matches WHERE score IS NOT NULL ORDER BY score, attr LIMIT ?",
        [*parameters, *scope_parameters, limit + 1],
    )
    return [PackageRow(*row) for row in rows]


def suggest_queries(db: sqlite3.Connection, terms: Sequence[str]) -> list[str]:
    """Correct terms that occur in no package name or description."""
    scope, parameters = scoped_packages(None, False, False)
    words = Counter()
    for attr, description in db.execute(
        f"SELECT attr, description FROM packages WHERE {scope}", parameters
    ):
        words[attr.rsplit(".", 1)[-1].casefold()] += RARE_WORD
        words.update(re.findall(r"[^\W\d_]{4,}", description.casefold()))
    known = [word for word, count in words.items() if count >= RARE_WORD]
    corrected = []
    for term in terms:
        if any(term in word for word in known):
            corrected.append([term])
        elif matches := get_close_matches(term, known, n=3, cutoff=0.75):
            corrected.append(matches)
        else:
            return []
    if len(corrected) == 1:
        return [match for match in corrected[0] if match != terms[0]]
    # Several terms: keep one suggestion with the closest spelling of each.
    suggestion = " ".join(matches[0] for matches in corrected)
    return [suggestion] if suggestion != " ".join(terms) else []


def query_options(db: sqlite3.Connection, table: str, query: str, limit: int) -> list[OptionRow]:
    """Rank option names ahead of description matches and fetch one extra row."""
    terms = query.split()
    where = " AND ".join("instr(searchable, ?) > 0" for _ in terms)
    matches_name = " AND ".join("instr(lower(name), ?) > 0" for _ in terms)
    return db.execute(
        f"SELECT name, type, description, default_value, declarations FROM {table} WHERE {where} "
        "ORDER BY CASE WHEN lower(name) = ? THEN 0 "
        "WHEN instr(lower(name), ?) = 1 THEN 1 "
        f"WHEN {matches_name} THEN 2 ELSE 3 END, "
        "name COLLATE NOCASE, name LIMIT ?",
        [*terms, query, query, *terms, limit + 1],
    ).fetchall()


def query_option_catalogs(
    db: sqlite3.Connection,
    query: str,
    limit: int,
    *,
    nixos_only: bool,
    home_manager_only: bool,
) -> tuple[list[OptionGroup], bool]:
    """Return the selected catalog groups and flag absent optional Home Manager data."""
    tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type = 'table'")}
    sources = (
        ("nixos", "NixOS", "options", not home_manager_only),
        ("home-manager", "Home Manager", "home_manager_options", not nixos_only),
    )
    groups = []
    missing_home_manager = False
    for scope, label, table, enabled in sources:
        if not enabled:
            continue
        if table not in tables:
            if scope == "home-manager" and not home_manager_only:
                missing_home_manager = True
                continue
            raise ValueError(f"saved index has no {label} options; run a search without --offline to update it")
        groups.append((scope, label, query_options(db, table, query, limit)))
    return groups, missing_home_manager
