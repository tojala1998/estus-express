# Estus Express

![Estus Express: hold D-pad down to snap to your first quick item](docs/thumbnail.png)

Hold **D-pad down** in Dark Souls II: Scholar of the First Sin and your selection jumps
straight to your **first equipped quick item** (your Estus), like Elden Ring. A normal tap
still cycles items exactly as the stock game does. Nothing is used automatically.

- Works with a real controller; reads input from the game's own XInput provider, so
  Steam Input mappings are untouched and no keyboard is emulated.
- The hold delay is adjustable (default 500 ms) from an in-game settings window (**F9**)
  or from `EstusExpress.ini`.
- Only acts while you are in the world: ignored in menus, loading screens and when the
  character changes.

> **Offline use only.** This mod is not certified for official multiplayer. Play offline
> and back up your save before trying any mod.

## Compatibility

- *Dark Souls II: Scholar of the First Sin*, 64-bit (`DarkSoulsII.exe`). **Tested on the
  Steam 1.03 build only.**
- It does not depend on a version number or file hash. At startup it reads the game's own
  code to find the quick-item layout, and it only acts once every check passes. If the game
  doesn't match what it expects (another build, a big patch), it does nothing and writes a
  note to `EstusExpress.log`. It cannot damage anything that way, but it also won't work, so
  please report builds where the log says it couldn't find the layout.
- The original 32-bit Dark Souls II is not supported.
- Needs a DLL loader that loads files from `Game\dllMods` (the **LazyLoader** that
  ships with common SotFS mod setups).

## Install

1. Download `EstusExpress-vX.Y.Z.zip` from the [latest release](../../releases/latest) or from [Nexus Mods](https://www.nexusmods.com/darksouls2/mods/1859).
2. Copy `EstusExpress.dll` and `EstusExpress.ini` into the game's `Game\dllMods` folder
   (next to `DarkSoulsII.exe`, inside `Game`).
3. Start the game (offline) and load your character.

To uninstall, delete those two files (and `EstusExpress.log` if you like).

## Settings

Press **F9** in game to open the settings window: tick or untick the feature, type a delay
in milliseconds (150 to 2000) and press Apply (or Enter). Changes take effect immediately and
are saved to `EstusExpress.ini`. Esc or F9 closes the window.

`EstusExpress.ini` (next to the DLL):

| Key | Default | Meaning |
|---|---|---|
| `Enabled` | `true` | Master switch. |
| `HoldDurationMs` | `500` | How long to hold D-pad down before it jumps to the first item (150 to 2000). |
| `MenuKey` | `F9` | Key that opens the settings window (`F1` to `F12`). **Leave it empty to disable the menu.** |
| `DebugKeyboardDown` | `false` | Testing aid: lets the keyboard arrows stand in for the D-pad. |

## How it works

The game keeps the equipped quick items in a 10-slot table and the selected slot in one byte.
The DLL finds both by scanning the game's own code for the methods that cycle and read them
(no hashes, no fixed addresses), cross-checks the result, then waits until you are in the
world. After the stock D-pad cycle has been confirmed during your hold, it writes that one
byte to point at the first equipped item and verifies the game kept it. See
`tools/estus_express.cpp` for the details.

## Build

Requires Visual Studio 2022 (MSVC) and CMake.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The DLL is `build\Release\EstusExpress.dll`.

## Links

- Nexus Mods: https://www.nexusmods.com/darksouls2/mods/1859
- Releases: https://github.com/tojala1998/estus-express/releases

## License

MIT. Not affiliated with or endorsed by FromSoftware or Bandai Namco.
