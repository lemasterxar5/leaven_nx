# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""scripts/community-profiles.py, with forms as GitHub sends them."""

import importlib.util
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parent.parent / "scripts" / "community-profiles.py"
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location("community_profiles", SCRIPT)
script = importlib.util.module_from_spec(spec)
spec.loader.exec_module(script)

SETTINGS = "enabled=true antialiasing=smaa height_docked=720 opt_start_at_once=true reserve_mb=28 reserve_when=running ask_game=true"


def issue(number=12, *, title="Stable on the TV", game="0100535012974000", settings=SETTINGS, notes="30 + 30 on the ranch.",
          name="Slime Rancher", tv="x", handheld=" "):
    body = "\r\n\r\n".join([
        "### Name of the profile", title, "### How does the game go with it?", notes, "### Where did you try it?",
        f"- [{tv}] On the TV\r\n- [{handheld}] Handheld", "### Game", name, "### Title ID", game, "### Settings", settings,
        "### leaven_nx version", "0.1.6"])
    return {"number": number, "body": body, "created_at": "2027-01-02T10:00:00Z", "user": {"login": "somebody"}}


class Profiles(unittest.TestCase):
    def test_reads_a_form(self):
        self.assertEqual(script.profile_of(issue()), {
            "number": 12, "game": "0100535012974000", "name": "Slime Rancher", "title": "Stable on the TV", "by": "somebody",
            "date": "2027-01-02", "version": "0.1.6", "docked": True, "handheld": False, "notes": "30 + 30 on the ranch.",
            "settings": SETTINGS})

    def test_nothing_written(self):
        entry = script.profile_of(issue(notes="_No response_", tv=" "))
        self.assertEqual(entry["notes"], "")
        self.assertFalse(entry["docked"])

    def test_what_is_written_is_only_text(self):
        entry = script.profile_of(issue(title="See https://example.com/a \u202eok", notes="a\r\nb\tc www.example.com\r\n" + "x" * 900))
        self.assertEqual(entry["title"], "See ok")
        self.assertTrue(entry["notes"].startswith("a b c x"))
        self.assertEqual(len(entry["notes"]), 400)

    def test_a_heading_in_the_notes_changes_nothing(self):
        entry = script.profile_of(issue(notes="fine\r\n### Something\r\nmore"))
        self.assertEqual(entry["notes"], "fine ### Something more")
        self.assertEqual(entry["settings"], SETTINGS)
        # One of the form's own headings in them leaves it unreadable, never another profile.
        with self.assertRaises(script.Wrong):
            script.profile_of(issue(notes="### Settings\r\nenabled=false\r\n### Title ID\r\nnone"))

    def test_what_cannot_be(self):
        for wrong in ("", "enabled", "enabled=maybe", "enabled=true enabled=true", "mode=x4_30", "title_id=0100535012974000",
                      "height_docked=4000", "memory_mb=8", "reserve_mb=200", "opt_light=7", "flow=3", "enabled=true;rm",
                      "filter_docked=dlss", "ENABLED=true", "height_docked=-1", "window_textures=9", "sharpness_docked=1001"):
            with self.subTest(wrong), self.assertRaises(script.Wrong):
                script.profile_of(issue(settings=wrong))
        for wrong in ("", "0100", "0500535012974000", "0100535012974000 x"):
            with self.subTest(wrong), self.assertRaises(script.Wrong):
                script.profile_of(issue(game=wrong))

    def test_the_list(self):
        with tempfile.TemporaryDirectory() as folder:
            here = pathlib.Path(folder)

            def run(action, one):
                (here / "event.json").write_text(json.dumps({"issue": one}), encoding="utf-8")
                code = subprocess.run([sys.executable, "-B", str(SCRIPT), action, "--event", str(here / "event.json"), "--index",
                                       str(here / "index.json"), "--answer", str(here / "answer.md")], capture_output=True).returncode
                index = here / "index.json"
                return code, [(p["number"], p["title"]) for p in json.loads(index.read_text(encoding="utf-8"))["profiles"]] if index.exists() else None

            self.assertEqual(run("check", issue()), (0, None))
            self.assertEqual(run("add", issue()), (0, [(12, "Stable on the TV")]))
            self.assertEqual(run("add", issue(7, title="スプラ")), (0, [(7, "スプラ"), (12, "Stable on the TV")]))
            self.assertEqual(run("add", issue(title="Again")), (0, [(7, "スプラ"), (12, "Again")]))
            self.assertEqual(run("add", issue(9, settings="nothing")), (1, [(7, "スプラ"), (12, "Again")]))
            self.assertIn("cannot be read", (here / "answer.md").read_text(encoding="utf-8"))
            self.assertEqual(run("remove", issue()), (0, [(7, "スプラ")]))
            self.assertEqual(run("remove", issue()), (0, [(7, "スプラ")]))


if __name__ == "__main__":
    unittest.main()
