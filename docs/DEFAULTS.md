# Fresh-start defaults

These defaults describe this C++/ps2build repository when no saved master
configuration is loaded. Updating the ELF does not reset saved settings. A new
installation folder can still discover settings on another device. For every
Settings row, the page it is on and the key it is saved under, see
[Where every setting lives](SETTINGS.md).

| Setting | Fresh default | Where to change it |
| --- | --- | --- |
| Menu aspect ratio | 4:3; Widescreen off | Settings → Interface |
| Menu video mode | Auto | Settings → Interface |
| Theme | Built-in `<OPL>` | Settings → Theme Settings → Theme |
| Theme View | Default (List for `<OPL>`); Coverflow (3), Coverflow (5), PSBBN Flow, Grid and Grid (7x2) are optional views | Settings → Theme Settings → Theme View, or hold L3 |
| Library | Pages (All Games List off) | Settings → Interface → Library, or Game Sources → All Games List |
| Alternate Background | Off (the theme's `default=` background) | Settings → Theme Settings → Alternate Background |
| Boot Theme Wait | Off (0 s: the menu opens without waiting for the saved theme) | Settings → Theme Settings → Boot Theme Wait |
| Ambient Effects | On (24-second crystal light loop and 0.7-second launch convergence) | Settings → Theme Settings → Ambient Effects |
| Selection: Colored, Cursor, Highlight | All on (the original selected-row look) | Settings → Theme Settings |
| Cover and disc artwork | On | Settings → Theme Settings |
| PS1 Art Naming | GameID; File/Folder Name and Both are optional (Both may populate artwork more slowly) | Settings → Theme Settings → PS1 Art Naming |
| Per-game background art | On | Settings → Theme Settings |
| Notifications | On | Settings → Interface |
| PS2 logo | On | Settings → Game Launching |
| Sound effects, boot sound, background music | Off; stored volume 90 | Settings → Audio Settings |
| Controller Vibration in Menus | Off | Settings → Controller Settings |
| Remember last played | Off | Settings → General & System |
| Exit To (main menu's Exit) | OSDSYS (With Update) (the console's own exit) | Settings → General & System |
| Network Connectivity | Off (no network adapter or network games until you choose Manual or Auto) | Settings → Game Sources |
| SMB Version | SMB2/3 (a settings file from before this row counts as SMBv1) | Settings → Network |
| NFS Export, NFS Writes | `/`, and Off (read only) | Settings → Network, while Protocol is NFS |
| Ember Export | Empty (Ember games come from the NFS Export) | Settings → Network, while Protocol is NFS |
| Ember Share | Empty (Ember games come from the Share) | Settings → Network, while Protocol is SMB |
| Automatic VMC creation | Off | Settings → Game Launching |
| All Games List | Off | Settings → Game Sources |
| Show Hidden Games | Off | Settings → Library → Lists |
| Sort Games | A to Z (an out-of-range saved value also reads as A to Z) | Settings → Interface |
| Button Glyphs | White on a fresh install, so every screen's button pictures match. A saved choice, Theme included (the theme's own glyphs, or its `glyph_set` key), is kept | Settings → Theme Settings → Button Glyphs |
| List Title and Description | Theme (as the theme shows them, or its `list_cfg_text` key) | Settings → Theme Settings → List Title and Description |
| Clock | Off | Settings → Theme Settings → Clock |
| Console Temperature | Off | Settings → Theme Settings → Console Temperature |
| GameID barcode | PS1 half On, PS2 half Off (shown as *On (POPSTARTER only)*) | Settings → Interface |

Background music still needs a playable configured/default track. An enabled
setting alone does not supply music. Storage discovery and saved configuration
can affect the active presentation after initial defaults are applied.

To use the widescreen/carousel presentation, select **Widescreen: On** under **Settings → Interface** and
**Theme View: Coverflow (3)** or **Coverflow (5)** under **Settings → Theme Settings** (theme `<OPL>`), apply, and save.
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
