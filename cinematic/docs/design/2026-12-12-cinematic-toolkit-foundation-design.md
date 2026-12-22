# XCX Cinematic Toolkit, step 1: repository, catching up, Windows

Status: approved by the owner on 2026-12-12 with three changes, worked in below: the fork is public, it is named
`xcxde-recomp-cinematic-toolkit`, and it builds on XCX Recomp's latest code instead of the 0.1.23 release.

## Intent

The freecam and sequencer grow into a toolkit for cinematic footage of Xenoblade Chronicles X DE, first for the owner,
later for other players. Step 1 gives it a home that can be shared, puts it on a current XCX Recomp, separates our code
from theirs, and makes what exists work on Windows 11 as well as Linux. It adds no new cinematic features.

## Decided by the owner (2026-12-12)

- Name: XCX Cinematic Toolkit, in the public GitHub fork `Sputnix1/xcxde-recomp-cinematic-toolkit`. Local folder: the same
  name, beside the present one.
- Organisation: a fork of XCX Recomp, with our code in its own folder and small hooks in theirs (approach 1 below).
- The owner's email address is removed from what goes to GitHub. GitHub user: Sputnix1.
- Windows works from the first public release. The owner dual-boots, and tests and develops on both systems.
- Order of the steps: the roadmap below, with the field items in step 2.

## Goals

1. A public GitHub fork that holds XCX Recomp's history with our work on top.
2. Our work runs on XCX Recomp's `master` of 2026-12-12 (`9f267d9`, 568 commits after 0.1.23) with nothing lost.
3. Our code is recognisable at a glance: its own folder, and a marked, listed set of hooks elsewhere.
4. Freecam, panels, sequencer and capture work on Windows 11.
5. No commit or file of ours in the fork contains any of the owner's email addresses or their real name. (git on this
   computer is set to a second private address by default; the new folder has its own setting.)

Non-goals: new effects; prebuilt downloads; fixing the open map culling crash
(it is re-tested on the new base, as upstream may have changed that code).

Anti-goals: a repository only its author can build; game behaviour that changes while the toolkit is unused; a lost
or rewritten copy of the present work.

## What is there now (measured 2026-12-12)

- Our repository starts from an imported 0.1.22 source tree, without upstream's history. We added 64 files and changed
  42 of theirs.
- A trial three-way merge of those 42 files: 10 conflicts in 5 files against v0.1.23, and 30 conflicts in 15 files
  against master (one further file we changed, `vk_dlss.h`, no longer exists there). The trial also lists our own first
  design document as missing upstream, which is expected. A clean text merge does not prove the result works.
- The email address and name are in the author and committer fields of all 68 commits. No tracked file contains them.
- Windows gaps found by reading the code: `input_win.c` gives the freecam no mouse motion; `ui/menu_win.cpp` has no
  freecam code, so the panels get no input of their own; the sequence list and creating its folder are compiled out;
  `fc_doc_save` replaces a file with `rename`, which fails on Windows when the file exists, so a second save would
  fail. Paths opened with `fopen` need checking with non-English user names.

## Approaches

1. **Fork with our own folder (chosen).** People can build and use it directly, and pull requests are cut from
   upstream's own branch. Cost: regular merges from upstream.
2. Separate repository with patches. The cleanest split, but patches break with each update and installing is harder.
3. A mod for XCX Recomp. Easiest for players, but mods cannot reach the camera or the renderer today.

## Design

### Repository

- A GitHub fork of `jmars125/xcx-recomp`, so pull requests can go straight from it. The git remote `origin` is the fork,
  `upstream` is theirs. Everything pushed is public at once, so the checks below run before every push.
- Branches: `master` stays a plain copy of upstream's. `toolkit` is ours and the fork's default branch. Branches for pull
  requests start from `master` and contain nothing of the toolkit.
- **History:** upstream's history is kept as it is. Our 68 commits are not published; their content goes on top as a few
  topic commits by `Sputnix1 <84085108+Sputnix1@users.noreply.github.com>`. Rewriting the 68 would remove the address
  too, but they grow from an import that shares no history with upstream. The present folder stays untouched as the
  full private record.
