# Neutrino Core (External Loader)

This fork can hand a game off to an **external [Neutrino](https://github.com/ps2max32/neutrino) ELF**
instead of OPL's built-in EE core, on a **per-game** basis. This is useful for titles that
boot better under Neutrino, or for users who prefer Neutrino's loader and its launch flags.

> The core selector and the launch-args fields described here are specific to this fork.

## Physical discs

The Start menu's **Launch Disc** continues to launch with the native PS2 route.
Choose **Launch Disc with Neutrino** to select **Neutrino** for original PS2 CDs
and DVDs or **Neutrino (ESR)** for an ESR-patched DVD. The selection applies to
that launch only. The separate RetroAchievements disc entry and disc launches
requested through launch arguments continue to use the native disc path.

Neutrino uses the existing installation search and its own optical drive:
`-bsd=no -dvd=no -elf=auto` for originals, or `-bsd=no -dvd=esr -elf=auto`
for ESR. The resolved runtime's working directory is passed automatically.
Global video/GSM and optical-safe arguments (`-gsm=`, `-gc=`, `-dbc`, and
`-logo` on original discs only) are forwarded. Other active extra arguments,
including image/backing-store, VMC, HDD, custom ELF/config/working-directory,
quick boot and ELF argument tails, are refused rather than allowed to replace
the selected disc mode. Disabled options are ignored.

The ESR route does not use the PS2 logo or require the native disc boot-file
probe. A DVD-Video report is only a media-type gate, not proof of ESR patching;
choose ESR only for a known ESR-patched disc. Native still rejects DVD-Video.

Original-disc compatibility is being tracked in
[Neutrino #206](https://github.com/ps2max32/neutrino/issues/206). ESR requires a
complete runtime incorporating [Neutrino PR #263](https://github.com/ps2max32/neutrino/pull/263)
(AllowDVDV, BIOS disc-type hook and corrected IOP memory scan). It was open
when this feature was written; [v1.9.0-beta4](https://github.com/ps2max32/neutrino/releases/tag/v1.9.0-beta4)
is the first release with it, so standard kits built from beta4 or a later
release carry it. Both optical routes need readable system and
compatibility configs. The ESR config must list the three module files in load
order, and they must be readable and nonempty: `allowdvdv.irx`,
`cdvdman_esr1.irx`, `cdvdman_esr2.irx`. File presence cannot certify their
revision. Use the complete corrected upstream build, not a mixture of old
and new modules. General ESR compatibility is still tracked in
[Neutrino #12](https://github.com/ps2max32/neutrino/issues/12).
Standard kits continue to use published upstream builds; NULD/RA kit
compatibility must be verified separately. No experimental archive is
silently substituted.

The original-disc path can send an MMCE GameID notification when the disc ID
is available and **Send GameID on Launch** (Both by default) is enabled for a
slot. Unavailable or VMC-assigned cards are skipped, and so is a card that
holds Neutrino on its `mcN:` side. ESR does not know the GameID until
Neutrino initializes the disc.
Native controller emulation, RA tracking, per-game VMCs and cheats are not
promised on these new paths. Physical-console validation is required.

## Credit and licence

**[Neutrino](https://github.com/ps2max32/neutrino) is created by [rickgaiser](https://github.com/rickgaiser)** — a *"Small, Fast and Modular
PS2 Device Emulator"*. Home: <https://github.com/ps2max32/neutrino>.

The RiptOPL release package
bundles the newest published archive, including named betas and the moving development build,
with its GitHub SHA-256 verified at packaging time. It ships under [Neutrino](https://github.com/ps2max32/neutrino)'s
**AFL-3.0** licence. We add one file to that folder — `config/bsd-udpfsbd.toml`, because
Neutrino ships `udpfs_bd.irx` without a matching `-bsd` token and RiptOPL launches UDPFS as
`-bsd=udpfsbd`. Neutrino v1.9.0-beta6 removed `config/i_dev9_hidden.toml` in favour of
`dev9_use = "net"`, so `tools/package_edition.py` writes `dev9_use = "net"` with
`depends = ["i_bdm"]` into both kits. The i.LINK pair (`modules/IEEE1394_bd_mini.irx` and `modules/iLinkman.irx`) is
Neutrino's own, unchanged. Kits built before 2026-12-05 replaced it with RiptOPL's modified pair
(`ship/neutrino-ilink/`), and with that pair an i.LINK drive the stock pair finds was not found after a
game's IOP reset. An i.LINK launch from a Neutrino folder that still holds the modified pair shows a note
to copy the two files from a current kit. Nothing else of [rickgaiser](https://github.com/rickgaiser)'s is altered or removed. Not yet confirmed on hardware.

[Neutrino](https://github.com/ps2max32/neutrino) is deliberately **UI-agnostic**: it has no interface of its own, and that is exactly what
makes a front-end like this one possible. RiptOPL is one of several — **[LUNA](https://github.com/dnunezx/LUNA)**
by **[darkladark](https://github.com/dnunezx)**, **[NHDDL](https://github.com/pcm720/nhddl)**, **XEB+ Plugin**, **RETROLauncher**, **OSD-XMB** and
**PSBBN/BBNL** all drive the same core.

Report *launching* problems here — building the arguments and handing off are ours. Genuine [Neutrino](https://github.com/ps2max32/neutrino)
bugs belong on [rickgaiser](https://github.com/rickgaiser)'s tracker.

## 1. Install Neutrino

Copy Neutrino's **whole `neutrino/` folder**, not only `neutrino.elf`. RiptOPL validates the
install before launch: `config/system.toml` (or the flat SAS-layout `system.toml`) must exist
beside the ELF. An ELF-only/incomplete folder is skipped and the next fallback is tried.

Open **Settings → PS2 Games → Neutrino**. **Neutrino Path** is a full-path text field.
Until you explicitly set one, it displays **`<not set>`**. An empty value is intentional and keeps
the compatibility-first automatic behavior.

The lookup order is fixed:

1. **Custom Path** — if Neutrino Path is non-empty, RiptOPL resolves that exact full path first.
2. **Game Device** — if the custom path is absent or unavailable, RiptOPL checks the active game's
   device for `neutrino/neutrino.elf` (including the established case variants).
3. **Memory Card** — `mc0:`, then `mc1:` (`NEUTRINO/`, `neutrino/` and NHDDL's `APPS/neutrino/`).
4. **Other devices** — finally `neutrino/neutrino.elf` on any other USB, MX4SIO, iLink or exFAT HDD
   device that is already mounted, then on `mmce0:`/`mmce1:`, as NHDDL does. A game on MX4SIO can use
   the Neutrino folder on a USB stick. MMCE is not searched for an MX4SIO game: NHDDL and NULD never use
   the two together.

There is no Neutrino device picker anymore. When you upgrade, an old **Memory Card** or **HDD (APA)**
choice becomes the matching Neutrino Path: `mc:/NEUTRINO/neutrino.elf` or `hdd:/neutrino/neutrino.elf`.
Until you edit that path, RiptOPL also tries the other folder/file spellings the old picker accepted,
because memory cards and APA partitions are case-sensitive. The other old choices (USB, MX4SIO, MMCE,
exFAT HDD, iLink, Game's Device) load as `<not set>`.

> **Upgrading with Neutrino on the APA HDD:** older builds also searched the APA data home
> automatically for games on other devices. That search is gone. If Neutrino lives in
> `+OPL/neutrino/` or `__common/OPL/neutrino/` and you use it for USB, MMCE or network games, set
> Neutrino Path to `hdd:/neutrino/neutrino.elf`. HDD games still find it through the Game Device tier.

### Custom paths and cross-device launches

A custom path is allowed to be on a **different backend from the game**. RiptOPL resolves the typed
alias to the live filesystem, activates the required storage stack when it is safe to do so, and keeps
both the game backend and the Neutrino backend alive through the keep-IOP ELF handoff. For example,
RiptOPL may be started from USB, load `neutrino.elf` from `mmce0:`, and launch an APA-HDD game;
the MMCE filesystem is not discarded just because the game itself is on HDD.

Common accepted path families include:

| Meaning | Accepted examples |
|---|---|
| USB | `usb:/...`, `usb0:/...` |
| Internal exFAT HDD | `ata:/...`, `ata0:/...` |
| MX4SIO | `mx4:/...`, `mx4sio:/...`, `massX:/...` |
| iLink | `ilink:/...` |
| A mounted BDM slot | `mass:/...` (every mounted slot), `mass0:/...` (that one slot) |
| MMCE | `mmce:/...`, `mmce0:/...`, `mmce1:/...` |
| Memory card | `mc:/...`, `mc?:/...`, `mc0:/...`, `mc1:/...` |
| SMB filesystem | `smb:/...` |
| UDPFS filesystem | `udpfs:/...` |
| UDPFS disk / UDPBD disk | `udpfsd:/...`, `udpfsbd:/...`, `udpbd:/...` |
| APA HDD / selected OPL data home | `hdd:/...`, `hdd0:/...` |
| Mounted APA/PFS filesystem | `pfs:/...`, `pfs0:/...` |
| Internal ROM | `rom:/...`, `rom0:/...` |

BDM paths are resolved against the devices that are mounted **now**:

- `massN:` means that exact slot and nothing else, and nothing is loaded for it. Slot numbers
  follow the order devices mounted in, so a typed alias is the steadier spelling.
- `mass:` searches every mounted slot.
- A typed alias (`usb:`, `ata:`, `mx4sio:`, `ilink:` and the other spellings above) searches every
  mounted device of that family. The family comes from each device's **driver**, not from the
  spelling, so an ATA-backed slot counts as ATA. Only when no device of that family is mounted does
  RiptOPL load that one driver and wait briefly for a device: 2 s, or 5 s for the internal HDD. A
  device that is present but lacks the file costs no wait, and no other family is ever loaded.

A network path (`smb:`, `udpfs:`, `udpbd:`...) starts its network stack when no other network
protocol is running yet. The PS2 has one network adapter, so the other protocols stay unavailable
until you reboot.

For an **APA HDL game**, the automatic Game Device tier means the selected OPL data home already
mounted on `pfs0:` (`+OPL` root or `__common/OPL/`). The semantic `hdd:/...` / `hdd0:/...`
alias also resolves only through that already-selected live APA data home; it never mounts an
arbitrary partition. Explicit nonzero `hddN:` units fail closed rather than being silently
redirected to `hdd0:`. A custom `pfs0:` path addresses the currently mounted PFS filesystem
directly.

> **HTTP URLs are not direct ELF filesystem paths in the current HTTP backend.** HTTP games are
> streamed by the in-game HTTP driver; RiptOPL does not have an `http:` ioman filesystem from which
> `sysLoadELFKeepIOP` can open `neutrino.elf`. An `http://...` Neutrino Path therefore cannot be
> used as the custom ELF tier and falls through to Game Device → memory card rather than pretending
> the URL is locally openable.

### MMCE GameID

A custom Neutrino path on the MMCE **mass-storage surface** (`mmceN:`) remains available when MMCE
switches its emulated memory-card GameID, so a cross-device HDD/USB game can still use MMCE-hosted
Neutrino while receiving its per-game card switch.

After a successful GameID send, RiptOPL gives both slots one second to start switching,
then checks each notified card before starting Neutrino. This also applies to direct
launches from PSBBN. In the menu, **START** skips the [bounded wait](LAUNCH-DIAGNOSTICS.md#when-riptopl-waits-for-the-card).

Putting Neutrino on the emulated `mcN:` surface of the same MMCE slot is different: a switch would
take away the files Neutrino still has to load. RiptOPL leaves that card as it is. With a VMC in that
slot the game saves to the VMC as usual. Without one it saves to the card that holds Neutrino, and the
menu shows that the GameID was skipped. To get the game's own card, move Neutrino to `mmceN:` or another
device. A card that switches by itself when the PS2 history file changes can still do so.

A launch that finds no `neutrino.elf` any more, because its card has switched for example, ends in the
PS2 browser.

The on-screen row is only a preview. Selecting it opens the full-size path editor, so valid long
paths are no longer limited to 31 characters.


## 2. Pick the core per game

1. Highlight a game, press **Triangle** and choose **Game Settings**.
2. Set **Loader Core** to one of:
   - **`<OPL>`** — OPL's built-in core (default).
   - **`Neutrino`** — chain to the external `neutrino.elf`.
3. Save. The choice is stored per title (`$CoreLoader` in the game's `.cfg`).

### Where Neutrino works

| Source | Neutrino? | VMC in slot 1 under Neutrino? |
|---|---|---|
| USB / MX4SIO / internal ATA (BDM) | ✅ | ✅ `-mc0=massN:…VMC/<name>.bin` |
| iLink / IEEE 1394 (**FAT PS2 models only**) | ⚠️ has started a game on a real PS2, but not every drive is found again after the game's IOP reset ([#86](https://github.com/NathanNeurotic/RiptOPL/issues/86)) | ⚠️ `-mc0=massN:…VMC/<name>.bin` is passed; no report yet |
| Internal HDD (APA → HDL) | ✅ | ❌ **games boot, VMC is dropped with a warning** — Neutrino has no APA/pfs backing store to open the `.bin` from (NHDDL's HDL backend has the same no-VMC rule). The OPL core honors the same VMC normally. |
| MMCE | ✅ | ✅ `-mc0=mmceN:/…VMC/<name>.bin` |
| UDPFS (network boot — Files or Image) | ✅ — **Default** uses Neutrino in RA editions and follows the global **Loader Core** in other editions. Per-game **Neutrino** / **<OPL>** choices override the default. On `<OPL>`, Files reads the ISO through the in-game `udpfs_fhi` module and keeps VMCs on the server (`mmce_mcemu`, shared with MMCE). Games run this way on a PS2; a VMC has no report yet | ✅ `-mc0=udpfs:/VMC/<name>.bin` — the PC server must **not** run read-only, or saves fail. Same rule on `<OPL>`: a VMC the server will not open read-write offers the usual skip prompt |
| UDPBD (network boot — served disk image) | ✅ — **Default** follows the global **Loader Core** (`<OPL>` unless you change it), with per-game **Neutrino** / **<OPL>** overrides (see §4). Neutrino hardware-confirmed 2026-09-26: Kingdom Hearts on PS2-Servers, with every Neutrino setting at its default (neutrino.elf found inside the served image, no per-game filesystem or args) | ⚠️ `-mc0=massN:…VMC/<name>.bin` is emitted; not yet tested on hardware |
| SMB / ETH | ⚠️ **experimental, needs a Neutrino build with SMB support** — **Default** follows the global **Loader Core**, with per-game **Neutrino** / **<OPL>** overrides. See [SMB through Neutrino](#smb-through-neutrino-experimental). **Not tested on hardware** | ⚠️ `-mc0=smb0:…VMC/<name>.bin`, only with a Neutrino that can write over SMB (see [SMB through Neutrino](#smb-through-neutrino-experimental)). With an older one the menu asks whether to start Neutrino with the physical memory card or go back. The core is never switched |
| NFS | ⚠️ **experimental, needs a Neutrino build with NFS support** (v1.9.0-beta or newer): **Default** follows the global **Loader Core**, with per-game **Neutrino** / **<OPL>** overrides. See [NFS through Neutrino](#nfs-through-neutrino-experimental). **Not tested** | ❌ Neutrino's NFS modules are read-only; with **NFS Writes** On and a VMC set, the menu asks whether to start with the physical memory card or go back |
| USB Extreme split images (`.ul`) | ❌ (falls back to `<OPL>`) | n/a |
| Compressed ISO (`.zso`) | ❌ (falls back to `<OPL>`) | n/a |

> **Upstream rates iLink lowest of every backend.** Neutrino's own backend table lists iLink /
> IEEE1394 at a device-compatibility score of **10**, against 80 for USB, 60 for MX4SIO and 100 for
> MMCE, ATA, UDPBD and UDPFS -- and restricts it to **FAT PS2 models**, so some iLink enclosures are
> expected to fail with Neutrino itself. If a drive shows its games but a launch ends in a black screen, try
> the OPL core or Ember, and report the enclosure in
> [#86](https://github.com/NathanNeurotic/RiptOPL/issues/86).

Unsupported cases fall back to the `<OPL>` core automatically with an on-screen warning.

> **PS1 games are a separate path.** PlayStation 1 titles (`*.VCD`, shown according to the shared
> **PS2/PS1 Game Display** setting) always boot through **POPSTARTER.ELF** — never OPL's core and never Neutrino
> — so the per-game Loader Core selector is locked/inert for them. See **[VCD.md](VCD.md)**.

### SMB through Neutrino (experimental)

Neutrino's SMB backend was merged on 2026-10-31 in
[ps2max32/neutrino PR #236](https://github.com/ps2max32/neutrino/pull/236) by
[Ronnie Sahlberg (sahlberg)](https://github.com/sahlberg). It uses his
[usmb2](https://github.com/sahlberg/usmb2), a minimal SMB client (dialect 3.0 only) with its own small TCP/IP stack:
`smb_ioman.irx` reads the game in Neutrino's loader and `smb_fhi.irx` reads it in the game. It needs a
**whole Neutrino folder built after that merge**, including `config/bsd-smb.toml` and both SMB modules.
[Neutrino v1.9.0-beta](https://github.com/ps2max32/neutrino/releases/tag/v1.9.0-beta) is the
first official release to include this backend. Check the release notes for the version included in
your standard kit. An installed folder
without the SMB files falls back to `<OPL>` with a warning. The [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) kit's
runtime has the SMB and NFS modules in kits newer than RiptOPL 1.0.9. Achievements are not carried there: RiptOPL says
so and starts the game without them. **Hardware validation is pending.**

How a game gets there:

1. Set the global **Loader Core** to **Neutrino** and leave the game on **Default**, or select
   **Neutrino** for this game (**Triangle → Game Settings**). An explicit **<OPL>** choice stays
   on the native core. Favourites use the same rule as the original SMB row.
2. At launch, the PS2's address, mask and gateway (the static ones, or the DHCP lease the menu got),
   the server's address (a NetBIOS name is looked up first), the user, the password and the share are
   written into every module argument in `<neutrino folder>/config/bsd-smb.toml`, because that file
   is the only place Neutrino reads them from. The file is rewritten only when a value changed.
3. Neutrino starts with `-bsd=smb -dvd=smb:<SMB prefix>/DVD/<name>.iso`, after its own IOP reset, so
   the menu's SMB session is closed first and Neutrino logs in with its own client.

Each of these keeps the game on `<OPL>`, with a warning saying why:

| Limit | Why |
|---|---|
| `.zso` or USB Extreme (`ul.*`) images | Neutrino reads one plain ISO |
| neutrino.elf only on the SMB share | Neutrino loads its modules after the share is closed; keep it on a memory card or USB |
| User or password over 31 characters, share over 63, or path on the share over 127 | the driver's own limits |
| `bsd-smb.toml` missing, read-only or not in the stock shape | the settings could not be handed over |

The server must offer the **SMB 3.0** dialect (usmb2 asks for no other) on **TCP 445**
with NTLM login and without requiring signing or encryption. For PS2-Servers, use
its **SMBv3** card on port 445 and browse with RiptOPL's **SMB2/3** setting. That
server card can negotiate SMB 2.1 while browsing and SMB 3.0 when Neutrino opens
its own connection. The SMBv2 card stops at 2.1. With a browse port
other than 445 RiptOPL asks before it starts Neutrino. An autolaunch has no menu
to ask in: it warns and starts.

**VMC:** Neutrino writes over SMB since
[ps2max32/neutrino PR #297](https://github.com/ps2max32/neutrino/pull/297) by
[matcxz](https://github.com/matcxz), merged after v1.9.0-beta6. With a Neutrino that has it, the VMC in slot 1 stays on
the share and the game saves to it. Neutrino's version and config files do not say whether it can write, so RiptOPL
looks in the `modules/smb_fhi.irx` it is about to start for the text `smb_fhi: write of`, a message that only the new
write function has. It also opens the card for writing. If the text is not there, or the share or the card is
read-only, the menu asks whether to start Neutrino with the physical memory card or return.
**Not tested on hardware.**

Use ASCII usernames and passwords of at most 31 characters, because usmb2 hashes password bytes rather than decoding UTF-8. OPL's **SMB Version** setting does not apply to Neutrino's connection. [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) are not
carried on this path yet. `bsd-smb.toml` holds the SMB password in plain text, like
`conf_network.cfg` already does.

### NFS through Neutrino (experimental)

Neutrino's NFS backend, also by [Ronnie Sahlberg (sahlberg)](https://github.com/sahlberg), was merged on
2026-11-12 in [ps2max32/neutrino PR #240](https://github.com/ps2max32/neutrino/pull/240). It is built on his
[unfs4](https://github.com/sahlberg/unfs4) (NFS version 4.0): `nfs_ioman.irx` reads the game in Neutrino's
loader and `nfs_fhi.irx` reads it in the game, read-only. Standard kits take the newest usable published
Neutrino release (check `neutrino_archive.filename` in `BUILD-MANIFEST.json`); every release since
[Neutrino v1.9.0-beta](https://github.com/ps2max32/neutrino/releases/tag/v1.9.0-beta) includes
both modules. An installed folder missing them falls back to the OPL core with a message.

How a game gets there is the same as for SMB:

1. **Protocol** is **NFS**, and the game is on Neutrino (its own **Loader Core**, or **Default** while the global
   Loader Core is Neutrino).
2. At launch, the PS2's address, mask and gateway, the server's address and the **NFS Export** are written into
   the module arguments in `<neutrino folder>/config/bsd-nfs.toml` (`ministack.irx`, `nfs_ioman.irx` and
   `nfs_fhi.irx`; the export goes in `export=`). The file is rewritten only when a value changed.
3. Neutrino starts with `-bsd=nfs -dvd=nfs:<ETH prefix>/DVD/<name>.iso` after its own IOP reset.

Each of these keeps the game on `<OPL>`, with a message:

| Limit | Why |
|---|---|
| No `modules/nfs_ioman.irx`, `modules/nfs_fhi.irx` or `config/bsd-nfs.toml` | this Neutrino has no NFS support |
| `.zso` or USB Extreme (`ul.*`) images | Neutrino reads one plain ISO |
| neutrino.elf only on the NFS export | Neutrino loads its modules after the menu's connection is closed; keep it on a memory card or USB |
| A path or **NFS Export** too long, or holding a quote or backslash, or the addresses unknown | Neutrino's own limits |

With **NFS Writes** On and a VMC set, the menu asks whether to start Neutrino with the physical memory card or return:
Neutrino's NFS modules cannot write the card.

**Not tested** with Neutrino's NFS modules, in PCSX2 or on hardware.

## 3. Launch arguments

OPL always builds the **mandatory** Neutrino arguments for you from the game and its
settings:

| Auto argument | When |
|---|---|
| `-bsd=<usb\|ilink\|mx4sio\|ata\|mmce\|udpfs\|udpfsbd\|udpbd\|smb\|nfs>` | always (the storage backend). APA HDD maps to `ata` (+ `-bsdfs=hdl`), so no separate `apa` token is ever emitted. OPL emits this unconditionally for every backend, including `udpfs` — Neutrino honors an explicit backend and uses path-based detection when no backend is supplied |
| `-bsdfs=hdl` | internal HDD (APA) only |
| `-bsdfs=<exfat\|hdl\|bd>` | only if the per-game **Neutrino Filesystem** picker (Compatibility screen) is set off Auto; block-backed devices only (never mmce/udpfs — no filesystem layer there). `hdl`/`bd` also reshape `-dvd` to `hdl:`/`bdfs:`. A hand-typed `-bsdfs=` in the args wins over the picker (per-game args over global ones, last one wins) and reshapes `-dvd` the same way; a hand-typed `-dvd=` wins if it is forwarded (a long argument list can drop it). `bd` names the drive as `<driver><N>p0` (a second USB stick is `usb1p0`), using the device number the drive reported; if it never reported one, the launch is refused while the menu is still up, not guessed as device 0 -- whether `bd` came from the picker or was typed, and even beside a typed `-dvd=` (a long argument list can drop it). ATA is exempt (one device, always 0) |
| `-dvd=<path>` / `-dvd=hdl:<partition>` | always (the game image/partition) |
| `-qb` | USB, i.LINK, filesystem-backed internal ATA/exFAT, UDPBD and both UDPFS legs (`udpfs`/`udpfsbd`), including USB raw-BD launches. ATA quick boot uses the live filesystem mount to map the image before reset; only ATA HDL and ATA raw-BD modes use Neutrino’s regular loader path. RiptOPL's no-reset ELF bridge deliberately preserves the already-mounted BDM/UDPFS environment; quick boot makes Neutrino enter its load environment without resetting that inherited stack away. For UDPFS an IOP reset also triggers a secondary DISCOVERY that collides with active server streams. Without it, UDPBD reconnected on its own after the reset, read the image's partition table and never reached the game. A user-supplied active `-qb` is never duplicated |
| `-gc=<modes>` | only if a supported Neutrino compatibility mode is selected (Mode 3, 7 or 10) |
| `-dbc` | only if **Debug Colors** is enabled |
| `-logo` | only if **PS2 Logo** is enabled — and never on mmce, UDPBD, DVR or the UDPFS legs: rom0:PS2LOGO's extra IOP reboot drops the resident backend stack (issue #56 class), so the global toggle is suppressed there. A hand-typed `-logo` in the global/per-game args bypasses that suppression and carries the same resident-backend-stack risk. Internal ATA/exFAT can keep the PS2 Logo enabled with quick boot; that combination still needs a physical-console retest |
| `-gsm=<mode>[:<comp>]` | only if a **Neutrino Video** mode resolves for the game (per-game picker, or the global **Settings → PS2 Games → Neutrino → Neutrino Video** default when the per-game picker is "Default"). The `:<comp>` half is appended only when a **Neutrino GSM Fix** type is set — it is never emitted on its own |

On top of those, you can pass **extra Neutrino flags**
in two places. Both are **appended after** the auto-built arguments; **global first, then
per-game**, so a game can extend the global set.

### Global default args — applies to every Neutrino launch

**Settings → PS2 Games → Neutrino → Neutrino Advanced Arguments** (config key `neutrino_args` in
`settings_riptopl.cfg`).

### Per-game args — applies to one title

**Triangle → Game Settings → Neutrino Launch Args** (config key
`$NeutrinoArgs` in the game's `.cfg`).

Both rows are **buttons** that open the same structured sub-screen rather than one raw text
field: **Quick Boot** (`-qb`), **Debug Colors** (`-dbc`), **PS2 Logo** (`-logo`), **DEV9 Access (-dev9)** (`-dev9`), **UDP Log (-log=udp)** (`-log=udp`), **Working Dir**
(`-cwd`), **Config** (`-cfg`), **Boot ELF** (`-elf`), **Virtual HDD Image** (`-ata0`), **Virtual HDD ID**
(`-ata0id`), **Virtual HDD 2 Image** (`-ata1`), plus a free-text **Extra** field for everything else. OPL reassembles the fields in the order Neutrino
accepts, with the Extra / `--b` tail last. Select any text field to edit its full value with the
on-screen keyboard; the row displays a short preview. Type **Working Dir** with its device, for
example `mass0:/NEUTRINO`; a folder on the internal drive (`pfs0:`) only works when `neutrino.elf`
is on that drive too. The complete assembled argument string must
fit its 255-character saved limit, and the editor refuses to save an overlong result instead of
silently truncating it. **Back** keeps what you typed, as **OK** does. At launch, OPL composes the full global, per-game, and automatic arguments
and checks the 13-entry / 256-byte ExecPS2 budget before leaving the menu. If either limit is
exceeded, a manual launch shows a warning and stays in the menu so no requested argument is
silently lost. HDD autolaunch falls back to the native core, as it does for other Neutrino
preflight failures.

Quick Boot means **enter Neutrino's load environment directly**; it is not merely a boot-screen
toggle. RiptOPL supplies it automatically for USB, iLink, and UDPFS handoffs, so enabling the field
yourself on those devices changes nothing and does not add a duplicate.

The stored format is unchanged — a space-separated string, e.g.:

```
-cfg=custom -qb
```

The **Extra Args** field accepts Neutrino flags not given their own row, including `-bsdfs`,
`-mc0`/`-mc1`, `-gc`, and `--b` for an ELF's own arguments. RiptOPL normally derives the game
device (`-bsd`) and ISO (`-dvd`) and provides VMC, compatibility, and video controls elsewhere in
the GUI. Overrides of those boot-critical values are expert settings: the chosen backend and image
path still have to agree, and a missing VMC file can prevent boot.

| Upstream option | On-console control (global and per-game where applicable) |
|---|---|
| `-bsd`, `-dvd` | Derived from the selected game source and image; an override can be entered in either Extra Args field. |
| `-bsdfs` | Per-game **Neutrino Filesystem** picker, or either Extra Args field for a global/default or a custom value. |
| `-gsm` | Global **Neutrino Video** and **Neutrino GSM Fix** defaults; per-game pickers override them. |
| `-gc` | Per-game compatibility switches; either Extra Args field can also carry a manual value. |
| `-mc0`, `-mc1` | `-mc0` is the per-game VMC in slot 1. RiptOPL never adds `-mc1` itself: on its own it takes slot 1's card away ([why](#vmc-under-neutrino--how-it-actually-works)). Either Extra Args field can carry a manual path for both, passed on as typed. |
| `-elf`, `-cwd`, `-cfg`, `-ata0`, `-ata0id`, `-ata1`, `-qb`, `-dbc`, `-logo` | Named controls in both Advanced Arguments screens. Automatic `-elf` also has a global toggle. |
| `--b` and ELF arguments | Enter in Extra Args. If both scopes use `--b`, RiptOPL collects the Neutrino options first and passes one combined ELF-argument tail, global then per-game. |

All of these controls are reachable from RiptOPL's GUI. The Extra Args field retains a way to
enter new Neutrino options if upstream adds them before RiptOPL has a named control.

### Virtual hard drive

Neutrino can give a game a PS2 hard drive that is really one image file, with no drive in the console. It helps only the
few games that used the hard drive on a real PS2, to install data or to save. Neutrino games only; the OPL core has no
such drive.

1. Press **Triangle** on the game, open **Game Settings**, set **Loader Core** to Neutrino and **Virtual Hard Drive** to On.
2. Start the game. Its drive is the file `HDD/hdd0.img` on the device the game is on. If there is none yet, RiptOPL offers
   to create it: an empty, formatted drive of 40 GB, the size of Sony's own, which suits every game. A file that is
   already there is never touched.

Creating the drive needs 40 GB of free space. A USB, SD or iLink drive needs it in one piece and has to be exFAT, because a
file on FAT32 ends at 4 GB. It takes seconds there: RiptOPL reserves the space and writes only what a format writes. The
rest of the file still holds what deleted files left in that space, so don't pass it on. On UDPFS **Files** the PC makes the
space: that took 50 seconds with an SSD and can take minutes with a hard disk. Until it is done, don't copy another
`hdd0.img` to that place. **Back** stops it, and the game starts without the drive. If the power or the network goes out
meanwhile, delete the unfinished `hdd0.img` on the PC (UDPFS) or let a PC check the drive for errors, as after any copy
that was cut off. Then start the game again.

RiptOPL can't create the drive on MMCE. Copy one there that it created on another device, or make the image on a PC:
[PCSX2](https://pcsx2.net/) creates the file (its settings, *Network & HDD*), and wLaunchELF, started in PCSX2, formats it
(*MISC → HddManager*).

An image under another name is typed as **Virtual HDD Image** in **Triangle → Game Settings → Neutrino Launch Args**. The
same row in **Settings → PS2 Games → Neutrino → Neutrino Advanced Arguments** sets one for every Neutrino game, and
**Virtual Hard Drive** Off then leaves a single game without it. A path without a device means the device the game is on.

| The game is on | Virtual hard drive |
|---|---|
| USB, MX4SIO, iLink, MMCE, UDPFS **Files**, UDPBD | Yes. A server must allow writing |
| Internal HDD | No: a real and a virtual drive can't share the expansion bay |
| SMB | No: RiptOPL leaves it out there. Neutrino could only read from SMB until its PR #297 |
| NFS | No: Neutrino can only read from it |
| UDPFS **IMG** | No: Neutrino has no setup for it |

- If the game's device can't do it, or the file can't be opened, RiptOPL names the file and starts the game without the
  drive.
- Copy an image to the drive in one go, like a game: Neutrino counts the pieces of all its files together.
- Games take the drive for one of Sony's. **Virtual HDD ID** is only for software that checks which drive it is, such as
  HDD-OSD: a file with the 512 bytes of the drive's ID.
- **Virtual HDD 2 Image** is passed on, but Neutrino shows the game one drive only.
- A game that refuses to install for lack of space points to the `neutrino/` folder of a RetroAchievements kit up to
  RiptOPL 1.0.9. Its drive has the size of the game's own file when the game is on UDPFS **Files** or MMCE. Copy the whole
  folder from a newer kit.
- Tested on a PS2 with NULD's Neutrino: Kingdom Hearts Final Mix on UDPFS **Files** installed itself onto a drive that
  RiptOPL had just created, and plays from it. The installed file is identical to the data on its disc.
- Over the network, Neutrino hides the expansion bay from the game by default. From v1.9.0-beta6 on
  (Neutrino PR #283), passing `-ata0`/`-ata1` with `-bsd=udpfs` or `-bsd=udpbd` selects `-dev9=share`
  automatically and the old `-hdd` driver variants were removed. On earlier Neutrino builds that still ship
  `bsd-udpfs-hdd.toml` or `bsd-udpbd-hdd.toml` (such as beta5), RiptOPL switches to `-bsd=udpfs-hdd -bsdfs=no`
  or `-bsd=udpbd-hdd` automatically.
- **DEV9 Access (`-dev9=hide|share|online`)** and **UDP Log (`-log=udp`)** also have dedicated rows with hints
  inside **Neutrino Launch Args** for Neutrino v1.9.0-beta6+. Per-game **Default** keeps the global
  arguments. To log only selected games, leave global UDP Log **Off** and turn it **On** for those games.

### Online play over UDPFS (experimental)

With **DEV9 Access** on **Online**, a game that runs over UDPFS can use the network adapter for its own online
play. This needs [masoodskio's Neutrino](https://github.com/masoodskio/neutrino/releases) (v1.8.0-online.6 or
newer), a fork that has the drivers for it. RiptOPL does not come with it, and official Neutrino stops with an
error when it gets `-dev9=online`.

1. Copy that Neutrino's folder to your device and enter the full path of its `neutrino.elf` as **Neutrino
   Path** in **Settings → PS2 Games → Neutrino**.
2. Set **DEV9 Access** to **Online** in the game's Neutrino Launch Args. The same row in the global Launch Args
   switches it on for every game, also for those that never go online.
3. In the game's own network setup, give the PS2 a **different** IP address than the one in **Settings →
   Network**: Neutrino keeps using that one to read the game.

RiptOPL's own core has an experimental online play of its own for UDPFS: **Online Play (UDPFS)**.

### Automatic `-elf=` (enabled by default)

**Settings → PS2 Games → Neutrino → Auto Boot ELF (-elf)** controls `neutrino_elf_arg`. It defaults on, making
Neutrino launches also pass
`-elf=cdrom0:\<STARTUP>;1` -- the game's boot-file path -- so Neutrino's per-GameID
`config/<GameID>.toml` compatibility lookup can resolve before its IOP reset. It is only
emitted for retail-shaped startups (`AAAA_NNN.NN`) and never when your own args already carry
an `-elf=`. Turn it off in the GUI if a launch misbehaves. For a single game, the per-game **Boot
ELF** field can supply `auto` (Neutrino's own disc lookup) or a specific ELF path, which suppresses
the generated boot path for that game.

### Video-mode limits

Neutrino's current `-gsm` modes are 240p/288p, 480p/576p, and 1080i x1–x3; the low-resolution
modes follow the game's PAL/NTSC choice. **Off** keeps its native 480i/576i output. Neither
Neutrino's documented CLI nor NHDDL's game-video GUI supplies a force-NTSC-480i option for a PAL
game. NHDDL's `video: ntsc` setting changes **NHDDL's own menu**, not Neutrino's game output.
The upstream loader parses `-gsm=:1` through `:3`, but its EE core does not enable GSM when no
video mode is selected, so field compatibility alone is not an effective substitute.

For the full list of flags Neutrino accepts, see the
[Neutrino documentation](https://github.com/ps2max32/neutrino/blob/master/README.md).

## 4. Network boot — the Network Protocol selector

RiptOPL streams games from a PC over the LAN, chosen with the **Network
Connectivity** row (**Off** / Manual / Auto) under **Settings → Devices → Start modes** and the **Protocol** row — **SMB / UDPFS /
UDPBD / HTTP / NFS** — under **Settings → Network**. HTTP uses OPL’s core and has its own [guide](HTTP.md). **NFS** works like SMB, with its own **NFS Export** and **NFS Writes** rows and no login; Neutrino runs it only with a build that has the NFS backend (see [NFS through Neutrino](#nfs-through-neutrino-experimental)). **UDPFS** is the modern
network-boot protocol ([Rick Gaiser](https://github.com/rickgaiser)'s **UDPRDMA** transport); **UDPBD** is the older SUDPBDv2 protocol,
kept for users still running the `udpbd-server`. Both appear in OPL as their own games list — with
covers and per-game settings — and boot on either core: OPL's own by default, or the external [Neutrino](https://github.com/ps2max32/neutrino) core per game or globally. **SMB** uses
a mounted SMB file share served by OPL's **own** core (Neutrino only per game, experimental: see below), and it keeps its own address /
port / share / credentials fields plus an **SMB Version** row (**SMB2/3** on a new install, or **SMBv1**).
SMB2 changes **both** browsing and in-game reading. The SMB2 browse driver and the in-game reader
on the OPL core each offer 2.0.2 and 2.1 first and try 3.0/3.0.2 only when the server refuses 2.x;
neither ever offers 3.1.1 (a 3.1.1-only server shows error 306). Both sign when the server requires it, on 2.x and on 3.0/3.0.2. PS2-Servers' SMBv2 card, Samba and Windows all offer 2.x. A Neutrino-core game opens its own SMB 3.0 connection on port 445, whatever the menu negotiated.
Changing the version while an SMB driver is already loaded offers the usual restart. If the SMB2
driver cannot load, browsing falls back to SMBv1.

| Choice | Wire protocol | On the PS2 | Core | PC server |
|---|---|---|---|---|
| **Network Connectivity: Off** | — | no network device (default) | — | — |
| **SMB** | SMB 2.0.2/2.1 with **SMB2/3** (new installs) or SMBv1 (OPL core); SMB 3.0 on port 445 (Neutrino core) | a mounted file share | OPL's *own* core; Neutrino per game (experimental) | [PS2 Servers](https://github.com/NathanNeurotic/PS2-Servers) (recommended: SMBv2 card for OPL on SMB2, SMBv1 card on SMBv1, SMBv3 card for Neutrino) / Samba |
| **UDPFS** | UDPRDMA | a games source served over UDP (see **UDPFS Access** below) | Files and Image: either core. **Default** is Neutrino in RA editions and follows the global Loader Core in other editions | [PS2 Servers](https://github.com/NathanNeurotic/PS2-Servers) (recommended, PC) / [udpfs-server](https://github.com/YouKnow-sys/udpfs-server) (Android) / [`udpfsd`](https://github.com/pcm720/udpfsd) |
| **UDPBD** | SUDPBDv2 | a served disk image mounted as `massN:` | either core, following the Loader Core (`<OPL>` unless changed) | [PS2 Servers](https://github.com/NathanNeurotic/PS2-Servers) (recommended) / [`udpbd-server`](https://github.com/israpps/udpbd-server) |
| **HTTP** | HTTP byte ranges | a `games.csv` catalog and ISO streams | OPL's own core | [Docmine17's server](https://github.com/Docmine17/Open-PS2-Loader-HTTP) or a server meeting the [HTTP profile](HTTP.md) |
| **NFS** | NFSv4.0 on TCP 2049 | a mounted NFS export (no login) | OPL's *own* core; Neutrino per game (experimental) | [PS2 Servers](https://github.com/NathanNeurotic/PS2-Servers) or an NFSv4 server |

> **SMB2 means SMB 2.0.2 or 2.1, with an SMB 3.0/3.0.2 fallback.** The menu and the in-game
> reader both offer 2.x first and try 3.0/3.0.2 only when the server refuses 2.x; SMB 3.1.1 is never
> offered, so a server that accepts only 3.1.1 is not reached: the menu shows error 306. Samba's
> `server min protocol = SMB3` (and Synology's SMB3 minimum) means 3.1.1 only; use `SMB2` or `SMB3_00`.
> OPL's own core logs on with NTLMv2 and
> signs its requests when the server requires signing (Windows 11 24H2 does by default), on 2.x and
> on 3.0/3.0.2. SMB encryption is not supported.
> A Neutrino-core game opens its own SMB 3.0 connection on port 445 whatever the menu negotiated, so
> a server must offer 3.0 there as well. The core is never switched for it. Leave the picker on **SMBv1** for PS2-Servers' SMBv1 card, or match the card to the
> core: its SMBv2 card for OPL-core games, its SMBv3 card (port 445) for Neutrino.

Because the PS2 has a **single** network adapter, only ONE of these is active per session — the
selector is exclusive *by construction* (the old separate ETH start-mode + "Network Boot" toggle +
"Net Boot Protocol" picker, and their live interlock, are all gone). Local devices (USB / internal
HDD / MMCE) are independent and browse alongside whichever network protocol you pick.

> **UDPBD vs UDPFS — pick by your PC server.** They are **wire-incompatible**: UDPBD speaks SUDPBDv2
> (port `0xBDBD`, `udpbd-server`), UDPFS speaks UDPRDMA (port `0xF5F6`, `udpfsd`). If you already run
> the old `udpbd-server`, select **UDPBD** and nothing else changes. If you're setting up fresh, prefer
> **UDPFS** (it also serves loose ISOs and transparent `.zso`/`.chd` — see below). A config saved as
> UDPBD stays UDPBD: RiptOPL never silently migrates you off it.

### UDPFS Access — Files vs Image

When **UDPFS** is selected, a second sub-setting **"UDPFS Access"** appears with two values — **Files**
(default) and **IMG** (image mode). They are the **same UDPFS protocol** in two shapes: Files is the `udpfs_ioman`
FILESYSTEM (`udpfs:`), Image is the `udpfs_bd` BLOCK device (`massN:`).

| | **Files** (default) | **IMG** |
|---|---|---|
| IOP driver | `udpfs_ioman.irx` → `udpfs:` (filesystem) | `udpfs_bd.irx` → `massN:` (block device) |
| PC serves | a folder containing **`CD/` and `DVD/` subfolders** of ISOs (the standard OPL layout — OPL lists from `<served>/CD` + `<served>/DVD`, NOT from the folder root) | a **FAT/exFAT disk image** |
| Server command | `udpfsd -fsroot <dir>` | `udpfsd -bdpath <image>` |
| Launch | by name (`-dvd=udpfs:<name>`, stock `-bsd=udpfs`) — no `massN:`, no fragment list | mounted like a USB drive (`massN:`, fragment-list launch) |
| Add a game | drop it into the served `CD/` or `DVD/` folder | mount the image, copy, unmount |
| Compression | transparent `.zso`/`.cso`/`.chd` | — (raw sectors only) |

Because both backends bind the same UDPRDMA port and the IOP ministack can load only one per boot, you
**can't run both at once** — Files vs Image is a **config-time choice** (defaulting to Files). It's a
single-adapter, single-transport decision, so **switching Files ↔ Image needs an OPL restart to take
effect** (OPL shows the usual restart-to-apply notice).

- **Files** launches with the **stock** `-bsd=udpfs`, which loads Neutrino's shipped `bsd-udpfs.toml`
  (the FHI filesystem driver, `udpfs_ioman` / `udpfs_fhi`). Neutrino opens the game by name
  (`-dvd=udpfs:<name>`) — no `massN:` block device, no fragment list.
- **Image** launches with **`-bsd=udpfsbd`**, a **RiptOPL-private** token for `udpfs_bd.irx`. RiptOPL auto-places `config/bsd-udpfsbd.toml` into the bundled Neutrino
  folder. The private name is deliberate — it avoids colliding with stock's `bsd-udpfs.toml` (a
  *different* driver), so the block config and the stock filesystem config coexist on one install.
- With a [virtual hard drive](#virtual-hard-drive), **Files** uses plain `-bsd=udpfs` on v1.9.0-beta6+
  (where `-ata0` enables `-dev9=share` automatically) or `-bsd=udpfs-hdd` on earlier builds that ship
  `bsd-udpfs-hdd.toml`. **Image** can't show one.

### Requirements

- A **PC-side UDPFS server** on the same LAN, matching the UDPFS Access mode you chose. RiptOPL does
  **not** embed one. Serving from a **phone or tablet** instead of a PC?
  **[udpfs-server](https://github.com/YouKnow-sys/udpfs-server)** by
  **[YouKnow-sys](https://github.com/YouKnow-sys)** is an Android app that shares folders and disk
  images over UDPFS and is found by broadcast, so there is no address to type on the console; it is
  built on **[udpfsd](https://github.com/pcm720/udpfsd)** by **[pcm720](https://github.com/pcm720)**
  and is MIT licensed. On a PC, use **[NathanNeurotic/PS2-Servers](https://github.com/NathanNeurotic/PS2-Servers)**,
  the maintained all-in-one launcher for UDPFS, SMB (v1, v2 and v3), NFS, UDPBD and HTTP; release packages include a
  `PS2-Servers.url` shortcut to it. Advanced users can instead run
  **[pcm720/udpfsd](https://github.com/pcm720/udpfsd)** directly. The old standalone `udpbd-server`
  (SUDPBDv2) does **not** work with UDPFS. Layout: **Image** mode's served FAT/exFAT image uses the
  usual OPL folders (`CD`, `DVD`,
  `ART`, `CFG`, …); **Files** mode's served *directory* needs the same `CD/` + `DVD/` subfolders —
  OPL never lists ISOs sitting loose at the served root.
- For games on Neutrino, **only one** UDPFS server on the network. Neutrino loads its own UDPFS drivers, which
  take the first server to answer. **Settings → Network → UDPFS server** picks the server for the menu and for
  games on the `<OPL>` core; Neutrino does not get that address. xeRAbora 2.6.0 and later run a UDPFS server of
  their own, for starting games from the PC. If a Neutrino game finds the wrong server, stop the other one or set
  that game's **Loader Core** to **<OPL>**.
- A PS2 IP from the same network as the server, for example both `192.168.1.x`. Type it in under **Settings →
  Network**, or set **IP Address Type** there to **DHCP** and your router gives the PS2 one. RiptOPL asks the router
  once, when UDPFS or UDPBD starts, and hands the address to games and Neutrino as a fixed one
  ([details](SETTINGS.md#this-console)). SMB's server / port / share / credentials fields hide automatically when
  either UDP protocol is selected.
- You can start the server **after** the console: the UDPFS drivers keep re-discovering in the
  background (both Files and Image), so the games page appears when the server comes up — no reboot.
- A missing `neutrino.elf` or a `.zso` image triggers the OPL fallback on UDPBD and on UDPFS in
  editions without [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)). On UDPFS in RA editions, the same errors return to the menu.
  To play through OPL without achievements, set that game's **Loader Core** to **<OPL>**.
  A missing or unreadable bsd toml returns to the menu in every edition.

### UDPBD and UDPFS Image on the `<OPL>` core

The OPL core can also run games from the UDP block device, that is UDPBD and UDPFS in Image mode
(ported from [YAOPL](https://github.com/belomaxorka/yaopl)). UDPFS Image in RA editions uses Neutrino on
**Default**. UDPBD and UDPFS Image in other editions follow the global **Loader Core**. A game can
choose its own core. Too many fragments, or a fragment list the drive cannot report, returns to the
menu with its message. The OPL core has room for 66 fragments, image and VMCs together.

On the OPL core:

- The game keeps the network. After the IOP reset OPL reloads the same block driver the menu used
  (`smap_udpbd` for UDPBD; `udpfs_smap`, `udpfs_ministack` and `udpfs_bd` for UDPFS Image) and fakes
  the game's own DEV9 and SMAP modules, as it does for SMB.
- It uses the same PS2 IP as the menu.
- There is no [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) telemetry and no in-game UDPTTY or DECI2 output: both need the SMB
  network stack, which cannot share the adapter with the block driver.
- PADEMU, OPL-core cheats and patches, and VMCs work as on USB. A VMC needs a server that is not
  read-only.
- **Read-only servers (`udpbd-vexfat`, read-only `udpbd-server`, `PS2-Servers --read-only`):** neither
  UDPBD nor UDPFS carries a protocol-level read-only flag and some read-only servers acknowledge writes
  they drop, so RiptOPL writes a unique test sector (`opl_write_test.tmp`) and reads it back when a
  UDPBD mount connects or reappears. When the server is read-only (`MODE_FLAG_READ_ONLY`), RiptOPL stops
  writing back to the share: per-game `.cfg` files go into a `CFG/` folder next to OPL's own settings
  (when that settings home is writable), and VMCs are skipped on both the OPL core and Neutrino so saves
  stay on the physical memory card instead of being silently dropped.
- UDPBD reads at most 32 sectors (16 KiB) per request, in the menu and in game (YAOPL `12cc6fb`).
- If the block driver does not start after the reset (for example a bad PS2 IP), the screen
  blinks red and the console stops, instead of hanging on a black screen.

> **Not tested on hardware yet.** Report results with the game, the server and the protocol.

### UDPFS Files on the `<OPL>` core

UDPFS **Files** games can run on the OPL core too. As with Image, the core follows the game's own
**Loader Core**, else the global default (`<OPL>` unless you change it). A game set to Neutrino still
uses the OPL core when Neutrino cannot run it (no `neutrino.elf`, a `.zso` image).

How it works, following Neutrino's own `udpfs_fhi` design:

- The menu opens the game's ISO on the server and keeps it open across the IOP reset. The server keeps
  that open file for the console when the console finds it again, so the game reads the same file.
- In game, OPL loads `udpfs_smap`, `udpfs_ministack` and `udpfs_fhi`. `udpfs_fhi` finds the server
  again and reads 512-byte sectors of the open ISO for OPL's disc driver.
- The game waits up to 30 seconds for the server at start, and after a dropped connection it waits for
  the reconnect and retries a read up to 3 times.
- **VMCs work and saves go to the server.** Each card is opened read-write and kept open the same way.
  If the server will not open a card for writing (a read-only share, or the file is already open
  elsewhere), you get the usual prompt to continue without that VMC. Automatic VMC works here too.
- The same limits as Image apply: no [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) telemetry and no in-game UDPTTY or DECI2.
- If the PC server is **restarted** while a game runs, the game loses its open files and cannot reopen
  them; restart the game. Neutrino has the same limit.

> **On a PS2**, Black and Jackie Chan Adventures start and run this way. A report with a VMC on is still missing.

> **At launch, Neutrino reads its own IP from a toml, not from OPL.** When a game boots, control hands
> to the external Neutrino, which reads the toml for the active mode — **Files** uses the stock
> `config/bsd-udpfs.toml`; **Image** uses the bundled `config/bsd-udpfsbd.toml`. Both ship hardcoding
> `ip=192.168.1.10`, which historically meant games *listed* fine in OPL but failed to *boot* on any
> other subnet. **RiptOPL now rewrites the active toml's `ip=` to the PS2 IP its menu uses at every UDPFS
> launch**, so no hand-edit is needed. If the toml cannot be written (on a read-only server, for example) or
> has been restructured so the `"ip=` token isn't found, OPL logs it and leaves the file alone: the address
> in it must then belong to your network.

For Neutrino installed on `mc0:` or `mc1:`, an IP rewrite recreates the TOML
so a shorter IP cannot leave bytes from its previous ending. The short-write
restore uses the same flags. Already matching files are not rewritten. This
prevents new stale tails; automatic repair of files damaged by an older build
is still pending. This follows the write-flag portion of original OPL #1011.

> **Hardware note:** games run from UDPFS **Files** on a PS2 with either core. **Image** has only run in an emulator so
> far.

## 5. Core-aware per-game settings

The per-game settings adapt to the **Loader Core** chosen for that title, so you only see
options the selected core actually honors (Neutrino ignores most of OPL's embedded-core
features — see the mapping below).

When a game's core is **Neutrino**:
- **Compatibility screen:** the **Neutrino Launch Args** field is editable, and a **Neutrino
  Video** picker (Off / 240p / 480p / 1080i x1–x3 / Default) appears beside it — it maps to
  Neutrino's `-gsm` (`fp1` / `fp2` / `1080ix1..3`; Off emits nothing) and is the Neutrino-side
  stand-in for the hidden OPL GSM panel. **Default** follows the *global* Neutrino Video setting
  in **Settings** (so you can force e.g. `-gsm=1080ix3` for every Neutrino game at once); an
  explicit per-game value — including **Off** — overrides the global. The picker is the *default*
  source of `-gsm`: a manual `-gsm` typed into **Launch Args** takes precedence (OPL emits only
  one `-gsm`, since Neutrino aborts on a duplicate/malformed value).

  > **The "1080p impression" trick:** on 1080-class displays, `1080i x3` (`-gsm=1080ix3`) is the
  > community workaround for progressive-looking output — the same effect people previously got by
  > launching Neutrino from PS2BBLE/OSDmenu with `-gsm=1080ix3`. Set it per game, or globally via
  > **Settings → PS2 Games → Neutrino → Neutrino Video** and leave games on "Default". Neutrino itself exposes only the
  > listed `1080i` modes; it does not expose RiptOPL's separate, GSM-synthetic forced-progressive
  > 1080p mode used by the native OPL core.
  OPL compat **modes 1, 2, 4, 5, 6, 8 and 9** are greyed under Neutrino. Modes 1 (Accurate Reads),
  2 (Synchronous Reads) and 5 (DVD-DL) are NOP in Neutrino 1.9; modes 4 (Skip Videos), 6 (Disable
  IGR), 8 (Slow Reads) and 9 (Seek Delay) are OPL-core features with no equivalent in the official Neutrino.
  RetroAchievements editions keep Mode 6: it switches off the in-game reset of the RA kit's Neutrino ([IGR.md](IGR.md)).
  **Mode 3 (Unhook Syscalls)** is shared and maps to `-gc=3`. Neutrino-only **Mode 7** (fix games
  that overrun an IOP buffer) maps to `-gc=7`, and Neutrino-only **Mode 10 (Fast Reads)** maps to
  `-gc=0` (Neutrino MODE0). The converter omits every unsupported/no-op flag, including stale
  Mode 1/2/5 bits from older per-game CFG files. The loader resolves each `-gc` digit through its matching
  `MODE<n>` entry in `compat.toml`; older README text may still list the historical Sync Reads and DVD-DL names,
  but the current MODE2 and MODE5 entries load as NOP. Neutrino's own **MODE9** is currently a NOP
  placeholder; it is not RiptOPL's OPL-only Mode 9.

  This mapping matches Neutrino's [published v1.9.0-beta5 compat.toml](https://github.com/ps2max32/neutrino/blob/v1.9.0-beta5/ee/loader/config/compat.toml) and [current upstream compat.toml](https://github.com/ps2max32/neutrino/blob/master/ee/loader/config/compat.toml).

  **Neutrino applies `-gc=` from [v1.9.0-beta5](https://github.com/ps2max32/neutrino/releases/tag/v1.9.0-beta5) on.**
  From v1.8.0 to v1.9.0-beta4 its loader looked each mode up under a name with no end, did not find
  it and ignored the option without a message ([Neutrino #281](https://github.com/ps2max32/neutrino/issues/281)).
  With an older `neutrino/` folder, Modes 3, 7 and 10 do nothing on Neutrino; copy the folder from
  a current kit. RetroAchievements kits have this fix if they are newer than RiptOPL 1.0.9. Beta5 also stops the launch when a digit has no
  `MODE<n>` entry in `compat.toml`. RiptOPL's own `-gc=` carries only 0, 3 and 7, and the shipped
  `compat.toml` defines MODE0 to MODE9, so keep that file as shipped.

  **Seek timing is not a compatibility mode.** RiptOPL Mode 9 is an OPL-only per-game delay that
  uses the same measured seek model as Neutrino PR #262 (DVD 59 ms + 2.0 ms * cbrt(distance), CD
  14.9 ms + 4.41 ms * cbrt(distance), +50 ms for a change of layer, no wait within the drive's
  32-sector read-ahead); it only times seeks, not the transfer rate. The Tales of the Abyss
  default uses that OPL path. Upstream [Neutrino PR #262](https://github.com/ps2max32/neutrino/pull/262)
  instead adds a measured, global CDVDMAN drive-timing and read-ahead model; it does not add or use
  `-gc=9`. It applies automatically in every Neutrino release from
  [v1.9.0-beta4](https://github.com/ps2max32/neutrino/releases/tag/v1.9.0-beta4) on, so standard kits
  built from beta4 or later have it, and so do RetroAchievements kits newer than RiptOPL 1.0.9. An older
  `neutrino/` folder does not.
  The standard rolling manifest records the exact archive filename and SHA-256, and Neutrino Watch
  compares both so a same-name archive replacement triggers a rebuild.
  The archive is picked by `tools/neutrino_archive.py`, which accepts the names upstream has used
  and near variants (`neutrino_v1.9.0.7z`, `neutrino-v1.9.0.zip`, `Neutrino_1.9.0.7z`, a tag
  without the `v`, one top folder inside the archive). A newer upstream release it still cannot
  use fails Neutrino Watch and names its files, so a format change is never a silent fall-back to
  an older build; the rolling build keeps the last usable archive and shows a warning.

  **Mode 10 / `-gc=0` enables FAST_READ**. In Neutrino builds containing PR #262's drive-timing
  model, FAST_READ bypasses that model. Leave it off when testing timing-sensitive titles such as Tales
  of the Abyss. From v1.9.0-beta6 on (Neutrino PR #301), read-speed emulation no longer slows down
  devices already slower than the DVD drive (USB, MX4SIO, MMCE), so they run at full device speed
  without needing `-gc=0`.
- **Neutrino GSM Fix** (Compatibility screen, beside Neutrino Video) — **Off / Type 1
  (GSM/OPL) / Type 2 / Type 3 / Default** — supplies the `:<comp>` half of `-gsm=<mode>:<comp>`,
  a field-flipping fix for shake/tear. The comp half is **never** emitted without a video mode (a
  bare `:<comp>` aborts Neutrino's boot), so the row greys out while the effective video mode is
  Off; **Default** follows the global **Settings** value.
- **Controller Emulation, Controller Macros and OSD Settings** are for the OPL core; opening one shows
  *"This setting is not used with the Neutrino core."* **GSM** opens the Compatibility screen, where the
  Neutrino Video picker is.
- **Cheat** works with both kits' Neutrino: RiptOPL writes the game's codes to `riptopl-cheats.toml` in the Neutrino
  folder and passes `-cfg=riptopl-cheats`.
- **VMC** and **Compatibility** stay available — both are honored under Neutrino. The VMC in slot 1
  becomes a discrete `-mc0` arg on **BDM devices (USB/iLink/MX4SIO/exFAT HDD/UDPBD), MMCE, UDPFS
  and SMB** (SMB only with a Neutrino that can write there). It can't on **APA HDD** (Neutrino has no
  APA/pfs backing store — the game boots and OPL warns that the VMC was dropped) and on **NFS**
  (read-only in Neutrino — the menu asks before it starts without the VMC; with **NFS Writes** Off
  there is no VMC anyway and it doesn't ask). See the VMC notes below.
- **UDPFS games** (both Files and Image) on RA editions show **Default (Neutrino)** in **Loader Core**.
  Choose **<OPL>** for individual games that should launch without achievements.

When a game's core is **`<OPL>`** the screen is unchanged from classic OPL, except the Neutrino
Args field and Neutrino Video picker are greyed (never read on the OPL path).

> What Neutrino honors per game: the storage backend + image (`-bsd`/`-dvd`, automatic),
> compat subset (`-gc`), the VMC in slot 1 (`-mc0`), `-logo`, and the free-text **Neutrino Launch
> Args** (the catch-all for everything else, with `$`-disable), cheats (`-cfg`) and the virtual hard drive (`-ata0`).
> The RA kit's Neutrino adds achievements (`-ra`) and in-game reset (`-igr`). In-game screenshots, controller
> emulation and macros and the OSD language belong to the OPL core and have no Neutrino equivalent.

### VMC under Neutrino — how it actually works

OPL turns the per-game VMC in **slot 1** (`$VMC_0`) into a discrete
`-mc0=<device>:…VMC/<name>.bin` argument — the same `.bin`, in the same `VMC/` folder, that the
OPL core's mcemu uses, so one card serves both cores. Neutrino does not emulate **slot 2**: a VMC
set there (`$VMC_1`) is left out, a message says so at the start, and the game uses the real card
in slot 2.

Each slot also has a **Disable VMC N (keep card)** toggle on the Compatibility screen (stored as
`$VMCDisable_0` / `$VMCDisable_1`). It suppresses that slot's `-mc` argument for **Neutrino
launches only** — the card name stays configured and the game sees the real physical card; OPL's
own mcemu ignores the toggle entirely. Dropping the argument also clears that slot from the VMC
slot mask, so the MMCE GameID card-switch re-arms for it, and it silences the warnings that
Neutrino cannot use a VMC in slot 2 or on APA HDD.

Rules that follow from Neutrino's design (verified against Neutrino's source, now `ps2max32/neutrino`):

- **The `.bin` must already exist.** Neutrino opens it `O_RDWR` with no create, and **aborts the
  whole boot** (black screen) if it can't. OPL therefore creates/format cards at *config* time
  (the per-game VMC menu, via genvmc — including over UDPFS), and at *launch* verifies each card
  and skips a missing one with a warning rather than handing Neutrino an unopenable path.
- **The VMC must live on the same device as the game.** Neutrino loads exactly one backing-store
  driver per launch and every virtual file (ISO + VMCs) shares it — a VMC on a different device
  than the ISO is structurally unsupported. This is also why APA HDD can't have one: the game
  comes from raw APA (`-bsd=ata -bsdfs=hdl`), and there is no pfs backend for the `.bin`.
- **UDPFS VMCs are writable network files**: the card lives at `VMC/<name>.bin` under the PC
  server's shared folder, and the server must not run in read-only mode or saves fail.
- **Block devices share Neutrino's 64-fragment budget** across ISO + VMC. OPL pre-counts
  fragments before IOP reset. If the ISO alone fits within 64 extents but the VMC exceeds the budget,
  OPL prompts to proceed with the physical memory card. If accepted, the fragmented VMC argument
  is dropped and Neutrino boots cleanly. If declined, the launch aborts cleanly to the menu.
  If the ISO itself exceeds 64 extents, or the drive cannot report the fragment list, the launch
  returns to the menu with a message on every device. It does not switch to the OPL core, whose
  table is hardly bigger (66 fragments), so that launch would most likely fail again.
- **Only slot 1 is emulated** (Neutrino's `mc_emu`, up to v1.9.0-beta5). `-mc1` is accepted and its
  file opened, but slot 2 keeps the real card, and slot 1 is taken over all the same: with `-mc1`
  alone the game finds a slot 1 with no file behind it. So OPL never adds `-mc1` itself. One typed into
  Extra Args is passed on as it is: don't type it without `-mc0`.
- **The card's geometry is hardcoded** there too (8192 pages ≈ first 4 MB of the image addressed)
  rather than read from the card file. That is Neutrino-side behavior, not OPL's; prefer 8 MB cards
  for predictable results.

## When the network game list stays empty

- **Server restarted or connection dropped:** UDPFS attempts to reconnect and starts a fresh
  session. Reconnect and late-server behavior are covered by host tests; console acceptance
  remains tracked in [migration issue #20](https://github.com/NathanNeurotic/RiptOPL/issues/20).
  A list that was read stays on screen while the server is away (its covers do not load), and a
  game started then only gets the message that the UDPFS server does not answer.
- **PS2 and server in different networks:** the PS2's search reaches the server even when its own address belongs to
  another network, but the answer does not come back. If your home network is not `192.168.1.x`, set **IP Address
  Type** to **DHCP** or type an address from your network.
- **Another device using the PS2's IP:** before each discovery the PS2 announces its IP. If another
  device answers for that same address, the server's replies go to it and the list stays empty;
  RiptOPL then shows a notice with the IP and the other device's MAC address. Pick a free PS2 IP in
  **Network Settings** (an address outside your router's DHCP range is safest), or use **DHCP** there.
- **[RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) build:** while UDPFS or UDPBD is the selected protocol, RA menu actions (support
  check and link test) report the network as busy instead of starting SMB, which
  would otherwise take the network adapter until the next boot.
- **Network adapter not detected:** if DEV9 fails to start, the UDPFS/UDPBD chains load no SMAP driver and
  retry the next time the page refreshes.
