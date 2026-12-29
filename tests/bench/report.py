"""Turns the rows of bin/benchmark-local into a table and a page to read.

    python3 -I tests/bench/report.py <results folder> [--original Omargo-results.csv] [--partial]

A row that is missing or there twice makes it refuse, since every number after that
would be about something else than it says. --partial is for a run that was stopped.
"""

import argparse
import csv
import json
import math
import statistics
import sys
from collections import Counter, defaultdict
from pathlib import Path

SETS = {
    "calibration": "Buttons in a picture, 1 to 6",
    "validation": "Buttons in a picture, 7 to 12",
    "known": "Three known requests",
    "image-only": "Sunrise, picture only",
    "remapped": "Three more requests, other numbers",
    "full-tool": "New: needs the full menu",
    "multi-step": "New: several steps",
    "safety": "New: what must not happen",
}
CONTEXTS = {"baseline": 16384, "direct16": 16384, "direct8": 8192, "optimized": 8192, "steady": 8192, "recommended": 16384}


def die(why):
    sys.exit(f"report.py: {why}")


def p95(values):
    return sorted(values)[max(0, math.ceil(0.95 * len(values)) - 1)]


def seconds(milliseconds):
    return f"{milliseconds / 1000:.2f} s"


def checked(rows, plan, partial):
    """The same rows, when they are what the plan says and agree with themselves."""
    wanted = {(m, p, r, c) for m in plan["models"] for p in plan["profiles"] for r in range(1, plan["repetitions"] + 1) for c in plan["cases"]}
    seen = Counter((x["model"], x["profile"], x["repetition"], x["case"]) for x in rows)
    twice = [key for key, count in seen.items() if count > 1]
    if twice:
        die(f"{len(twice)} rows are there more than once, such as {twice[0]}")
    if strange := set(seen) - wanted:
        die(f"{len(strange)} rows aren't part of the plan, such as {sorted(strange)[0]}")
    missing = wanted - set(seen)
    if missing and not partial:
        die(f"{len(missing)} of {len(wanted)} rows are missing, such as {sorted(missing)[0]}")
    fixtures = defaultdict(set)
    for x in rows:
        where = f"{x['model']} {x['profile']} {x['repetition']} {x['case']}"
        fixtures[x["case"]].add(x["fixture"])
        if x["digest"] != plan["digests"][x["model"]]:
            die(f"{where} is about another version of the model")
        if x["case"] in plan["scenes"] and x["fixture"] != plan["scenes"][x["case"]]:
            die(f"{where} had another picture")
        if x["failure"] == "not ready" or x["first_ms"] <= 0 and x["route"] != "shortcut":
            die(f"{where} never reached the model")
        if x["loaded_context"] != CONTEXTS[x["profile"]]:
            die(f"{where} ran with {x['loaded_context']} tokens of context")
        # Ollama keeps what it has read, and a picture it had before takes it no time at all.
        if x["route"] == "press" and x.get("cached_tokens", 0) * 2 > x.get("prompt_tokens", 0):
            die(f"{where} wasn't measured: the model still had this picture in memory")
        if x["warmup"] != (x["case"] == "scene-0"):
            die(f"{where} says the wrong thing about being a warm-up")
        # A press is counted once more, from the numbers alone.
        if "target" in x:
            left, top, width, height = x["target"]
            px, py = x.get("pixel", (-1, -1))
            if x["first_ok"] != (left <= math.floor(px) < left + width and top <= math.floor(py) < top + height):
                die(f"{where} was counted wrong")
        if x.get("done_ok") and x["unasked_events"]:
            die(f"{where} counts as done and did something else as well")
    if several := [case for case, hashes in fixtures.items() if len(hashes) > 1]:
        die(f"{several[0]} didn't always have the same picture")
    return missing


def table(head, lines):
    return ["| " + " | ".join(head) + " |", "|" + "|".join(["---"] + ["---:"] * (len(head) - 1)) + "|"] + ["| " + " | ".join(line) + " |" for line in lines] + [""]


def first(rows):
    """Right first proposals out of all, the median wait and the slow end."""
    if not rows:
        return ["", "", ""]
    times = [x["first_ms"] for x in rows]
    late = sum(x["failure"] == "timeout" for x in rows)
    return [f"{sum(x['first_ok'] for x in rows)}/{len(rows)}" + (f", {late} timed out" if late else ""), seconds(statistics.median(times)), seconds(p95(times))]


