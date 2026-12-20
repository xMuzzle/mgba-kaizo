# Runboard build of mGBA

This is mGBA 0.10.5 with Runboard built in: live run tracking on https://runboard.tgc-server.com (first supported game: Pokémon Emerald Kaizo, multi-player Nuzlocke runs).
It is not an official mGBA release. mGBA is by Jeffrey Pfau and contributors: https://mgba.io

## What is different from mGBA 0.10.5

- **Runboard menu and join window.** On first launch it asks for your name and a room code. The name is what the board shows; a new game is started under it. After that, starting
  Pokémon Emerald connects your run to the room's dashboard. There is no script to load.
- **Encrypted live link.** A persistent WebSocket over TLS to the tracker server
  (`src/platform/qt/scripting/TrackerLink.cpp`), exposed to scripts as the global `link`
  (`src/script/link.c`). Unencrypted links are refused except to this computer.
- **Signed tracker, updated without a new build.** When a game starts the emulator fetches the tracker
  (`/tracker.lua`) and its signature (`/tracker.sig`) from the server and runs it only if the Ed25519 signature
  matches the public key compiled into `src/platform/qt/TrackerController.cpp`. The private key is not on the
  server. A verified copy is kept for when the server cannot be reached, and an older version than one already
  seen is refused. Needs OpenSSL at build time.
  The server also announces the published version over the live link; when it is newer than the running
  tracker the emulator fetches, verifies and swaps it in while the game keeps running.
- **Screen sharing.** While someone in the room has the dashboard open, the emulator sends the game picture
  (PNG, about ten a second, only when it changes) over a second encrypted link. Nothing is sent when nobody is
  watching. Off switch: Runboard menu, "Share my screen with the room".
- **Built-in fallback tracker.** If no tracker can be fetched and verified, a native C++ tracker in the same file
  reports instead. It cannot be updated without a new build.
- **`--script FILE`** loads a script when the first game starts.
- **mGBA's own updater is off**, so this build is never replaced by an official one.

## License

Mozilla Public License 2.0, the same as mGBA. See `LICENSE`.
