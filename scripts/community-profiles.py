# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""The community's profiles: from what a player shares to the app's list.

The overlay's "Share my settings" goes to service/share, which opens an issue.
.github/workflows/community.yml runs this with each one:

sync     puts the issue's profile in the list, or takes it out, as its labels
         say: every one that can be read is there, unverified; with profile-ok
         it is verified, and with profile-remove it is not there.
refresh  looks again at which versions are very old, after a new one.

The list is index.json, and games/<title id>.json with those of each game.
What arrives is never trusted: it is read as data, and only what the app would
read is kept.
"""

import argparse
import json
import pathlib
import re
import sys

FORMAT = 1
MOST_PROFILES = 4000
MOST_OF_A_GAME = 30
# A profile is very old when this many versions have come out after its own.
VERSIONS_TO_BE_OLD = 5
VERIFIED = "profile-ok"
REMOVED = "profile-remove"
WORD = re.compile(r"[a-z0-9_]{1,32}=[a-z0-9_.-]{1,32}")
FLAG = {"true", "false"}
# What common/profile reads, and from where to where: a number's limits, or
# the words it can be.
KEYS = {
    "enabled": FLAG,
    "preset": {"conservative", "balanced", "performance"},
    "flow": {"1", "2", "4"},
    "low_latency": FLAG,
    "steady_pace": FLAG,
    "antialiasing": {"off", "fxaa", "smaa"},
    "height_docked": (0, 1080),
    "height_handheld": (0, 1080),
    "max_height": (0, 1080),
    "memory_mb": (16, 128),
    "max_generation_time_us": (0, 1_000_000),
    "reserve_mb": (0, 128),
    "reserve_when": {"start", "running"},
    "ask_game": FLAG,
    "window_textures": {"auto", "off", "shared", "3", "4", "5"},
}
for screen in ("docked", "handheld"):
    KEYS[screen] = {"off", "auto", "always"}
    KEYS["filter_" + screen] = {"mako", "fsr1", "bilinear"}
    KEYS["sharpness_" + screen] = (0, 1000)
    KEYS["flat_" + screen] = (0, 1000)
    KEYS["fp16_" + screen] = FLAG
    KEYS["edges_" + screen] = FLAG


class Wrong(Exception):
    pass


def one_line(text, most):
    text = re.sub(r"https?://\S+|www\.\S+", "", text)
    text = "".join(" " if ord(letter) < 0x20 or ord(letter) == 0x7F or 0x202A <= ord(letter) <= 0x202E
        or 0x2066 <= ord(letter) <= 0x2069 else letter for letter in text)
    return " ".join(text.split())[:most].strip()


def settings_of(text):
    words = text.split() if isinstance(text, str) else []
    if not words:
        raise Wrong("there are no settings in it")
    seen = {}
    for word in words:
        if not WORD.fullmatch(word):
            raise Wrong("the settings are not as the app writes them")
        key, value = word.split("=")
        if key in seen:
            raise Wrong(f"`{key}` is there twice")
        allowed = KEYS.get(key)
        if allowed is None and not re.fullmatch(r"opt_[a-z0-9_]+", key):
            raise Wrong(f"`{key}` is not a setting that can be shared")
        allowed = allowed or FLAG
        if isinstance(allowed, tuple):
            number = int(value) if re.fullmatch(r"[0-9]{1,7}", value) else -1
            # Without a memory bar it is 0.
            if not (allowed[0] <= number <= allowed[1] or (key == "memory_mb" and number == 0)):
                raise Wrong(f"`{key}` is not a number from {allowed[0]} to {allowed[1]}")
        elif value not in allowed:
            raise Wrong(f"`{key}` cannot be `{value}`")
        seen[key] = value
    return " ".join(words)


def number_of(sent, name, most):
    value = sent.get(name, 0)
    if type(value) is not int or not 0 <= value <= most:
        raise Wrong(f"`{name}` is not a number from 0 to {most}")
    return value


def profile_of(issue):
    """The list's entry of an issue, or Wrong with what is not right."""
    block = re.search(r"^```json\s*^(.*?)^```", (issue.get("body") or "").replace("\r\n", "\n"), re.DOTALL | re.MULTILINE)
    try:
        sent = json.loads(block[1]) if block else None
    except ValueError:
        sent = None
    if not isinstance(sent, dict):
        raise Wrong("there is no profile in it")
    game = sent.get("game")
    if not isinstance(game, str) or not re.fullmatch(r"01[0-9A-F]{14}", game):
        raise Wrong("the title ID is not a game's: 16 digits that begin with 01")
    version = sent.get("version")
    if not isinstance(version, str) or not re.fullmatch(r"[0-9]{1,3}(\.[0-9]{1,3}){1,2}", version):
        raise Wrong("there is no version in it")
    return {
        "number": int(issue["number"]),
        "game": game,
        "name": one_line(str(sent.get("name", "")), 60) or game,
        "date": issue["created_at"][:10],
        "version": version,
        "verified": "",
        "docked": sent.get("docked") is True,
        "real": number_of(sent, "real", 2400),
        "made": number_of(sent, "made", 2400),
        "cost_us": number_of(sent, "cost_us", 1_000_000),
        "gpu_mhz": number_of(sent, "gpu_mhz", 5000),
        "settings": settings_of(sent.get("settings")),
    }


