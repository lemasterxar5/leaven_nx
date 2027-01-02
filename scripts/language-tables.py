# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""The translations of the app and the overlay (common/language).

table   makes the C++ table of one texts/ folder; the build runs it.
check   fails when a text of the sources is missing in a language, or a
        translation would not print the same values; the tests run it.
update  puts the new texts of the sources in every .po, empty, and takes
        out those that are gone. Run it after changing a text.
"""

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


class Group:
    def __init__(self, texts, sources, whole=(), others=()):
        self.texts = ROOT / texts
        self.sources = sorted(path for pattern in sources for path in ROOT.glob(pattern))
        self.whole = {ROOT / path for path in whole}
        self.others = [ROOT / path for path in others]


# whole: every text in them is shown, with no tr() around it. others: the
# plugin's messages, in English in its log; a .po has those it wants of them.
GROUPS = [
    Group("apps/prepare/texts", ["apps/prepare/source/**/*.?pp", "common/community/src/*.cpp", "common/network/src/*.cpp"],
        whole=["apps/prepare/source/app/options.cpp", "apps/prepare/source/app/help.cpp"]),
    Group("overlay/leaven_nx/texts", ["overlay/leaven_nx/source/*.?pp", "common/community/src/*.cpp"],
        others=["runtime/plugin/source/framegen/presenter.cpp", "runtime/plugin/source/framegen/frame_gen.cpp",
            "common/protocol/src/protocol.cpp"]),
]
# The same in every language.
NAMES = {"Mako", "FSR 1", "FXAA", "SMAA", "FP16", "Lossless.dll"}

TOKEN = re.compile(r"""
    (?P<skip>//[^\n]*|/\*.*?\*/|^[ \t]*\#[^\n]*|'(?:\\.|[^'\\\n])+')
    |(?P<text>"(?:\\.|[^"\\\n])*")
    |(?P<word>\w+)
    |(?P<sign>[^\s\w])""", re.VERBOSE | re.DOTALL | re.MULTILINE)
ESCAPES = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "0": "\0"}
VALUE = re.compile(r"%[-+#0-9.]*(?:hh|h|ll|l|z)?[a-zA-Z%]")


def unquote(token):
    return re.sub(r"\\(x[0-9a-fA-F]+|u[0-9a-fA-F]{4}|.)",
        lambda m: ESCAPES.get(m[1], m[0]) if len(m[1]) == 1 else m[0], token[1:-1])


def quote(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def texts_of(path, whole):
    """The texts of a source: those inside tr() and english(), or all."""
    out = []
    literal = None
    depth = 0
    inside = []  # the depths of the open tr( and english(
    word = ""
    for token in TOKEN.finditer(path.read_text(encoding="utf-8")):
        if token["skip"]:
            continue
        if token["text"] is not None:
            literal = (literal or "") + unquote(token["text"])
            continue
        if literal is not None:
            if (whole or inside) and re.search(r"[A-Za-z]{2}", VALUE.sub("", literal)) and literal not in NAMES:
                out.append(literal)
            literal = None
        if token["sign"] == "(":
            depth += 1
            if word in ("tr", "english"):
                inside.append(depth)
        elif token["sign"] == ")":
            if inside and inside[-1] == depth:
                inside.pop()
            depth -= 1
        word = token["word"] or ""
    return out


def wanted(group):
    """Every text the sources show, in their order, with where it is."""
    out = {}
    for path in group.sources:
        for text in texts_of(path, path in group.whole):
            out.setdefault(text, []).append(path.relative_to(ROOT).as_posix())
    return out


def also_known(group):
    return {text for path in group.others for text in texts_of(path, True)}


def codes():
    header = (ROOT / "common/language/include/lsfg/common/language.hpp").read_text(encoding="utf-8")
    return re.findall(r'^    \{"(\w+)", "', header, re.MULTILINE)


def read_po(path):
    """Its header's text, and text to (translation, the translator's notes)."""
    entries = {}
    notes = []
    fields = {}
    last = None

    def store():
        nonlocal notes, fields
        if "msgid" in fields:
            entries[fields["msgid"]] = (fields.get("msgstr", ""), notes)
        notes, fields = [], {}

    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = line.strip()
        if not line:
            store()
        elif line.startswith("#"):
            if "msgid" in fields:
                store()
            if not line.startswith("#:"):
                notes.append(line)
        else:
            match = re.fullmatch(r'(?:(msgid|msgstr)\s+)?("(?:\\.|[^"\\])*")', line)
            if not match or (match[1] is None and last is None):
                sys.exit(f"{path}:{number}: this line is not understood: {line}")
            if match[1] == "msgid" and "msgid" in fields:
                store()
            last = match[1] or last
            fields[last] = fields.get(last, "") + unquote(match[2])
    store()
    header = entries.pop("", ("", []))
    return header, entries


def write_po(path, header, entries, places):
    def field(name, text):
        if "\n" not in text.rstrip("\n"):
            return f"{name} {quote(text)}\n"
        return f'{name} ""\n' + "".join(quote(part) + "\n" for part in text.splitlines(keepends=True))

    out = ["".join(note + "\n" for note in header[1]) + field("msgid", "") + field("msgstr", header[0])]
    for text, (translation, notes) in entries.items():
        where = "".join(f"#: {place}\n" for place in places.get(text, []))
        out.append("".join(note + "\n" for note in notes) + where + field("msgid", text) + field("msgstr", translation))
    path.write_text("\n".join(out), encoding="utf-8", newline="\n")


def values(text):
    return VALUE.findall(text)


def make_table(arguments):
    folder = pathlib.Path(arguments.texts)
    languages = codes()
    translations = {code: read_po(folder / f"{code}.po")[1] for code in languages[1:]}
    texts = sorted({text for each in translations.values() for text in each}, key=lambda text: text.encode())
    out = ["// Made by scripts/language-tables.py: change the .po files instead.\n#include <lsfg/common/language.hpp>\n"]
    for code in languages:
        lines = []
        for text in texts:
            shown = text if code == languages[0] else translations[code].get(text, ("", []))[0]
            # One that would print other values is worse than English.
            if values(shown) != values(text):
                shown = ""
            lines.append("    " + quote(shown)[:-1] + '\\0"\n')
        out.append(f"static constexpr char {code}_texts[] =\n{''.join(lines)};\n")
    names = ", ".join(f"{code}_texts" for code in languages)
    out.append(f"const lsfg::language::Table& {arguments.function}() noexcept {{\n"
        f"    static constexpr lsfg::language::Table table{{{len(texts)}, {{{names}}}}};\n    return table;\n}}\n")
    pathlib.Path(arguments.output).write_text("\n".join(out), encoding="utf-8", newline="\n")


def check(_):
    problems = []
    for group in GROUPS:
        shown = wanted(group)
        known = also_known(group)
        for code in codes()[1:]:
            path = group.texts / f"{code}.po"
            name = path.relative_to(ROOT).as_posix()
            if not path.exists():
                problems.append(f"{name}: missing")
                continue
            entries = read_po(path)[1]
            for text in shown:
                if not entries.get(text, ("",))[0]:
                    problems.append(f"{name}: not translated: {text!r}")
            for text, (translation, _) in entries.items():
                if text not in shown and text not in known:
                    problems.append(f"{name}: no source has it: {text!r}")
                if translation and values(text) != values(translation):
                    problems.append(f"{name}: other values: {text!r}: {translation!r}")
                if translation and translation.strip() != translation and text.strip() == text:
                    problems.append(f"{name}: a space too many: {translation!r}")
        print(f"{group.texts.relative_to(ROOT).as_posix()}: {len(shown)} texts shown, "
            f"{len(codes()) - 1} languages")
    print("\n".join(problems) or "every text is in every language")
    return 1 if problems else 0


def update(_):
    for group in GROUPS:
        shown = wanted(group)
        known = also_known(group)
        for code in codes()[1:]:
            path = group.texts / f"{code}.po"
            header, before = read_po(path) if path.exists() else ((
                f"Language: {code}\nMIME-Version: 1.0\nContent-Type: text/plain; charset=UTF-8\n"
                "Content-Transfer-Encoding: 8bit\n",
                ["# Copyright 2026 leaven_nx contributors", "# SPDX-License-Identifier: GPL-3.0-or-later"]), {})
            after = {text: before.get(text, ("", [])) for text in shown}
            after.update({text: each for text, each in before.items() if text not in shown and text in known})
            path.parent.mkdir(parents=True, exist_ok=True)
            write_po(path, header, after, shown)
            print(f"{path.relative_to(ROOT).as_posix()}: {sum(not each[0] for each in after.values())} to translate, "
                f"{len(before.keys() - after.keys())} taken out")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    table = commands.add_parser("table")
    table.add_argument("--texts", required=True)
    table.add_argument("--function", required=True)
    table.add_argument("--output", required=True)
    table.set_defaults(run=make_table)
    commands.add_parser("check").set_defaults(run=check)
    commands.add_parser("update").set_defaults(run=update)
    arguments = parser.parse_args()
    return arguments.run(arguments)


if __name__ == "__main__":
    sys.exit(main())
