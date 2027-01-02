# The community's profiles

What players share from the overlay of [leaven_nx](https://github.com/lemasterxar5/leaven_nx), with a game open:
Community, "Share my settings". The overlay and the app download it from here.

- `index.json` has all of them, and `games/<title ID>.json` those of each game.
- `share.json` says where the overlay sends them. While it is not here, sharing is not open.

None of it is written by hand. Every profile that can be read appears by itself, with one of three labels:

| Label | What it means |
|---|---|
| Verified | It was checked: its issue has the label `profile-ok` |
| Unverified | It works for who shared it, and nobody else has checked it yet |
| Very old | Five or more versions of leaven_nx have come out since the one it was made with, or checked with |

The label `profile-remove` takes one out. `.github/workflows/community.yml`, in the main branch, does it all. A change
can take some five minutes to be seen: GitHub keeps the files for that long.
