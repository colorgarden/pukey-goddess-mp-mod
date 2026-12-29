#!/usr/bin/env python3
"""Deterministic generator for src/pvp/catalog_data.inc from content/pvp/*.csv."""
import argparse
import csv
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_CONTENT = ROOT / "content" / "pvp"
DEFAULT_OUT = ROOT / "src" / "pvp" / "catalog_data.inc"

DRINK_COLS = ["id", "slug", "name_zh", "alcohol", "tp", "is_special", "transform_only",
              "follows_bartender", "ignore_glass_mult", "card_id", "asset"]
CARD_COLS = ["id", "slug", "name_zh", "pool", "weight", "req_r1", "req_r2", "req_r3",
             "req_r4", "req_mode", "ends_card_phase", "needs_unopened", "is_status", "asset"]
RULE_COLS = ["id", "slug", "name_zh", "category", "cost", "scope"]

POOLS = {"base": "CardPool::Base", "special": "CardPool::Special", "status": "CardPool::Status"}
REQ_MODES = {"Fixed": "RankReqMode::Fixed", "OffsetFromMax": "RankReqMode::OffsetFromMax"}
CATEGORIES = {"Rule": "RuleCategory::Rule", "Bottle": "RuleCategory::Bottle",
              "Card": "RuleCategory::Card", "Other": "RuleCategory::Other"}
SCOPES = {"Shared": "RuleScope::Shared", "Competitive": "RuleScope::Competitive",
          "PerDrinker": "RuleScope::PerDrinker"}
SLUG_RE = re.compile(r"^[a-z0-9_]+$")
ASSET_RE = re.compile(r"^DA_[A-Za-z0-9_]+$")


def fail(message):
    raise ValueError(message)


def parse_int(row, col, lo, hi, where):
    text = row[col]
    if not re.fullmatch(r"-?[0-9]+", text):
        fail(f"{where}: {col} must be an integer, got {text!r}")
    value = int(text, 10)
    if value < lo or value > hi:
        fail(f"{where}: {col}={value} out of range [{lo}, {hi}]")
    return value


def parse_bool(row, col, where):
    value = parse_int(row, col, 0, 1, where)
    return bool(value)


def parse_token(row, col, table, where):
    value = row[col]
    if value not in table:
        fail(f"{where}: {col}={value!r} not in {sorted(table)}")
    return table[value]


def parse_text(row, col, pattern, where):
    value = row[col]
    if not value or not pattern.fullmatch(value):
        fail(f"{where}: {col}={value!r} is invalid")
    return value


def read_csv(path, cols):
    if not path.is_file():
        fail(f"missing CSV: {path}")
    with path.open("r", encoding="utf-8", newline="") as handle:
        reader = csv.DictReader(handle)
        if reader.fieldnames != cols:
            fail(f"{path}: expected columns {cols}, got {reader.fieldnames}")
        rows = []
        for line_no, raw in enumerate(reader, start=2):
            if None in raw or any(raw.get(col) is None for col in cols):
                fail(f"{path}:{line_no}: malformed column count")
            rows.append({col: raw[col].strip() for col in cols})
    return rows


def check_unique(rows, label):
    ids, slugs = set(), set()
    for row in rows:
        where = f"{label} id={row['id']}"
        if row["id"] in ids:
            fail(f"{label}: duplicate id {row['id']}")
        if row["slug"] in slugs:
            fail(f"{label}: duplicate slug {row['slug']!r}")
        ids.add(row["id"])
        slugs.add(row["slug"])


def load_drinks(content_dir):
    rows = read_csv(content_dir / "drinks.csv", DRINK_COLS)
    if len(rows) != 12:
        fail(f"drinks.csv: expected 12 drinks, got {len(rows)}")
    out = []
    for row in rows:
        where = f"drinks id={row['id']}"
        item = {
            "id": parse_int(row, "id", 1, 2**32 - 1, where),
            "slug": parse_text(row, "slug", SLUG_RE, where),
            "name_zh": row["name_zh"],
            "alcohol": parse_int(row, "alcohol", -99, 99, where),
            "tp": parse_int(row, "tp", 0, 3, where),
            "is_special": parse_bool(row, "is_special", where),
            "transform_only": parse_bool(row, "transform_only", where),
            "follows_bartender": parse_bool(row, "follows_bartender", where),
            "ignore_glass_mult": parse_bool(row, "ignore_glass_mult", where),
            "card_id": parse_int(row, "card_id", 0, 2**32 - 1, where),
            "asset": parse_text(row, "asset", ASSET_RE, where),
        }
        if not item["name_zh"]:
            fail(f"{where}: empty name_zh")
        out.append(item)
    check_unique(out, "drinks")
    out.sort(key=lambda item: item["id"])
    return out


