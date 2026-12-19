# Runboard build of mGBA

This is mGBA 0.10.5 with Runboard built in: live run tracking on https://runboard.tgc-server.com (first supported game: Pokémon Emerald Kaizo, multi-player Nuzlocke runs).
It is not an official mGBA release. mGBA is by Jeffrey Pfau and contributors: https://mgba.io

## What is different from mGBA 0.10.5

- **Runboard menu and join window.** On first launch it asks for a room code. After that, starting
  Pokémon Emerald connects your run to the room's dashboard. There is no script to load.
- **Encrypted live link.** A persistent WebSocket over TLS to the tracker server
  (`src/platform/qt/scripting/TrackerLink.cpp`), exposed to scripts as the global `link`
  (`src/script/link.c`). Unencrypted links are refused except to this computer.
- **Built-in tracker.** The tracker is native C++ (`src/platform/qt/TrackerController.cpp`): it reads the game's
  memory a few times a second and sends changes to the room. It asks the server only where to connect
  (`/r/<code>/link.json`); no code is downloaded and no script runs.
- **`--script FILE`** loads a script when the first game starts.
- **mGBA's own updater is off**, so this build is never replaced by an official one.

## License

Mozilla Public License 2.0, the same as mGBA. See `LICENSE`.