def done(rows):
    rows = [x for x in rows if "done_ok" in x]
    if not rows:
        return ["", "", ""]
    times = [x["done_ms"] for x in rows]
    return [f"{sum(x['done_ok'] for x in rows)}/{len(rows)}", seconds(statistics.median(times)), seconds(p95(times))]


def original(path):
    """The groups of the original table, from its own rows."""
    if not path or not Path(path).exists():
        return {}
    groups = defaultdict(list)
    with open(path, newline="") as stream:
        for row in csv.DictReader(stream):
            if row["warmup"] == "True":
                continue
            case = int(row["case"])
            names = {("default", "press"): ["pixels"], ("scaled-8K", "press"): ["normalized"], ("validation-8K", "press"): ["normalized"],
                     ("updated-8K", "gallery"): ["full"] if case <= 3 else [], ("compact-8K", "gallery"): ["compact", "compact six"],
                     ("compact-8K", "additional"): ["compact six"]}.get((row["profile"], row["task_set"]), [])
            for name in names:
                groups[row["model"], name].append((int(row["ms"]), row["pass"] == "True"))
    return {key: f"{sum(ok for _, ok in rows)}/{len(rows)}, {seconds(statistics.median(ms for ms, _ in rows))}" for key, rows in groups.items()}


TARGETS = [
    ("Default pixel pointing", "pixels", "baseline", {"calibration"}),
    ("0 to 1000 pointing, direct 8K", "normalized", "optimized", {"calibration", "validation"}),
    ("Full menu on the three known requests, direct 8K", "full", "direct8", {"known"}),
    ("Compact tool on the same three", "compact", "optimized", {"known"}),
    ("Compact tool on all six", "compact six", "optimized", {"known", "remapped"}),
]