- A check, run before each push, refuses commits of ours with another author or committer address.
- The README says what the toolkit is, that it is unofficial and based on XCX Recomp (MIT, notice kept), that it has no
  game files, and how to build it on each system.

### Which upstream version

`master` at `9f267d9`. It is newer than the release but less tested, so upstream's own test result on that commit is
recorded first and ours is compared with it. We move on at points we choose, not continuously.

Where both sides changed the same thing, upstream's version wins unless the toolkit needs ours: `XCX_HIDE_UI` (they
fixed it their own way) and the player lookup in `dev_warp.c` (they now resolve a boarded Skell too) become theirs.

### Where our code goes

```text
cinematic/
  README.md     what the toolkit does, keys, limits
  HOOKS.md      every place in XCX Recomp's files that we changed, and why
  runtime/      freecam, sequencer, capture, and the readers of the game's actors, clock, player and HUD
  ui/           the panels
  recomp/       our hook addresses for the game code
  shaders/      from step 2 on
  tests/  tools/  docs/
```

The settings rows stay in `runtime/cfg_rows/freecam.inc`, where upstream's settings table looks for them.

- XCX Recomp's files keep only calls into the toolkit, each marked with a `cinematic:` comment. A test compares the
  changed upstream files with `HOOKS.md` and fails on one that is not listed.
- Changes that are useful without the toolkit (the DLSS menu note) are separate commits, so they can become pull requests.
- With the freecam never opened, the game behaves as upstream's.

### Windows

- Mouse look, wheel, the hotkeys, the keyboard gate, and the panels' mouse, text and cursor shapes, through the Windows
  input and window code, to the same rules as on Linux.
- Sequence listing, folder creation, safe replacing of files and paths with any characters, through the port's
  platform layer instead of `#ifdef`s in our files.
- Capture to PNG into a folder the player can find.
- DLSS on Linux: the build notes say where NVIDIA's library comes from. The toolkit does not ship it.

### Order of work

1. Branch at upstream's `9f267d9`, bring our content over and resolve the conflicts. Host tests pass; the game runs on
   Linux from a **separate** game folder, so the owner's present install keeps working.
2. Move our files into `cinematic/`, add `HOOKS.md` and its test.
3. Write the Windows parts. The owner builds and tests them on Windows 11 with a short checklist.
4. Check every commit for the addresses, the name and game content, then push. The Windows test follows the push, as the
   fork is how the code gets to Windows; the README says "work in progress" until it passes.

### The owner's part

- Make the fork on GitHub and sign in to git on both systems. Passwords and tokens stay with the owner.
- Test on Windows 11.
- Allow the download of XCX-Setup 0.1.23 if the build turns out to need it (asked for then).

## Done when

- The host tests give upstream's own result plus ours, with no new failures.
- On Linux and on Windows: fly, open the panels, key and play a sequence, save it twice, load it, follow an actor, hide
  the HUD, capture 60 frames to PNG.
- The map culling soak (`freecam_far_soak.txt`) was run on the new base and its result noted, whatever it is.
- A search of every commit and file that is pushed finds neither the address nor the real name.
- A fresh clone builds by following the README alone.

## Risks

- `master` can carry unfinished work. If a fault is upstream's own, we note it and, if it blocks us, pick another commit.
- Upstream moves fast (841 commits since 0.1.22). Small, listed hooks keep each move short; upstream also changes the
  same renderer files our later effects need.
- The Windows code cannot be run on the Linux side, so it needs rounds of testing by the owner.
- Saves: every test run uses a copy of the profile, on Windows too.

## Roadmap after step 1 (each step gets its own design)

2. Camera effects (vignette, chromatic aberration, film grain, lens distortion), cinematic depth of field with autofocus
   and focus tracking, and turning field items off (first finding how the game stores them).
3. Sequence rendering: chosen resolution, PNG and EXR at high bit depth, motion blur by blending in-between frames.
4. Live motion blur (motion vectors without DLSS), and framing for cinematic aspect ratios.
5. Actors: spawning, moving and posing. Research first.

Screen-space reflections: upstream says it has finished them for water. We look again when they land.
