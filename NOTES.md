# Where we left off

State of the work, for continuing on another device or in a new session. Rewrite this file when the state changes;
the plan itself is in [PLAN.md](PLAN.md).

## State

Milestone 0 (Measure mode), branch `measure-mode`. Steps 0a and 0b work; 0c works in part; 0d and 0e are not started.

- **The real goal:** measure from the end of an installed ceiling plate to the wall, then slot in a virtual plate that
  the app cuts off at the wall and sizes within 5 mm (0c-plate and 0c-fit). Battens are only background.
- **Checked by the owner with a tape:** tiles of 15 cm gave 15.0 x 14.9, a round stool of 33.5 cm gave 33.2, a door was
  2 cm off in height and a bit over 1 cm in width.
- **Newest version, not tried live yet:** gaps are measured without tilting the head. The app compares left camera
  images from two moments while the head moves, and learns the ceiling height and the batten thickness.
- **On a recording of a real ceiling:** about 26 cm where the tape reads about 25, and about 8.7 for about 9, not at
  exactly the same spots. Very close up (0.2 to 0.5 m) it often fails. A narrow gap needs a wide one measured first.
  5 mm is not proven.
- The simulated scenes and the calibration tests pass.

## Next

1. Try the newest version live on a ceiling gap.
2. Record the end of an installed plate and the wall, at both ends of the plate, with a tape in view. Also the lip of a
   loose plate with the tape: its size is not known yet.
3. Build 0c-plate from that recording, then 0c-fit and the picker (milestone 9).

## Set up another PC

The scripts are written for Windows with Git Bash. Put the tools in one folder and point `QUEST_DECK_TOOLS` at it
(default `D:/quest-deck-tools`):

- `android-sdk/`: platform 34, build-tools 37.0.0, platform-tools, CMake (with Ninja), NDK r30
- `jdk/`
- `openxr/`: the Khronos OpenXR loader for Android 1.1.67, unpacked (its `prefab/` folder inside)
- `env.sh`: sets `JAVA_HOME`, `ANDROID_HOME` and `ANDROID_NDK_HOME`, and puts the JDK, adb, CMake and the build-tools
  on the `PATH`
- g++ with C++20 on the `PATH`, for the tests only

Each PC makes its own debug key. An app signed with another PC's key must be uninstalled from the headset before the
new one installs; that also clears its permissions.

    sh quest/build.sh                 # builds questdeck.apk in <tools>/out/quest
    adb install -r <tools>/out/quest/questdeck.apk
    adb shell am start -n dev.questdeck.app/android.app.NativeActivity
    adb logcat -d -s questdeck AndroidRuntime DEBUG
    sh quest/test/run.sh              # simulated scenes; also: run.sh calibrate, run.sh <scene> <variant 0-7>

## Using it

- Trigger: the smallest clear shape at the ray. A/X: the next larger, B/Y: the next smaller. Grip: the gap at the ray.
- `am start … --ez photo true` saves camera photos on a trigger press, `--ez record true` records about a minute
  (150 image pairs, 916 MB) from the first press, in the app's private `files` folder. Only when the owner asks. The
  images show someone's home: never commit or upload them, and delete them after use.
- `quest/test/replay.cpp` measures a recording again on the PC; compile it with `measurer.cpp`, `measure.cpp` and `calibrate.cpp`.
  Recordings are not in this repository and stay on the PC they were copied to.

## Facts that cost time to find

- The headset's depth map is 15 to 67 mm off at 0.5 m, unevenly. It finds a surface, it does not measure.
- The left camera's calibration holds. The right camera's is a few pixels off and changes from day to day (1 pixel is
  1.7 % at 1.3 m), so `calibrate.cpp` finds it while the wearer moves.
- A gap whose edges run along the line between the two cameras cannot be measured from one image pair.
- Seen at an angle, a batten's lit side merges with its front, which shifts the edge by its thickness times the slope.
