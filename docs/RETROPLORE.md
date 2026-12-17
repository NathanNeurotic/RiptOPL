# retrOPLore external cores

Put the packed `retrOPLore.elf` in the `RETROPLORE/` folder on the first USB volume, a memory card, or the mounted OPL data partition for APA games. For SMB games, use the first USB volume or a memory card. The [rolling download](https://github.com/NathanNeurotic/retrOPLore/releases/tag/rolling) also offers a separate USB test kit. The two legacy cores and their default runtime modules are built into the packed ELF.

In the game's compatibility settings, choose **retrOPLore 093** or **retrOPLore 093plus** under Loader Core. Open **retrOPLore settings** to select its compatibility modes and edit optional arguments. Returning to the OPL or Neutrino choice preserves each loader's saved settings. The global defaults keep their existing OPL and Neutrino choices.

| Source | Launch behavior |
| --- | --- |
| First USB volume | Sends `-bsd=usb` and the game path. Split USBExtreme games also get `-ul`. The loader requires contiguous files. |
| Internal APA/HDLoader | Sends `-bsd=ata -dvd=hdl:<partition>`. Uses the game's APA partition. |
| SMBv1 | Sends the configured share, resolved server IPv4 address, credentials, and the PS2's active IPv4 settings. Use a short install path and short share values to stay within the PS2 argument budget. |

Use uncompressed ISOs or supported USBExtreme parts. On an unsupported format or missing installation, the launch stops in the menu. The external ELF is read using the existing mount, then the IOP is reset so retrOPLore can start its own drivers.

The settings page stores legacy modes separately. Mode 7 uses high module storage. Mode 8 hides DEV9 on 093. Add optional switches such as `-dbc`, `-logo` (093plus), `-exit=Browser`, `-mc0=mass0:/VMC/GAME_0.bin`, or `-gsm=...` as needed. Double-quote an argument value that contains spaces. Core choice, game path, backend, and compatibility mode digits come from the frontend. The existing RiptOPL GSM, cheat, controller emulation, and VMC settings belong to their own launch paths. Use the [retrOPLore CLI reference](https://nathanneurotic.github.io/retrOPLore/cli.html) for argument syntax and limits.
