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

0. **Measure mode.** Measure the length of a real slat on a surface without touching it. A headset test follows
   each step:
   - 0a. The app starts in passthrough and shows a line of text.
   - 0b. Show the camera image and the depth, with permissions handled.
   - 0c. Find the surface and the object at the centre of view, and draw a line from A to B over it: a dot at
     each end, and the length in cm (one decimal) with its uncertainty. Orange while the value still changes,
     green when it is stable. Starts by itself. If there are no clear ends, say so; never show a guess as a
     result. The length comes from comparing the two colour cameras; the depth map is centimetres off, so it
     only finds roughly where the surface is. Longest piece: 120 cm, within 1.5 cm.
   - 0c+. Point with a controller: the trigger picks the smallest shape around the point, A/X takes the next larger
     one (tile, row of tiles, wall panel), B/Y the next smaller, like "enlarge selection" in a code editor.
     Next: hold the trigger and trace loosely around an object, so only edges near the trace count.
   - 0c++. Measure a gap, such as between two ceiling battens: the distance comes from the wood beside the gap,
     not from what lies behind it. The ends of the gap may be out of view. Accuracy comes before everything below.
   - 0c-plate. Measure from the end of an installed ceiling plate to the wall, at both ends of the plate: this is what
     the owner needs, battens in between are background. The plate's front is the known plane (its height is learnt as
     for battens); the wall is a second plane, and the line where both would meet is the far end, also when the last
     strip of ceiling is dark or open. White plate against white wall: expect faint edges. Start from a recording of a
     real plate end and wall, and say so when either end is not clear.
   - 0c-fit. The target of all this: the owner slots a virtual plate into the last installed one, and the app cuts it off
     at the wall and says what size to saw, measured at both ends since walls are crooked. Aim: within 5 mm, to be
     proven with a tape on a real plate. When it is less sure than that, it says so instead of giving a size. It uses
     the plate edge and wall of 0c-plate and the plate's sizes and lip from milestone 9.
   - 0d. Pinch and hold (about 0.5 s) starts measuring, pinching again saves. The saved value stays in place
     while walking around. No controller needed.
   - 0e. Test screen: the owner enters the real length, the app takes 20 measurements from different angles
     and shows the average error, the spread and the worst miss.

   Camera images are never saved or uploaded unless the owner asks.
   Done when the owner accepts the errors that 0e shows.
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
8. **Room scan.** Measure a whole room to about 1 cm: the headset's own room scan for the rough shape, the edges
   that matter measured with both cameras while walking around. Whether 1 cm is reachable is not known yet.
9. **Virtual objects.** In this order:
   - Load objects with known sizes, starting with a ceiling plate (1200 x 600 x 12 mm according to the shop,
     tongue and groove; measure the visible size and the lip on a real one). An object has a visible face and, per
     side, a lip, a groove or a plain edge, each with its depth.
   - Set a surface's material: "this ceiling is these plates, lip this way". The app then looks for one known grid
     of joints instead of any outline, so a few visible joints place every plate, also where edges are faint or
     hidden. The known plate size also checks the distance between the cameras and the ceiling. Cut plates and
     small gaps between plates break the grid, so what it sees wins over what the grid predicts, and it says which
     plates it saw and which it only expects. The owner's ceilings are not perfectly lined up and 1 cm off is fine,
     so the grid bends with the real joints.
   - Fit a plate: place it against one that is installed; the app shows the cut line and how much to saw off.
     The cut is only as exact as the measured gap. The new plate's lip slides into the installed one (or the other
     way round), so the app counts from the visible joint, adds the lip, leaves the wanted slack at the wall, and
     says which side to saw: never the one that has to slide in. Walls are crooked: it measures the gap at both
     ends of the plate, so the saw line can run at a slant.
   - A picker: choose an object from a menu in the headset and point where it goes. Each object knows what it snaps
     to: a ceiling plate to the ceiling and into the lip of the plate beside it, a stool to the floor. The plate comes
     first; other objects use the same tool.
   - Recognise the loaded objects in the room.
   - Chairs, stools and other things, to decorate a space virtually.
10. **Video while measuring.** A movie or YouTube beside the work in passthrough while Measure mode runs. Measuring
   stays reliable first; both together may be too much for the headset, so test that early.

## Risks

- Delay and stutter are the hard part of streaming. If milestone 1 cannot be made comfortable, stop and tell
  the owner before building on it.
- Several streams share the PC's encoder and the headset's decoders. Find the limit early in milestone 3;
  windows that do not change can be sent less often.
- A four-core PC running game, voice chat, video and capture may stutter. Measure in milestone 1.
- Windows 10: check each capture and encoding API against the installed build.

## For the agent that starts this

- Start with milestone 0. Check API and hardware facts against current documentation; this plan has not been
  tested.
- The headset is already in developer mode. Installing software on the PC, installing the app on the headset
  and accepting terms need the owner's go-ahead.
- Keep personal details (names, addresses, keys, PC names) out of this public repository.
