LPZ Framegen v2.0 by [Lilpez](https://github.com/Lilpez/LPZ-Framegen), ported to **PPSA01547** and game version **01.003.001**. Unofficial: please don't report problems with it upstream.

> **Tested on one console so far:** PPSA01547 01.003.001, PS5 Fat, firmware 9.00, SDR, Lossless generator, short sessions, the latest one next to Leonida Enhanced Edition. XRS, MihawkGen, HDR, other firmwares and `lpz_framegen_1002.elf` have not been tested. Use a save you can lose and no other mods.

### Which file

| File | Game version | Title IDs |
| --- | --- | --- |
| `lpz_framegen.elf` | **01.003.001** | PPSA01547, PPSA38500, PPSA29660 |
| `lpz_framegen_1002.elf` | **01.002.001** | PPSA01547, PPSA38500, PPSA29660 |

Load only one of them. See the version on the PS5 under Options > Information. Base PS5 only, no PS5 Pro.

### Install

It works next to Leonida Enhanced Edition and updates itself when it is installed from this fork's Payload Manager source: see [Automatic updates](https://github.com/NRXM/LPZ-Framegen-PPSA01547#automatic-updates) and [Together with Leonida Enhanced Edition](https://github.com/NRXM/LPZ-Framegen-PPSA01547#together-with-leonida-enhanced-edition).

To replace a version that is already loaded, restart the PS5 first.

1. Load kstuff and elfldr, then the ELF (for example with PS5 Payload Manager).
2. Start the game afterwards. "60 FPS on" appears when it works.
3. If it doesn't, open `http://<PS5 IP>:7979/log` and copy the text.

### Not available on 01.003.001

Turning the vignette off, field of view, and native 1440p / 1080p output. Their addresses are not known yet; the menu rows are grey.

### Credits

Lilpez (LPZ Framegen), Booskazed (01.003.001 addresses, upstream issue 127), ViceTuner (01.003.001 build profile). GPL-3.0-or-later; both files were built by GitHub Actions from the source of this tag.
