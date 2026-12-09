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

- **Steam** version of *Dark Souls II: Scholar of the First Sin*, **1.03**, 64-bit.
  The DLL checks the SHA-256 of `DarkSoulsII.exe` at startup and does nothing on any other
  build (it writes a note to `EstusExpress.log`).
- Needs a DLL loader that loads files from `Game\dllMods` (the **LazyLoader** that
  ships with common SotFS mod setups).

## Install

1. Download `EstusExpress.zip` from the [latest release](../../releases/latest) or from [Nexus Mods](https://www.nexusmods.com/darksouls2/mods/1859).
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

The game keeps the equipped quick-item ids in a 10-entry list and the selected index in one
byte. After the stock D-pad cycle has been confirmed during your hold, the DLL writes that one
byte to point at the first equipped item and verifies the game kept it. See
`tools/estus_express.cpp` for the memory layout (offsets are for the verified 1.03 build only).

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
