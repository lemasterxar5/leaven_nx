# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""The community's profiles: from a form on GitHub to the app's list.

The app's "Share your settings" opens .github/ISSUE_TEMPLATE/profile.yml
filled in. .github/workflows/community.yml runs this on each one:

check   reads the form and says what is wrong with it, if anything.
add     puts it in the list the app downloads (index.json), or in the place
        of the one the same form had before.
remove  takes it out.

What a form says is never trusted: it is read as data, and only what the app
would read is kept.
"""

import argparse
import json
import pathlib
import re
import sys

FORMAT = 1
MOST_PROFILES = 4000
# The form's headings (profile.yml), in the order they are asked.
FIELDS = {
    "Name of the profile": "title",
    "Game": "name",
    "Title ID": "game",
    "leaven_nx version": "version",
    "Settings": "settings",
    "How does the game go with it?": "notes",
    "Where did you try it?": "tried",
}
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


def fields_of(body):
    """What is under each of the form's headings."""
    out = {}
    now = None
    for line in body.replace("\r\n", "\n").split("\n"):
        heading = FIELDS.get(line[4:].strip()) if line.startswith("### ") else None
        # Only the first of each, in their order: the notes can have headings too.
        if heading and heading not in out:
            now = heading
            out[now] = []
        elif now:
            out[now].append(line)
    return {name: "\n".join(lines).strip() for name, lines in out.items()}


def settings_of(text):
    text = re.sub(r"^```\w*$", "", text, flags=re.MULTILINE)
    words = text.split()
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


def profile_of(issue):
    """The list's entry of a form, or Wrong with what to put right."""
    said = {name: "" if text == "_No response_" else text for name, text in fields_of(issue.get("body") or "").items()}
    game = said.get("game", "").strip().upper()
    if not re.fullmatch(r"01[0-9A-F]{14}", game):
        raise Wrong("the title ID is not a game's: 16 digits that begin with 01")
    tried = said.get("tried", "").lower()
    return {
        "number": int(issue["number"]),
        "game": game,
        "name": one_line(said.get("name", ""), 60) or game,
        "title": one_line(said.get("title", ""), 60) or "Profile",
        "by": one_line(issue["user"]["login"], 39),
        "date": issue["created_at"][:10],
        "version": one_line(said.get("version", ""), 12),
        "docked": "- [x] on the tv" in tried,
        "handheld": "- [x] handheld" in tried,
        "notes": one_line(said.get("notes", ""), 400),
        "settings": settings_of(said.get("settings", "")),
    }


def read_index(path):
    if not path.exists():
        return {"format": FORMAT, "profiles": []}
    index = json.loads(path.read_text(encoding="utf-8"))
    if index.get("format") != FORMAT:
        raise SystemExit(f"{path} is of another version")
    return index


def write_index(path, index):
    index["profiles"].sort(key=lambda entry: (entry["game"], entry["number"]))
    path.write_text(json.dumps(index, ensure_ascii=False, indent=1) + "\n", encoding="utf-8", newline="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=["check", "add", "remove"])
    parser.add_argument("--event", type=pathlib.Path, required=True, help="what GitHub sends of the form")
    parser.add_argument("--index", type=pathlib.Path, help="the app's list")
    parser.add_argument("--answer", type=pathlib.Path, help="where to write what to tell who sent it")
    given = parser.parse_args()
    issue = json.loads(given.event.read_text(encoding="utf-8"))["issue"]
    answer = ""
    wrong = False
    if given.action == "remove":
        index = read_index(given.index)
        index["profiles"] = [entry for entry in index["profiles"] if entry["number"] != issue["number"]]
        write_index(given.index, index)
        answer = "This profile is no longer in the app."
    else:
        try:
            entry = profile_of(issue)
            if given.action == "check":
                answer = "Thank you. This profile can be read, and waits to be accepted."
            else:
                index = read_index(given.index)
                index["profiles"] = [old for old in index["profiles"] if old["number"] != entry["number"]] + [entry]
                if len(index["profiles"]) > MOST_PROFILES:
                    raise Wrong("the list is full")
                write_index(given.index, index)
                answer = "Thank you. This profile is in the app now: Community, or the game's Community profiles."
        except Wrong as why:
            wrong = True
            answer = f"This profile cannot be read: {why}. Edit the form to put it right, or share it from the app again."
    if given.answer:
        given.answer.write_text(answer + "\n", encoding="utf-8", newline="\n")
    print(answer)
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
