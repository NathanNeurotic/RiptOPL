RiptOPL bug-report build, {version}
{underline}

Use this build when RiptOPL will not start, stops on a black screen or freezes in the menu. It is
the same RiptOPL as this release ({build}), built with the field diagnostics on:

- Start-up trace. From the first line of the program up to the video setup, each start-up step is
  printed on screen as a numbered line. If the screen stops changing, the last line is where it
  stopped: photograph it straight away, because after 20 seconds the freeze report below
  replaces the lines with the stage colour. The steps after the video setup are covered by the
  stage colours instead.
- Stage colours. From the video setup on, a start-up that never reaches the menu turns the screen
  one colour for 5 seconds: red (boot folder, memory cards, pad driver), yellow (settings file),
  blue (video, language, theme), cyan (menu setup), white (controller wait), grey (loading the
  settings) or purple (intro, device start-up).
- Freeze and crash reports. If the menu stops drawing for 8 seconds (20 while starting, 60 during
  the intro screen), the screen turns magenta and RIPTOPL-FREEZE.TXT is written to mc0: (mc1: if
  that fails). While starting, the stage colour shows for 5 seconds first, then magenta. Wait
  until the screen turns green or orange before you restart, or no report is written. A crash
  turns the screen dark red and writes RIPTOPL-CRASH.TXT the same way. Green means the file was
  written; orange means neither memory card took it.

The ELF is not compressed, and its program starts 0x80 bytes into the file like a standard ps2sdk
build. That is the layout of a test build that started from uLaunchELF on an MMCE where the
compressed build showed a black screen; this build has not been tried on that console yet, so if it
does not start for you either, say so when you report.

RiptOPL is licensed under the Academic Free License 3.0 (LICENSE; contributors in CREDITS). The ELF
embeds the smb2man driver, built on usmb2 by Ronnie Sahlberg (https://github.com/sahlberg/usmb2),
MIT: its licence and the vendored commit are in licenses/usmb2/.

How to use it
-------------
1. Copy the APP_RIPTOPL-BUGREPORT folder next to your normal APP_RIPTOPL folder (for example to
   mc0:/APP_RIPTOPL-BUGREPORT/ or mmce0:/APP_RIPTOPL-BUGREPORT/), or install APP_RIPTOPL-BUGREPORT.psu
   on a memory card. Keep your normal {elf}. Its first start reads your settings from APP_RIPTOPL
   beside it, once, and never changes that folder.
2. Launch RIPTOPL-BUGREPORT.ELF the way you normally launch RiptOPL. A launcher that browses files
   (uLaunchELF, wLaunchELF) can open it directly. A launcher with a fixed entry (OSDMenu, FMCB,
   PS2BBL) keeps starting RIPTOPL.ELF until you point its entry at RIPTOPL-BUGREPORT.ELF or add one.
3. Do what went wrong before.

If holding START gets past a settings-load freeze, reproduce the freeze without holding START
so the report captures the saved-settings path. If you previously saved settings with the
bug-report build, rename its old APP_RIPTOPL-BUGREPORT folder as a backup and install a fresh
copy beside your normal APP_RIPTOPL folder. This lets the diagnostic build read your current
normal settings. START skips saved settings and the optional title font. Avoid saving during
a START boot, since the running settings are defaults.

What to send
------------
- If it stops while starting: a photo of the screen, showing the numbered lines or the colour.
- RIPTOPL-FREEZE.TXT or RIPTOPL-CRASH.TXT from the memory card, if one was written.
- DIAG.TXT, if you can reach the menu: open Drive Status in the main menu and choose Save
  Diagnostics. To view the four sections, select the first row, then use Left and Right.
  Select again to return to the other controls. The manual report contains all four sections
  and the recent log.
  It goes in the folder RiptOPL keeps its settings in, which Drive Status shows. With
  Debug on in the settings, a launch from an MMCE also saves DIAG.TXT just before the game starts,
  unless the settings folder is on a memory card or an MMCE.
- The version above, how you launch RiptOPL, the device your games are on and what you saw.

Attach them to an issue at {issues} or send them where you asked for help.
