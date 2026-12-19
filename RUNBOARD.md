# Runboard build of mGBA

This is mGBA 0.10.5 with Runboard built in: live run tracking on https://runboard.tgc-server.com (first supported game: Pokémon Emerald Kaizo, multi-player Nuzlocke runs).
It is not an official mGBA release. mGBA is by Jeffrey Pfau and contributors: https://mgba.io

## What is different from mGBA 0.10.5

- **Runboard menu and join window.** On first launch it asks for a room code. After that, starting
  Pokémon Emerald connects your run to the room's dashboard. There is no script to load.
- **Encrypted live link.** A persistent WebSocket over TLS to the tracker server
  (`src/platform/qt/scripting/TrackerLink.cpp`), exposed to scripts as the global `link`
  (`src/script/link.c`). Unencrypted links are refused except to this computer.
- **Tracker logic is fetched from the server** over HTTPS when a game starts and kept as an offline
  copy (`src/platform/qt/TrackerController.cpp`). It runs in mGBA's scripting engine.
- **`--script FILE`** loads a script when the first game starts.
- **mGBA's own updater is off**, so this build is never replaced by an official one.

## License

Mozilla Public License 2.0, the same as mGBA. See `LICENSE`.
