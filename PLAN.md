# Plan

## Goal

Sit at the PC with mouse and keyboard, wear a Quest 3, and:

1. Play a flat PC game on a large or curved screen with 3D depth, its UI near the middle of view.
2. Look around with the mouse, the head, or both.
3. Summon a Firefox or Discord window with a gesture or hotkey, and attach it to the view (it follows the
   head) or to the room (it stays put).
4. Keep a video and voice chat open while gaming, or fill a big screen with a movie night.
5. Use passthrough, with virtual monitors placed in the room (ultrawide, several, or all around).
6. Ask an agent to "make this game VR" and get a working per-game setup.

## Limits to design around

- Games run on the PC and are streamed to the headset. Our app cannot draw over other Quest apps (assumed,
  not verified) and does not need to.
- Pseudo-VR is a flat picture with synthesised depth and head-look. True VR is per game and not promised.
- Online games may forbid mods, injectors and automated input. Check a game's terms before touching it; do
  not mod FF14 without the owner accepting the account risk.
- The owner is the only one who can judge comfort and feel: each milestone ends with a headset test.

## What already exists

Read from the projects' READMEs on 2026-12-29. None of it has been run here.

| Project | What it gives | Licence |
|---|---|---|
| [Moonlight XR](https://github.com/Gilleece/moonlight-android-xr) (v0.5) | Quest 3 OpenXR streaming client: curved screen, passthrough, on-headset 2D-to-3D depth, head aim (head turns move the PC mouse), hand pinch pointing, per-game profiles, one wide desktop split into 2 or 3 movable screens | GPL-3.0 |
| [Sunshine](https://github.com/LizardByte/Sunshine) | Streaming host on the PC, supports AMD encoding | GPL-3.0 |
| [Apollo](https://github.com/ClassicOldSong/Apollo) | Sunshine fork with a built-in virtual display | GPL-3.0 |
| [MoonlightXR Plus](https://github.com/r0mn-creator/moonlightxr-plus) | Fork of Moonlight XR with ultrawide streaming | GPL-3.0 |
| [sunshinexr](https://github.com/r0mn-creator/virtual-sunshine) | Early, unproven Apollo patch for real multi-monitor streaming | GPL-3.0 |

So most of the goal is not new work. **Build on Moonlight XR; do not write a streaming client or depth
pipeline.**

## Likely gaps (confirm in milestone 0)

- Head aim is described for a head-locked screen. Check that it adds cleanly to the physical mouse.
- The split screens are regions of one stream. Check whether each can be head-locked or room-anchored on
  its own, so a Discord window can follow the view while the game screen stays put.
- 3D depth pauses while the desktop is split, so game depth and side windows do not work together.
- No summoning of a chosen window by gesture or hotkey.
- Nothing arranges PC windows into the streamed regions.
- No agent workflow for setting up a new game.

## Shape

- **Headset:** a fork of Moonlight XR (GPL-3.0, so the fork is too). Keep its languages; changes stay small
  and separate so upstream releases can still be merged.
- **PC host:** stock Sunshine or Apollo. No host patches until a milestone needs one.
- **PC helper:** a small Rust program. It places windows into regions of a wide virtual desktop, listens for
  hotkeys, and applies game profiles.
- **Game profiles:** one plain text file per game in `profiles/`: stream size, head-aim sensitivity, depth
  preset, window layout, and any mod needed.

## Dependencies

Keep them to a minimum (the owner's rule). Our own code, the PC helper above all, uses the standard library
and operating system APIs where it reasonably can; ask the owner before adding a package or another program.
The exceptions this plan rests on are the streaming client we fork and the streaming host, because writing
video capture, encoding, streaming and depth synthesis ourselves would be a far larger project.

## Milestones

### 0. Try what exists (no code)

Install Sunshine or Apollo on the PC and Moonlight XR's release APK on the headset (developer mode is on).
Play one single-player game with passthrough, 3D and head aim, then split a wide desktop to put Discord and
Firefox beside it.

Done when `docs/trial.md` lists what worked, what annoyed the owner, and which gaps above are real. Reorder
the milestones below from that list.

### 1. Build the fork

Fork, build the APK from source, install it on the headset.

Done when a self-built APK streams a game.

### 2. Windows over the game

Each region gets its own anchor (view or room), size and place. The game keeps 3D while other regions show.

Done when Discord follows the head over a 3D game and a browser stays on the wall.

### 3. Summon and layouts

The PC helper moves a chosen window into a region on a hotkey, and the headset shows or hides it. Add saved
layouts (game, movie night, desk). Gestures come after hotkeys, because hands on a mouse and keyboard are
likely to trigger them by accident.

Done when one key brings up Discord over the game and one key removes it.

### 4. "Make this game VR"

Write the steps an agent follows: identify the engine, check the terms and anti-cheat, set borderless mode
and UI scale, write the profile, then ask the owner to test. Mods (BepInEx for Unity,
[UEVR](https://github.com/praydog/UEVR) for Unreal) are a per-game extra, only where the flat profile is not
enough.

Done when an agent sets up a second game from the written steps alone.

### 5. Later

More monitors and 360-degree layouts, which may need real multi-monitor streaming; true VR mods.

## Risks

- Depth inference, decoding and several layers may not fit the headset's frame time. Measure in milestone 2.
- One stream shares its resolution between all regions, so text may be soft. Try larger streams first.
- A four-core PC running game, voice chat, video and encoder may stutter. Measure in milestone 0.
- Windows 10: check that the chosen host and virtual display driver support the installed build.
- Upstream is young and changes fast; merge its releases often.

## For the agent that starts this

- Begin with milestone 0 and read the current Moonlight XR README first; this plan may be out of date.
- Installing software on the PC, sideloading and accepting terms need the owner's go-ahead.
- Keep personal details (names, addresses, keys, PC names) out of this public repository.
