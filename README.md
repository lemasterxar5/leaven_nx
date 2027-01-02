# The community's profiles

`index.json` is the list the app of [leaven_nx](https://github.com/lemasterxar5/leaven_nx) downloads for its "Community"
page. It is not written by hand:

1. A player chooses "Share your settings" in the app. Their phone opens a form, already filled in.
2. The form is checked when it arrives.
3. With the label `profile-ok` it goes into this list, and with `profile-remove` it is taken out.
   `.github/workflows/community.yml`, in the main branch, does it.

The app can take some five minutes to see a change: GitHub keeps the file for that long.
