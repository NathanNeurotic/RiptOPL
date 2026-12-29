# Fresh-start defaults

These defaults describe this C++/ps2build repository when no saved master
configuration is loaded. Updating the ELF does not reset saved settings. A new
installation folder can still discover settings on another device. For every
Settings row, the page it is on and the key it is saved under, see
[Where every setting lives](SETTINGS.md).

| Setting | Fresh default | Where to change it |
| --- | --- | --- |
| Menu aspect ratio | 4:3; Widescreen off | Settings → Display → Screen |
| Menu video mode | Auto | Settings → Display → Screen |
| Theme | Built-in `<OPL>` | Settings → Theme & Artwork → Theme → Theme |
| Theme View | Default (List for `<OPL>`); Coverflow (3), Coverflow (5), PSBBN Flow, Grid and Grid (7x2) are optional views | Settings → Theme & Artwork → Theme → Theme View, or hold L3 |
| Library | Pages (All Games List off) | Settings → Library → Lists → Library |
| Alternate Background | Off (the theme's `default=` background) | Settings → Theme & Artwork → Background → Alternate Background |
| Boot Theme Wait | Off (0 s: the menu opens without waiting for the saved theme) | Settings → Theme & Artwork → Theme → Boot Theme Wait |
| Ambient Effects | On (24-second crystal light loop and 0.7-second launch convergence) | Settings → Theme & Artwork → Background → Ambient Effects |
| Selection: Colored, Cursor, Highlight | All on (the original selected-row look) | Settings → Theme & Artwork → Theme |
| Cover and disc artwork | On | Settings → Theme & Artwork → Artwork |
| Per-game background art | On | Settings → Theme & Artwork → Artwork |
| Notifications | On | Settings → Display → Text |
| PS2 logo | On | Settings → PS2 Games → Starting |
| Sound effects, boot sound, background music | Off; stored volume 90 | Settings → Sound |
| Controller Vibration in Menus | Off | Settings → Controller |
| Remember last played | Off | Settings → Library → Start-up |
| Exit To (main menu's Exit) | OSDSYS (With Update) (the console's own exit) | Settings → System → General |
| Network Connectivity | Off (no network adapter or network games until you choose Manual or Auto) | Settings → Devices → Start modes |
| SMB Version | SMB2/3 (a settings file from before this row counts as SMBv1) | Settings → Network |
| Online Play (UDPFS) | Off (UDPFS games on the `<OPL>` core find no network adapter) | Settings → Network → Server, while Protocol is UDPFS |
| UDPFS server | 0.0.0.0 (the first server to answer) | Settings → Network, while Protocol is UDPFS |
| NFS Export, NFS Writes | `/`, and Off (read only) | Settings → Network, while Protocol is NFS |
| Ember Export | Empty (Ember games come from the NFS Export) | Settings → Network, while Protocol is NFS |
| Ember Share | Empty (Ember games come from the Share) | Settings → Network, while Protocol is SMB |
| Create VMC on First Launch | Off | Settings → PS2 Games → Starting |
| All Games List | Off | Settings → Library → Lists |
| Show Hidden Games | Off | Settings → Library → Lists |
| Sort Games | A to Z (an out-of-range saved value also reads as A to Z) | Settings → Library → Lists |
| Button Glyphs | White on a fresh install, so every screen's button pictures match. A saved choice, Theme included (the theme's own glyphs, or its `glyph_set` key), is kept | Settings → Theme & Artwork → Theme → Button Glyphs |
| List Title and Description | Theme (as the theme shows them, or its `list_cfg_text` key) | Settings → Theme & Artwork → Theme → List Title and Description |
| Clock | Off | Settings → Theme & Artwork → Theme → Clock |
| Console Temperature | Off | Settings → Theme & Artwork → Theme → Console Temperature |
| GameID barcode | PS1 half On, PS2 half Off (shown as *On (POPSTARTER only)*) | Settings → Display → Screen |
| Send GameID on Launch (MMCE) | Both: a PS2 game's start tells an SD2PSX or MemCard PRO2 in either slot which game it is, so the card switches to that game's memory card. A slot with no MMCE is skipped. A saved choice is kept | Settings → Devices → Start modes → MMCE Settings |
| Ember GameID to MMCE | Off (an Ember start leaves the MMCE card as it is) | Settings → PS1 Games → Ember |
| Ember IGR Path | Empty (Exit Game goes to the PS2 browser, unless Ember's own `settings.txt` names a program) | Settings → PS1 Games → Ember |
| The other Ember rows | Default (RiptOPL writes nothing to Ember's `settings.txt`) | Settings → PS1 Games → Ember |

Background music still needs a playable configured/default track. An enabled
setting alone does not supply music. Storage discovery and saved configuration
can affect the active presentation after initial defaults are applied.

To use the widescreen/carousel presentation, select **Widescreen: On** under **Settings → Display → Screen** and
**Theme View: Coverflow (3)** or **Coverflow (5)** under **Settings → Theme & Artwork → Theme** (theme `<OPL>`), apply, and save.
Coverflow supports both 4:3 and 16:9; selecting it does not toggle widescreen.
The 720p and 1080i video modes are always drawn as 16:9, whatever the Widescreen setting.
The carousel starts with three covers, Large center scale (45), 200 ms animation and
side-cover dimming off. L1/R1 page moves animate only when selection changes,
including wraps; flat list themes keep their existing page behavior.

For the PSBBN Definitive Project Game Collection look, choose **Theme View: PSBBN Flow** on the same
page, apply and save. It uses the colour picker's palette and its own fixed perspective layout and
25-frame glide; the Coverflow count, scale, animation and dimming settings do not apply to it. See
[PSBBN Flow](THEME_ENGINE.md#psbbn-flow) for artwork and authoring details.

Existing `settings_riptopl.cfg` values override fresh defaults. The legacy
`conf_riptopl.cfg` can also be migrated. Inspect the active configuration location
before diagnosing a different appearance as a failed update; preserve settings
and saves instead of deleting them to force a reset.

Menu video settings do not force the same video mode in games. **Triangle + Cross**
at boot selects the explicit 480p menu-recovery override; **Triangle + Circle**
selects Auto/interlaced recovery. Use the override suitable for the connected display.

Implementation references: [settings table](../src/core/settings.cpp),
[configuration loading](../src/app/settingsio.cpp),
[initial theme](../src/gfx/themes.cpp), [theme catalog](../include/themecatalog.h),
and [carousel tuning](../src/gfx/coverflow.cpp).

These match the original Open-PS2-Loader's fresh-start defaults (4:3, audio and
menu rumble off, center scale 45). Saved settings are untouched, so an existing
installation keeps its own choices.
