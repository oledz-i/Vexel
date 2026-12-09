# Vexel

A PS Vita emulator for Xbox Series X|S (Developer Mode), built on Vita3K.

## Features

- **LiveArea home screen**: game bubbles and each game's own LiveArea gate, homebrew included
- **Vita themes and music**: custom Vita themes, and the system music once firmware is installed
- **Library**: SteamGridDB and libretro art, favorites, sorting, game info, and per-game settings
- **Upscaling**: FSR 1 with adjustable sharpness, or bilinear
- **Frame generation**: 30 fps games are shown at 60
- **Easy setup**: games are decrypted and installed when you add them, not at launch
- **Controls**: controller, keyboard and mouse all work

## Getting started

1. Install the `.msix` (and the VCLibs dependency next to it) through the Xbox Device Portal.
2. Open Vexel and pick a folder for your data, an internal or USB drive.
3. Install the PS Vita firmware (`PSVUPDAT.PUP`) from **Settings → Firmware**. You need to dump it yourself.
4. Add your games (folders or `.vpk`) from **Settings → Library → Game folders**. They install in the background.
5. Pick a game, press **A** on its bubble, then **Start**.

**Leaving a game:** hold **View + Menu** for one second.

## Controls

| Where | Action |
|---|---|
| Home | **LB / RB** switch pages, **LT / RT** switch open LiveAreas |
| LiveArea | **A** Start, hold **B** to close |
| In game | Vita buttons map to the Xbox pad, hold **View + Menu** to exit |

## License

GPL-2.0, like Vita3K. Vexel does not include any PlayStation firmware or games.
