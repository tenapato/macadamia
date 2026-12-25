# Working on Macadamia

## From outside the project

Bug reports, ideas and pull requests are welcome.

- **A bug:** open an issue. Say which device, Android version, Macadamia version and game version (for example CUSA08809 1.00) you have, and what you did. The app can save a report (README.md, Releases): look at what is in it before you attach it.
- **A change:** fork the repo and open a pull request into `main`. For something big, open an issue first. Leave `VERSION` and `CHANGELOG.md` alone: the maintainer does those.
- **What happens then:** only the maintainer merges. Your change is built, tested on a device and merged in the maintainer's working copy, and comes to `main` here with the next update. Your commits keep your name. The pull request itself is then closed, not marked as merged.
- **Never attach or commit** game files, firmware, keys, code or shaders from a game, or code whose licence does not fit GPL-3.0-or-later.

The rest of this page describes how the maintainer works.

`main` is what players get. Every merge that changes the app publishes a new version, without anybody running a script. So nobody works on `main` directly.

## A change, step by step

1. Branch from `main`: `git switch -c feat/my-change origin/main`
2. Make the change, raise the number in `VERSION`, and write that version's section at the top of `CHANGELOG.md`. The section is the text of the release.
3. Push the branch and open a pull request into `main`. The check **release** builds the app and runs every test that needs no device.
4. Try it on a device if you can: `scripts/release.sh` on the Mac, with the AYN Thor connected.
5. Merge when the check is green. When the build is done, the version is on the [Releases](https://github.com/tenapato/macadamia/releases) page as a **pre-release**.
6. Test the released app on the Thor: `tools/thor-test.py` compares it with the version before. Then mark it as stable (below).

## Which number?

- **Last number** (0.6.0 to 0.6.1): fixes and small improvements.
- **Middle number** (0.6.1 to 0.7.0): new features. The last number goes back to 0.
- **1.0.0** is for later.

## When is there a release?

| What reaches `main` | What happens |
|---|---|
| The app changed, with a new number in `VERSION` and its section in `CHANGELOG.md` | It is published as the pre-release `v<VERSION>` |
| The app changed, but `VERSION` did not | The pull request check fails |
| Only documentation or release scripts | No release |
| A version that was released before | No release. An existing release is never changed |

The check also asks for a new version when a build script or a recompiler test changed. If the app stays the same, put a line like this in a commit message. It does not work for changes to the app's own code:

```
No-release: only the build script changed
```

Two merges close together wait for each other. When a third arrives while one still waits, GitHub drops the waiting one: its changes are in the newest version, but its own number gets no release.

If a release fails halfway, nothing was published. Open the run on the Actions page and choose **Re-run failed jobs**.

## The device

The builder has no phone. So every version starts as a pre-release, and its notes say that it was not tested on a device. After you tested it on the Thor, make it the latest stable version, on the Mac with the Thor connected:

```sh
scripts/mark-stable.sh 0.6.0
```

It installs the released app (games and saves stay), runs the app's own checks, asks whether your own test went well, and changes the release and its notes. If something is wrong, answer no: it stays a pre-release, and the fix is the next version.

### Is it as good as the version before?

This compares two versions on the Thor by itself, in about 10 minutes. Nobody touches the device meanwhile:

```sh
tools/thor-test.py 0.11.0                                # a release against the installed app
tools/thor-test.py my.apk 0.10.0                         # any two: version numbers, APKs, or "installed"
tools/thor-test.py installed --new SOTC_GUEST_SYNC=0     # the same app twice, with another setting on one side
```

It starts the game six times (old, new, new, old, then once each through the menu), goes to the same places every time, measures the real time between frames, and compares the pictures. A game that is faster because objects are missing is **not good**, whatever its frame rate: `r_forceLod=2` gains 10 % that way. The result is in `build/thor-test/<time>/`: `report.html` has the pictures and stays on your computer, `summary.md` has none and nothing private.

| Picture | Meaning |
|---|---|
| same | nothing is missing at this place |
| look | something small is different, or only in one of the pictures: look at the red frames |
| DIFFERENT | something big is missing, or too much. Do not trust the frame rates |

- **It needs** the game in the app and a save, the on-screen buttons at their normal places, and for another version than the installed one also the signing key and Android's build tools (README.md, Build the app).
- **Your saves are safe.** The game only gets copies. Your folder is renamed meanwhile, and checked against a backup at the end. No folder with saves is deleted before a copy of it on your computer was compared file by file, and those copies stay in `~/.android/macadamia/thor-test`.
- **If a test breaks off** (a pulled cable, for example), do not play before you ran `tools/thor-test.py --restore`: the game still has the copy. If somebody did play, those saves are kept too, and the test tells you where instead of starting again.
- **The installed app comes back afterwards.** The tested version gets the installed one's version code, because Android cannot go back to a lower one without deleting the game and the saves. An APK of another app or with another signature is refused before anything is changed.
- **What it cannot reach** from that save is listed in the report: a ride, the forest, a tower, a fight, death. The walk and the camera turn end a little elsewhere each time: the report shows them side by side, compare them yourself. Small things can escape it too, for example missing sun shadows. Play those yourself before you mark a version as stable.
- `python3 -m unittest discover -s tests/thor` tests all of this without a phone.

`scripts/release.sh` still makes a release by hand on the Mac. Its first lines list the options.

## Where it runs

`.github/workflows/release.yml` runs on the Build Hub (tenapato/github-builder), or on GitHub's own machines when **Build on** says so in its panel. `scripts/ci-setup.sh` installs the tools there. The first build takes much longer: it also builds LLVM, which is then kept for later builds.

The project's runner settings in the Build Hub need **Memory per slot** 14 GiB, 1 slot, and **Persistent build and dependency caches** off (they take half of the memory, and this build does not use them). With less memory the compiler is stopped halfway: the log then says `Killed`.

The app is built with a throwaway key. A separate last job signs it with the release key and publishes it, and it refuses any other key. It reads two secrets of the repository (Settings > Secrets and variables > Actions):

- `MACADAMIA_KEYSTORE_BASE64`: the file `macadamia.jks`, as base64
- `MACADAMIA_KEYSTORE_PASSWORD`: its password

## What is not enforced

GitHub's free plan has no branch protection for private repositories. A red check does not block the merge button, and GitHub accepts a push straight to `main`, which releases a new version like a merge does. This stops the second one by mistake on your computer, once per clone:

```sh
git config core.hooksPath .githooks
```
