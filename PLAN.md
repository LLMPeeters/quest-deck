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

## Decision: we write it ourselves

The owner chose our own PC host and Quest app over forking or installing an existing streaming stack.

- **Quest app:** C++ with OpenXR, plus the Java or Kotlin that Android requires. Video decoding through
  Android's MediaCodec.
- **PC host:** Rust. Window and screen capture through Windows.Graphics.Capture, hardware video encoding
  through Media Foundation, mouse movement through SendInput.
- **Link:** our own protocol on the home network. **One video stream per window**, so every window can be
  placed by itself. This is the reason to own the whole path.
- **Dependencies:** as few as possible (the owner's rule): operating system APIs and the OpenXR loader, plus
  official OS bindings for Rust. Ask the owner before adding anything else.
- **Existing projects are reading material only.** [Moonlight XR](https://github.com/Gilleece/moonlight-android-xr)
  solves many of the same problems (curved screen, passthrough, depth, head aim). It is GPL-3.0: learn from
  it, do not copy code from it.

## Limits to design around

- Games run on the PC and are streamed to the headset. Our app cannot draw over other Quest apps (assumed,
  not verified) and does not need to.
- Pseudo-VR is a flat picture with synthesised depth and head-look. True VR is per game and not promised.
- Online games may forbid mods, injectors and automated input. Check a game's terms before touching it; do
  not mod FF14 without the owner accepting the account risk.
- The owner is the only one who can judge comfort and feel: each milestone ends with a headset test.

## Milestones

Each one is small enough to test in the headset, and the order puts the riskiest parts first.

1. **One screen.** Capture the game window, encode, send, decode and show it on a flat screen in
   passthrough. Show the measured delay from capture to display.
   Done when a single-player game is comfortable to play with mouse and keyboard.
2. **Head-look.** Head turns move the PC mouse, on top of the physical mouse. Sensitivity and on/off hotkey.
   Done when the owner says aiming with both feels right, or says what is wrong.
3. **More windows.** A stream per window, each attached to the view or the room, movable and resizable.
   Done when Discord follows the head over the game and a browser stays on the wall.
4. **Sound and summoning.** Game audio in the headset (skip if the owner listens at the PC), hotkeys that
   bring a chosen window up and hide it, saved layouts. Gestures come after hotkeys, because hands on a
   mouse and keyboard are likely to trigger them by accident.
5. **Depth.** 3D from the flat picture. This needs a depth model and something to run it, or a PC-side
   injector: research it and bring the owner the options before adding either. Curved screen here too.
6. **"Make this game VR".** One plain text profile per game in `profiles/`, and written steps for an agent:
   identify the engine, check the terms and anti-cheat, set borderless mode and UI scale, write the
   profile, ask the owner to test. Mods (BepInEx for Unity, [UEVR](https://github.com/praydog/UEVR) for
   Unreal) are a per-game extra.
7. **Later.** Virtual monitors (needs a virtual display driver), 360-degree layouts, true VR mods.

## Risks

- Delay and stutter are the hard part of streaming. If milestone 1 cannot be made comfortable, stop and tell
  the owner before building on it.
- Several streams share the PC's encoder and the headset's decoders. Find the limit early in milestone 3;
  windows that do not change can be sent less often.
- A four-core PC running game, voice chat, video and capture may stutter. Measure in milestone 1.
- Windows 10: check each capture and encoding API against the installed build.

## For the agent that starts this

- Start with milestone 1. Check API and hardware facts against current documentation; this plan has not been
  tested.
- The headset is already in developer mode. Installing software on the PC, installing the app on the headset
  and accepting terms need the owner's go-ahead.
- Keep personal details (names, addresses, keys, PC names) out of this public repository.