def version_key(version):
    return tuple(int(number) for number in (re.findall(r"[0-9]+", version) + ["0", "0", "0"])[:3])


def old_before(versions):
    """The oldest version that is not very old, or nothing while none is."""
    newest = sorted({version_key(version) for version in versions}, reverse=True)
    return ".".join(map(str, newest[VERSIONS_TO_BE_OLD - 1])) if len(newest) > VERSIONS_TO_BE_OLD else ""


def sync(profiles, event, versions):
    """The list after an issue opened or its labels changed: what came of it, and what to tell."""
    issue = event["issue"]
    labels = {label["name"] for label in issue.get("labels", [])}
    before = next((entry for entry in profiles if entry["number"] == issue["number"]), None)
    others = [entry for entry in profiles if entry["number"] != issue["number"]]
    if REMOVED in labels:
        return others, "removed", "This profile is not in the list."
    try:
        entry = profile_of(issue)
    except Wrong as why:
        return others, "wrong", f"This profile cannot be read: {why}."
    same = next((other for other in others if all(other[key] == entry[key] for key in ("game", "settings", "docked"))), None)
    if same:
        return others, "same", f"The list has these settings for this game already: number {same['number']}."
    answer = ""
    if VERIFIED in labels:
        # Put again, it is verified again with the version of now.
        again = event.get("action") == "labeled" and event.get("label", {}).get("name") == VERIFIED
        newest = ".".join(map(str, max(map(version_key, versions + [entry["version"]]))))
        entry["verified"] = before["verified"] if before and before["verified"] and not again else newest
        answer = f"Verified with leaven_nx {newest}: the list says so now." if again else ""
    # A game has the name it came with first.
    entry["name"] = next((other["name"] for other in others if other["game"] == entry["game"]), entry["name"])
    of_game = sorted((other for other in others if other["game"] == entry["game"] and not other["verified"]), key=lambda one: one["number"])
    extra = sum(other["game"] == entry["game"] for other in others) + 1 - MOST_OF_A_GAME
    gone = {other["number"] for other in of_game[:max(extra, 0)]}
    others = [other for other in others if other["number"] not in gone]
    if len(others) >= MOST_PROFILES:
        return others, "wrong", "The list is full."
    return others + [entry], "verified" if entry["verified"] else "added", answer


def read_list(folder):
    path = folder / "index.json"
    if not path.exists():
        return []
    index = json.loads(path.read_text(encoding="utf-8"))
    if index.get("format") != FORMAT:
        raise SystemExit(f"{path} is of another version")
    return index["profiles"]


def write_list(folder, profiles, versions):
    profiles = sorted(profiles, key=lambda entry: (entry["game"], entry["number"]))

    def write(path, some):
        text = json.dumps({"format": FORMAT, "old_before": old_before(versions), "profiles": some}, ensure_ascii=False, indent=1)
        path.write_text(text + "\n", encoding="utf-8", newline="\n")

    write(folder / "index.json", profiles)
    games = folder / "games"
    games.mkdir(exist_ok=True)
    names = {entry["game"] for entry in profiles}
    for path in games.glob("*.json"):
        if path.stem not in names:
            path.unlink()
    for name in names:
        write(games / f"{name}.json", [entry for entry in profiles if entry["game"] == name])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=["sync", "refresh"])
    parser.add_argument("--folder", type=pathlib.Path, required=True, help="where the list is")
    parser.add_argument("--versions", type=pathlib.Path, required=True, help="the published versions, one on each line")
    parser.add_argument("--event", type=pathlib.Path, help="what GitHub sends of the issue")
    parser.add_argument("--answer", type=pathlib.Path, help="where to write what to tell in the issue")
    given = parser.parse_args()
    versions = [line for line in given.versions.read_text(encoding="utf-8").split() if re.search("[0-9]", line)]
    profiles = read_list(given.folder)
    outcome, answer = "refreshed", ""
    if given.action == "sync":
        profiles, outcome, answer = sync(profiles, json.loads(given.event.read_text(encoding="utf-8")), versions)
    write_list(given.folder, profiles, versions)
    if given.answer:
        given.answer.write_text(answer + "\n" if answer else "", encoding="utf-8", newline="\n")
    print(outcome)
    return 0


if __name__ == "__main__":
    sys.exit(main())