def load_cards(content_dir):
    rows = read_csv(content_dir / "cards.csv", CARD_COLS)
    if len(rows) != 12:
        fail(f"cards.csv: expected 12 cards, got {len(rows)}")
    out = []
    for row in rows:
        where = f"cards id={row['id']}"
        pool = parse_token(row, "pool", POOLS, where)
        status = parse_bool(row, "is_status", where)
        if status != (pool == "CardPool::Status"):
            fail(f"{where}: is_status must match pool status")
        item = {
            "id": parse_int(row, "id", 1, 2**32 - 1, where),
            "slug": parse_text(row, "slug", SLUG_RE, where),
            "name_zh": row["name_zh"],
            "pool": pool,
            "weight": parse_int(row, "weight", 0, 10**6, where),
            "req": tuple(parse_int(row, f"req_r{i}", 0, 999, where) for i in range(1, 5)),
            "req_mode": parse_token(row, "req_mode", REQ_MODES, where),
            "ends_card_phase": parse_bool(row, "ends_card_phase", where),
            "needs_unopened": parse_bool(row, "needs_unopened", where),
            "is_status": status,
            "asset": parse_text(row, "asset", ASSET_RE, where),
        }
        if not item["name_zh"]:
            fail(f"{where}: empty name_zh")
        out.append(item)
    check_unique(out, "cards")
    if sum(1 for c in out if c["is_status"]) != 2:
        fail("cards.csv: expected exactly 2 status cards")
    if sum(1 for c in out if not c["is_status"]) != 10:
        fail("cards.csv: expected exactly 10 active cards")
    out.sort(key=lambda item: item["id"])
    return out


def load_rules(content_dir):
    rows = read_csv(content_dir / "rules.csv", RULE_COLS)
    if len(rows) != 16:
        fail(f"rules.csv: expected 16 active rules, got {len(rows)}")
    out = []
    for row in rows:
        where = f"rules id={row['id']}"
        item = {
            "id": parse_int(row, "id", 1, 2**32 - 1, where),
            "slug": parse_text(row, "slug", SLUG_RE, where),
            "name_zh": row["name_zh"],
            "category": parse_token(row, "category", CATEGORIES, where),
            "cost": parse_int(row, "cost", 0, 10**6, where),
            "scope": parse_token(row, "scope", SCOPES, where),
        }
        if not item["name_zh"]:
            fail(f"{where}: empty name_zh")
        out.append(item)
    check_unique(out, "rules")
    out.sort(key=lambda item: item["id"])
    return out


def c_string(text):
    chunks = ['"']
    for byte in text.encode("utf-8"):
        if byte == 0x22:
            chunks.append('\\"')
        elif byte == 0x5C:
            chunks.append("\\\\")
        elif 0x20 <= byte < 0x7F:
            chunks.append(chr(byte))
        else:
            chunks.append(f"\\{byte:03o}")
    chunks.append('"')
    return "".join(chunks)


def c_bool(value):
    return "true" if value else "false"


def render(drinks, cards, rules):
    card_ids = {card["id"] for card in cards}
    for drink in drinks:
        if drink["card_id"] != 0 and drink["card_id"] not in card_ids:
            fail(f"drinks id={drink['id']}: unknown card_id {drink['card_id']}")
    lines = [
        "// Generated by tools/gen_pvp_catalog.py from content/pvp/*.csv. DO NOT EDIT.",
        "static constexpr DrinkDef kDrinkTable[] = {",
    ]
    for d in drinks:
        lines.append(
            f"    {{{d['id']}u, {c_string(d['slug'])}, {c_string(d['name_zh'])}, "
            f"{d['alcohol']}, {d['tp']}u, {c_bool(d['is_special'])}, "
            f"{c_bool(d['transform_only'])}, {c_bool(d['follows_bartender'])}, "
            f"{c_bool(d['ignore_glass_mult'])}, {d['card_id']}u, {c_string(d['asset'])}}},")
    lines.append("};")
    lines.append(f"static constexpr size_t kDrinkTableSize = {len(drinks)};")
    lines.append("static constexpr CardDef kCardTable[] = {")
    for c in cards:
        req = ", ".join(str(v) for v in c["req"])
        lines.append(
            f"    {{{c['id']}u, {c_string(c['slug'])}, {c_string(c['name_zh'])}, "
            f"{c['pool']}, {c['weight']}u, {{{req}}}, {c['req_mode']}, "
            f"{c_bool(c['ends_card_phase'])}, {c_bool(c['needs_unopened'])}, "
            f"{c_bool(c['is_status'])}, {c_string(c['asset'])}}},")
    lines.append("};")
    lines.append(f"static constexpr size_t kCardTableSize = {len(cards)};")
    lines.append("static constexpr RuleDef kRuleTable[] = {")
    for r in rules:
        lines.append(
            f"    {{{r['id']}u, {c_string(r['slug'])}, {c_string(r['name_zh'])}, "
            f"{r['category']}, {r['cost']}u, {r['scope']}}},")
    lines.append("};")
    lines.append(f"static constexpr size_t kRuleTableSize = {len(rules)};")
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify output is up to date")
    parser.add_argument("--out", type=pathlib.Path, default=None, help="output .inc path")
    parser.add_argument("--content-dir", type=pathlib.Path, default=None,
                        help="directory containing drinks/cards/rules CSV")
    args = parser.parse_args(argv)
    content_dir = args.content_dir if args.content_dir is not None else DEFAULT_CONTENT
    out_path = args.out if args.out is not None else DEFAULT_OUT
    try:
        drinks = load_drinks(content_dir)
        cards = load_cards(content_dir)
        rules = load_rules(content_dir)
        data = render(drinks, cards, rules).encode("utf-8")
    except (ValueError, OSError) as exc:
        print(f"gen_pvp_catalog: error: {exc}", file=sys.stderr)
        return 1
    if args.check:
        try:
            current = out_path.read_bytes()
        except OSError as exc:
            print(f"gen_pvp_catalog: error: cannot read {out_path}: {exc}", file=sys.stderr)
            return 1
        if current != data:
            print(f"gen_pvp_catalog: error: {out_path} is out of date", file=sys.stderr)
            return 1
        return 0
    try:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_bytes(data)
    except OSError as exc:
        print(f"gen_pvp_catalog: error: cannot write {out_path}: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
