# Third-party notices & credits

This project bundles third-party components for convenience. They are **not**
covered by this repository's MIT license — each remains under its own license
and belongs to its respective authors. Credit and thanks to all of them.

## Emulator cores (`lib/`)
These are open-source console emulator cores, integrated as the emulation seam
for each system. Each keeps the license shipped in its own folder:

| Folder | System | Project |
|---|---|---|
| `lib/nofrendo`  | NES / Famicom      | Nofrendo (Matthew Conte and contributors) |
| `lib/peanut_gb` | Game Boy / Color   | Peanut-GB (deltabeard) |
| `lib/smsplus`   | Sega Master System | SMS Plus (Charles MacDonald and contributors) — see `lib/smsplus/LICENSE` |
| `lib/gwenesis`  | Sega Mega Drive    | Gwenesis (bzhxx and contributors) |

> If you distribute compiled binaries that link these cores, honour the
> obligations of their licenses (some are GPL/copyleft).

## Bundled homebrew ROMs (`games_legal/`)
Included only because they are **freely distributable homebrew / public-domain**
titles. Rights belong to their authors:

- **Tobu Tobu Girl** (`TobuTobuGirl.gb`) — © Simon Larsen, released freely.
- **µCity** (`uCity.gbc`, `uCity_DMG.gbc`) — © Antonio Niño Díaz (AntonioND),
  open-source city-builder for Game Boy Color.
- **NES demoscene / homebrew** (`*.nes`) — various authors; classic PD/homebrew
  demos (RasterBar, FlameAndMotion, Stars, SackOfFlour, etc.).

No commercial or copyrighted game ROMs are included in this repository.

## Libraries pulled at build time (PlatformIO)
See `platformio.ini` — e.g. **GFX Library for Arduino** (moononournation) and
the ESP32 Arduino core, each under its own license.