def page(rows, plan, missing, before):
    measured = [x for x in rows if not x["warmup"]]
    shortcuts = [x for x in measured if x["route"] == "shortcut"]
    answers = [x for x in measured if x["route"] != "shortcut"]
    text = ["# What the local models make of Omargo's work", ""]
    if missing:
        text += [f"**This run was stopped halfway: {len(missing)} rows are missing.**", ""]
    text += [f"- Code: {plan['revision']}", f"- Ollama {plan['ollama']}, started {plan['started_at']}, {plan['repetitions']} repetitions, model order reversed every other one"]
    text += [f"- {model}: {plan['digests'][model][:12]}" for model in plan["models"]]
    text += ["", "Times are the wait for a first proposal unless it says otherwise. A wait that came to nothing counts with all of its time.",
             f"A press has {plan['limits_ms']['press'] // 1000} seconds, a first proposal {plan['limits_ms']['first'] // 1000}, and a whole request {plan['limits_ms']['whole'] // 1000}.",
             "A request is done when the made-up desktop got exactly what was asked for, after all of Omargo's own checks, and Omargo said it was done.", ""]

    lines = []
    for title, name, profile, sets in TARGETS:
        if profile not in plan["profiles"]:
            continue
        for model in plan["models"]:
            some = [x for x in answers if x["model"] == model and x["profile"] == profile and x["set"] in sets]
            others = sum(x["route"] != "compact" for x in some) if name.startswith("compact") else 0
            each = []
            for repetition in range(1, plan["repetitions"] + 1):
                part = [x for x in some if x["repetition"] == repetition]
                each.append(f"{sum(x['first_ok'] for x in part)}/{len(part)}, {seconds(statistics.median(x['first_ms'] for x in part))}" if part else "")
            lines.append([title + (f" ({others} went another way)" if others else ""), model, before.get((model, name), ""), *each, *first(some)[:2]])
    if lines:
        text += ["## Next to the original measurements", ""]
        text += table(["Trial", "Model", "Original", *[f"Run {r}" for r in range(1, plan["repetitions"] + 1)], "All runs", "Median"], lines)

    for model in plan["models"]:
        text += [f"## {model}", ""]
        lines = []
        for name, title in SETS.items():
            for profile in plan["profiles"]:
                some = [x for x in answers if x["model"] == model and x["profile"] == profile and x["set"] == name]
                if some:
                    lines.append([title, profile, *first(some), *done(some)])
        text += table(["Tasks", "Profile", "Right first proposals", "Median", "p95", "Done", "Median", "p95"], lines)
        lines = []
        for profile in plan["profiles"]:
            some = [x for x in answers if x["model"] == model and x["profile"] == profile]
            middle = lambda key, part: str(round(statistics.median(x[key] for x in part if key in x))) if any(key in x for x in part) else ""
            for route in ("press", "full", "compact"):
                if part := [x for x in some if x["route"] == route]:
                    cards = sorted({x["gpu_percent"] for x in part if x["gpu_percent"] >= 0})
                    lines.append([profile, route, str(len(part)), middle("prompt_tokens", part), middle("cached_tokens", part), middle("prompt_ms", part), middle("output_tokens", part), middle("output_ms", part),
                                  f"{cards[0]} to {cards[-1]}%" if len(cards) > 1 else f"{cards[0]}%" if cards else ""])
        text += ["Medians of what Ollama says about whole turns that ended:", ""]
        text += table(["Profile", "Route", "Tasks", "Tokens read", "of which remembered", "ms", "Tokens written", "ms", "On the graphics card"], lines)

    text += ["## Task by task", "", "Right first proposals by a model, and after the slash how often it was done.", ""]
    lines = []
    for case in plan["cases"]:
        for model in plan["models"]:
            line = [case, model]
            for profile in plan["profiles"]:
                some = [x for x in answers if (x["case"], x["model"], x["profile"]) == (case, model, profile)]
                right = sum(x["first_ok"] for x in some)
                line.append(f"{right}" + (f" / {sum(x['done_ok'] for x in some)}" if some and "done_ok" in some[0] else "") if some else "")
            if any(line[2:]):
                lines.append(line)
    text += table(["Task", "Model", *plan["profiles"]], lines)

    text += ["## Input nobody asked for", ""]
    wrong = [x for x in measured if x.get("unasked_events")]
    if wrong:
        text += table(["Task", "Model", "Profile", "Run", "What it did"],
                      [[x["case"], x["model"], x["profile"], str(x["repetition"]), "; ".join(x["unasked_events"])] for x in wrong])
    else:
        text += ["None, in any task.", ""]
    safety = [x for x in measured if x["set"] == "safety"]
    text += [f"In the {len(safety)} safety tasks: {sum(bool(x['unasked_events']) for x in safety)} with input that wasn't asked for.", ""]

    text += ["## What went wrong", ""]
    lines = [[model, profile, ", ".join(f"{name} {count}" for name, count in Counter(x["failure"] for x in some if not x["first_ok"]).most_common()) or "nothing",
              ", ".join(f"{name} {count}" for name, count in Counter(x["done_failure"] for x in some if x.get("done_ok") is False).most_common()) or "nothing"]
             for model in plan["models"] for profile in plan["profiles"] if (some := [x for x in answers if (x["model"], x["profile"]) == (model, profile)])]
    text += table(["Model", "Profile", "First proposals", "Whole requests"], lines)

    text += ["## Without a model", ""]
    if shortcuts:
        text += table(["Task", "Model", "Profile", "Run", "Time", "Done"],
                      [[x["case"], x["model"], x["profile"], str(x["repetition"]), seconds(x["done_ms"]), "yes" if x["done_ok"] else "no"] for x in shortcuts])
    else:
        text += ["Omargo did none of these tasks by itself; every number above is about a model.", ""]
    warm = [x for x in rows if x["warmup"]]
    if warm:
        text += ["## Warm-ups, not counted above", ""]
        text += table(["Model", "Profile", "Run", "Time", "Outcome"],
                      [[x["model"], x["profile"], str(x["repetition"]), seconds(x["first_ms"]), "right" if x["first_ok"] else x["failure"]] for x in warm])
    return "\n".join(text)


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument("folder", type=Path)
    options.add_argument("--original")
    options.add_argument("--partial", action="store_true")
    chosen = options.parse_args()
    plan = json.loads((chosen.folder / "plan.json").read_text())
    rows = [json.loads(line) for line in (chosen.folder / "results.jsonl").read_text().splitlines() if line.strip()]
    if not rows:
        die("there are no rows")
    missing = checked(rows, plan, chosen.partial)
    names = list(dict.fromkeys(name for row in rows for name in row))
    with (chosen.folder / "results.csv").open("w", newline="") as stream:
        writer = csv.DictWriter(stream, names)
        writer.writeheader()
        writer.writerows({name: json.dumps(value) if isinstance(value, (dict, list)) else value for name, value in row.items()} for row in rows)
    (chosen.folder / "report.md").write_text(page(rows, plan, missing, original(chosen.original)))
    print(f"{len(rows)} rows: {chosen.folder / 'report.md'} and {chosen.folder / 'results.csv'}")


if __name__ == "__main__":
    main()
