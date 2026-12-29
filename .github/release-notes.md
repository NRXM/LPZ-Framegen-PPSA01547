LPZ Framegen v2.0 by [Lilpez](https://github.com/Lilpez/LPZ-Framegen), ported to **PPSA01547** and game version **01.003.001**. Unofficial: please don't report problems with it upstream.

> **Not yet tested on a console.** It was only checked on a PC (emulated routines, simulated game memory). Use a save you can lose and no other mods.

### Which file

| File | Game version | Title IDs |
| --- | --- | --- |
| `lpz_framegen.elf` | **01.003.001** | PPSA01547, PPSA38500, PPSA29660 |
| `lpz_framegen_1002.elf` | **01.002.001** | PPSA01547, PPSA38500, PPSA29660 |

Load only one of them. See the version on the PS5 under Options > Information. Base PS5 only, no PS5 Pro.

### Install

To replace a version that is already loaded, restart the PS5 first.

1. Load kstuff and elfldr, then the ELF (for example with PS5 Payload Manager).
2. Start the game afterwards. "60 FPS on" appears when it works.
3. If it doesn't, keep the message and `/data/lpz/LPZ_LOG.txt`.

### Not available on 01.003.001

Turning the vignette off, field of view, and native 1440p / 1080p output. Their addresses are not known yet; the menu rows are grey.

### Credits

Lilpez (LPZ Framegen), Booskazed (01.003.001 addresses, upstream issue 127), ViceTuner (01.003.001 build profile). GPL-3.0-or-later; both files were built by GitHub Actions from the source of this tag.
