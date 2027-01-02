# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""scripts/community-profiles.py, with issues as service/share opens them."""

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
VERSIONS = ["v0.1.5", "v0.1.4", "v0.1.3", "v0.1.2", "v0.1.1", "v0.1.0"]


def event(number=12, labels=(), put=None, **other):
    sent = {"game": "0100B9C0148D0000", "name": "Slime Rancher", "version": "0.1.5", "settings": SETTINGS, "docked": True,
            "real": 300, "made": 299, "cost_us": 7500, "gpu_mhz": 768} | other
    return {"action": "labeled" if put else "opened", "label": {"name": put or ""}, "issue": {
        "number": number, "created_at": "2027-01-02T10:00:00Z", "labels": [{"name": name} for name in ("profile", *labels)],
        "body": "Shared from the overlay.\r\n\r\n| | |\r\n\r\n```json\r\n" + json.dumps(sent, ensure_ascii=False) + "\r\n```"}}


class Profiles(unittest.TestCase):
    def test_reads_an_issue(self):
        self.assertEqual(script.profile_of(event()["issue"]), {
            "number": 12, "game": "0100B9C0148D0000", "name": "Slime Rancher", "date": "2027-01-02", "version": "0.1.5", "verified": "",
            "docked": True, "real": 300, "made": 299, "cost_us": 7500, "gpu_mhz": 768, "settings": SETTINGS})
        self.assertEqual(script.profile_of(event(name="a\n\u202eb https://x.y " + "c" * 90)["issue"])["name"], "a b " + "c" * 56)

    def test_what_cannot_be(self):
        for wrong in ("", "enabled", "enabled=maybe", "enabled=true enabled=true", "mode=x4_30", "title_id=0100B9C0148D0000",
                      "height_docked=4000", "memory_mb=8", "reserve_mb=200", "opt_light=7", "enabled=true;rm", "filter_docked=dlss",
                      "ENABLED=true", "height_docked=-1", "window_textures=9", "sharpness_docked=1001", 7, None):
            with self.subTest(wrong), self.assertRaises(script.Wrong):
                script.profile_of(event(settings=wrong)["issue"])
        for name, wrong in (("game", "0100"), ("game", "0500B9C0148D0000"), ("game", 1), ("version", "x"), ("version", None), ("real", -1),
                            ("real", "300"), ("real", 1.5), ("made", True), ("gpu_mhz", 99999)):
            with self.subTest(name=name, wrong=wrong), self.assertRaises(script.Wrong):
                script.profile_of(event(**{name: wrong})["issue"])
        for body in (None, "", "```json\n[]\n```", "```json\n{\n```", "no"):
            with self.subTest(body), self.assertRaises(script.Wrong):
                script.profile_of({"number": 1, "created_at": "2027-01-02", "body": body})

    def test_every_one_is_there_and_labels_say_the_rest(self):
        profiles, outcome, _ = script.sync([], event(), VERSIONS)
        self.assertEqual((outcome, [p["verified"] for p in profiles]), ("added", [""]))
        profiles, outcome, _ = script.sync(profiles, event(labels=["profile-ok"], put="profile-ok"), VERSIONS)
        self.assertEqual((outcome, [p["verified"] for p in profiles]), ("verified", ["0.1.5"]))
        # Another label changes nothing of it; put again, it is of the version of now.
        later = VERSIONS + ["v0.1.10"]
        self.assertEqual(script.sync(profiles, event(labels=["profile-ok"]), later)[0][0]["verified"], "0.1.5")
        self.assertEqual(script.sync(profiles, event(labels=["profile-ok"], put="profile-ok"), later)[0][0]["verified"], "0.1.10")
        self.assertEqual(script.sync(profiles, event(), VERSIONS)[0][0]["verified"], "")
        self.assertEqual(script.sync(profiles, event(labels=["profile-ok", "profile-remove"]), VERSIONS)[:2], ([], "removed"))
        self.assertEqual(script.sync(profiles, event(settings="x"), VERSIONS)[:2], ([], "wrong"))

    def test_the_same_twice(self):
        profiles = script.sync([], event(), VERSIONS)[0]
        self.assertEqual(script.sync(profiles, event(13), VERSIONS)[:2], (profiles, "same"))
        self.assertEqual(script.sync(profiles, event(13, docked=False), VERSIONS)[1], "added")
        # The game keeps the name it had.
        self.assertEqual(script.sync(profiles, event(13, docked=False, name="Something else"), VERSIONS)[0][1]["name"], "Slime Rancher")

    def test_a_game_with_many(self):
        profiles = script.sync([], event(1, labels=["profile-ok"], put="profile-ok"), VERSIONS)[0]
        for number in range(2, 60):
            profiles = script.sync(profiles, event(number, settings=f"height_docked={number}"), VERSIONS)[0]
        numbers = [p["number"] for p in profiles]
        self.assertEqual(len(numbers), script.MOST_OF_A_GAME)
        self.assertEqual((numbers[0], numbers[1], numbers[-1]), (1, 31, 59))

    def test_very_old(self):
        self.assertEqual(script.old_before(VERSIONS), "0.1.1")
        self.assertEqual(script.old_before(VERSIONS[:5]), "")
        self.assertEqual(script.old_before(["v0.2.0", "0.1.10", "v0.1.9", "v0.1.9", "v0.1.8", "v0.1.7", "v0.1.6"]), "0.1.7")

    def test_the_files(self):
        with tempfile.TemporaryDirectory() as folder:
            here = pathlib.Path(folder)
            (here / "versions").write_text("\n".join(VERSIONS))

            def run(action, one=None):
                (here / "event").write_text(json.dumps(one), encoding="utf-8")
                out = subprocess.run([sys.executable, "-B", str(SCRIPT), action, "--event", str(here / "event"), "--folder", folder,
                                      "--versions", str(here / "versions"), "--answer", str(here / "answer")], capture_output=True, text=True, check=True)
                read = lambda path: [p["number"] for p in json.loads(path.read_text(encoding="utf-8"))["profiles"]]
                return out.stdout.strip(), read(here / "index.json"), {p.stem[-5:]: read(p) for p in (here / "games").glob("*")}

            self.assertEqual(run("sync", event()), ("added", [12], {"D0000": [12]}))
            self.assertEqual(run("sync", event(7, game="01007EF00011E000", name="ブレス")), ("added", [7, 12], {"D0000": [12], "1E000": [7]}))
            self.assertEqual(run("sync", event(9, settings="no")), ("wrong", [7, 12], {"D0000": [12], "1E000": [7]}))
            self.assertIn("cannot be read", (here / "answer").read_text(encoding="utf-8"))
            self.assertEqual(run("sync", event(labels=["profile-remove"])), ("removed", [7], {"1E000": [7]}))
            (here / "versions").write_text("\n".join(VERSIONS + ["v0.1.6"]))
            self.assertEqual(run("refresh"), ("refreshed", [7], {"1E000": [7]}))
            self.assertEqual(json.loads((here / "index.json").read_text(encoding="utf-8"))["old_before"], "0.1.2")


if __name__ == "__main__":
    unittest.main()
