# quest-deck

Play PC games on a Quest 3 in pseudo-VR, with Discord, a browser and other windows placed around or over
the game, while using a normal mouse and keyboard.

So far there is a headset app that measures the object you look or point at with both
colour cameras, in passthrough. Its accuracy is not proven yet. The plan is in [PLAN.md](PLAN.md), where
the work stands in [NOTES.md](NOTES.md).

`sh quest/build.sh` (Git Bash) builds the headset app. It expects a folder with the Android SDK and NDK, a
JDK, the OpenXR loader and an `env.sh` that puts them on the path; `QUEST_DECK_TOOLS` names that folder.
