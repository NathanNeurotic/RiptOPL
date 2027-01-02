"""The download tables of every RiptOPL release description (rolling, rolling-ra, rolling-lite, stable).

Built from the files a release actually carries, so the description cannot drift from its assets: every
file gets a row and a link, and a file this module cannot describe stops the publication instead of being
left out. Loaders share one row per build (packed and unpacked, ELF, memory-card PSU and, for RiptOPLite
RetroAchievements, the ZIP with its runtime); every other file gets a row of its own.
"""
import re
from urllib.parse import quote

from build_edition import LEGACY_UNPACKED, UNPAKT
from lite_devices import DEVICES
import xerabora

LOADERS = {
    "RIPTOPL": "RiptOPL, the standard loader.",
    "RIPTOPL-RA": f"RiptOPL with RetroAchievements. {xerabora.built_for()}",
    "RIPTOPL-PADEMU0": "Pad emulation off.",
    "RIPTOPL-DS5": "USB DualSense controller support.",
    "RIPTOPL-EXTRAS": "Right-to-left languages and in-game screenshots.",
    "RIPTOPL-EXTRAS-DS5": "Extras and DualSense together.",
    "RIPTOPL-RA-PADEMU0": f"RetroAchievements, pad emulation off. {xerabora.built_for()}",
    **{f"RIPTOPLITE-{d['title']}": f"RiptOPLite: {d['title']} games only." for d in DEVICES.values()},
    **{f"RIPTOPLITE-RA-{d['title']}": f"RiptOPLite RetroAchievements: {d['title']} games only. Take the ZIP, "
       f"it carries the RA runtime. {xerabora.built_for()}" for d in DEVICES.values()},
}

OTHER = (
    (r"RIPTOPL\.zip", "Full install kit: the loader in its folder, Neutrino and every companion file."),
    (r"RIPTOPL-RetroAchievements\.zip", f"RetroAchievements full install kit, with its RA runtime. {xerabora.built_for()}"),
    (r"RIPTOPL-VARIANTS\.zip", "Pad emulation off, DualSense and extras builds, packed and unpacked, each in its "
     "own folder with a PSU."),
    (r"RIPTOPL-RA-VARIANTS\.zip", "RetroAchievements with pad emulation off, and the RA loaders unpacked, each in "
     f"its own folder with a PSU. {xerabora.built_for()}"),
    (r"RIPTOPL-DEBUG\.zip", "Debug and diagnostic builds for testers. Only RIPTOPL-DEBUGUPDATER has Check for Updates."),
    (r"RIPTOPL-DEBUGUPDATER\.ELF", "Update ELF for RIPTOPL-DEBUGUPDATER (in the DEBUG zip): the bug-report diagnostics with "
     "Check for Updates, so an updater freeze writes RIPTOPL-FREEZE.TXT to the memory card."),
    (r"RIPTOPL-BUGREPORT\.zip", "RiptOPL will not start or freezes? This build shows each start-up step and writes "
     "a report; its README says what to send. No Check for Updates."),
    (r"RIPTOPL(-RA|-LITE)?-LANGS\.zip", "Translations and their fonts. Check for Updates replaces only the ELF: "
     "if you use a translation, replace your LNG folder with this one when menu text looks wrong."),
    (r"RIPTOPL(-RA|-LITE)?-src\.zip", "The exact source code of this build."),
    (r"BUILD-MANIFEST(-RA|-LITE)?\.json", "How it was built: commit, SDK, compiler and every file's hash."),
    (r"LICENSE-USMB2(-RA|-LITE)?\.txt", "usmb2 licence (MIT): full builds and network-enabled RiptOPLite builds embed usmb2 by Ronnie Sahlberg."),
    (r"LICENSE-MBEDTLS(-RA|-LITE)?\.txt", "Mbed TLS licence (Apache-2.0)."),
    (r"SHA256SUMS\.txt", "SHA-256 index read by Check for Updates."),
    (r"SHA256SUMS-ALL\.txt", "SHA-256 of every package, including offline modular builds."),
    (r"RIPTOPL-STABLE\.txt", "Marks this release as stable for Check for Updates."),
)


def link(downloads, name, text=None):
    return f"[{text or name}]({downloads}/{name})"


def unversioned(name, version):
    return name.replace(f"-{version}.zip", ".zip")


def loader_part(name, version):
    """(build, unpacked, kind) for a loader file, else None."""
    plain = unversioned(name, version)
    if plain in LEGACY_UNPACKED:
        return None
    for suffix, kind in ((".ELF", "ELF"), (".psu", "PSU"), (".zip", "ZIP")):
        if plain.endswith(suffix):
            stem = plain[:-len(suffix)]
            if kind == "PSU":
                if not stem.startswith("APP_"):
                    return None
                stem = stem[len("APP_"):]
            unpacked = stem.endswith(UNPAKT)
            build = stem.removesuffix(UNPAKT)
            if build in LOADERS and (kind != "ZIP" or build.startswith("RIPTOPLITE-RA-")):
                return build, unpacked, kind
            return None
    return None


def describe(name, version):
    """(position, text): files are listed in OTHER's order, the old names last."""
    plain = unversioned(name, version)
    if plain in LEGACY_UNPACKED:
        return len(OTHER), (f"The same build as {LEGACY_UNPACKED[plain]}, under its old name (updater compatibility only), so unpacked loaders "
                            "installed before the rename still update.")
    for position, (pattern, text) in enumerate(OTHER):
        if re.fullmatch(pattern, plain):
            return position, text
    raise ValueError(f"no release-table description for {name}")


# The maintainer's notice (2026-11-28) also appears on the README, site, and wiki.
EXPERIMENTAL_NOTICE = ("RetroAchievements and IGR Menu are Experimental, Regular Build Kit Recommended for Best "
                       "Reliability and Compatibility.")


RA_LINK = "[RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/))"

RA_MENTION = re.compile(
    r"(?P<protected>"
    r"^ {0,3}(?P<fence>(?P<marker>\x60|~)(?P=marker){2,})(?![\x60~])[^\n]*\n"
    r".*?(?:^ {0,3}(?P=fence)(?P=marker)*[ \t]*\r?$|\Z)"
    r"|^(?: {4}|\t|\x20{1,3}\t)[^\n]*"
    r"|^ {0,3}\[[^\]\n]+\]:[^\n]*"
    r"|(?<!\x60)(?P<ticks>\x60+)(?!\x60)[^\n]*?(?<!\x60)(?P=ticks)(?!\x60)"
    r"|!?\[[^\]\n]*\](?:[ \t]*\[[^\]\n]*\]|\((?:[^()\n]|\([^()\n]*\))*\))?"
    r"|<!--.*?(?:-->|\Z)"
    r"|<[^>\n]*>|https?://[^\s)\]>]+"
    r")|(?<![\w/-])RetroAchievements(?![\w/-])",
    re.MULTILINE | re.DOTALL,
)


def link_ra_mentions(notes):
    """Link prose while preserving Markdown code, existing links and asset names."""
    return RA_MENTION.sub(lambda m: m.group(0) if m.group("protected") else RA_LINK, notes)


def language_choice(url, *, ra=False):
    return ("RA Language Packs" if ra else "Language Packs", url, "783d70" if ra else "986321")


def language_packs(downloads, names, version, *, ra=False, stable=False):
    """Use the exact attached archive; stable may deduplicate the RA and standard packs."""
    names = set(names)
    standard = f"RIPTOPL-LANGS-{version}.zip"
    if standard not in names:
        raise ValueError(f"missing language pack: {standard}")
    choices = [language_choice(f"{downloads}/{standard}", ra=ra)]
    ra_name = f"RIPTOPL-RA-LANGS-{version}.zip"
    if stable and ra_name in names:
        choices.append(language_choice(f"{downloads}/{ra_name}", ra=True))
    return choices


def latest_language_pack_url(repo, release, assets):
    """Resolve the versioned standard asset for the README; never guess a filename."""
    base = f"https://github.com/{repo}/releases"
    tag = release["tag_name"]
    if release.get("draft") or release.get("prerelease") or not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
        return base + "/latest"
    names = [a["name"] for a in assets if a.get("state") == "uploaded"
             and re.fullmatch(r"RIPTOPL-LANGS-" + re.escape(tag) + r"-[0-9]+\.zip", a["name"])]
    if len(names) != 1:
        return base + "/latest"
    return f"{base}/download/{tag}/{names[0]}"


def badges(choices):
    return " ".join(
        f"[![{label}](https://img.shields.io/badge/{quote(label)}-{color}?style=for-the-badge)]({href})"
        for label, href, color in choices
    )


def notice(kit_url, packs=()):
    """The shared download buttons and compatibility warning."""
    name = kit_url.rsplit("/", 1)[1]
    return (download_buttons(packs) + f"> [!WARNING]\n> ## {EXPERIMENTAL_NOTICE}\n>\n"
            f"> Regular Build Kit: [{name}]({kit_url})\n\n")


def download_buttons(packs=()):
    releases = "https://github.com/NathanNeurotic/RiptOPL/releases"
    choices = (
        ("Latest Stable", releases + "/latest", "176449"),
        ("Latest Rolling", releases + "/tag/rolling", "395362"),
        ("RiptOPLite picker", "https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite", "20598a"),
        ("RetroAchievements Rolling", releases + "/tag/rolling-ra", "783d70"),
    )
    return badges((*choices, *packs)) + "\n\n"


def lite_picker():
    """The dedicated Lite release uses the feature picker rather than a build inventory."""
    return ("## Download RiptOPLite\n\n"
            "[![OPEN RIPTOPLITE DOWNLOAD PICKER]"
            "(https://img.shields.io/badge/OPEN%20RIPTOPLITE%20DOWNLOAD%20PICKER-20598a?style=for-the-badge)]"
            "(https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite)\n\n"
            "Choose your features and download format from the current rolling Lite release. "
            "You do not need to browse the GitHub Assets list.\n\n")


LITE_FEATURES = {"N": "Networking", "H": "Internal HDD", "X": "MX4SIO", "I": "i.LINK", "S": "PSX / PC Card CF",
                 "M": "MMCE"}


def lite_table(names, downloads, version, *, stable=False):
    """A versioned release's RiptOPLite downloads: one row per feature combination."""
    from lite_devices import MODULAR_DEVICES

    names = set(names)

    def cell(*files):
        return " · ".join(link(downloads, name, text) for text, name in files if name in names) or "-"

    rows = []
    for code in MODULAR_DEVICES:
        stem, ra = f"RIPTOPLITE-{code}", f"RIPTOPLITE-RA-{code}"
        if f"{stem}.ELF" not in names:
            continue
        features = ", ".join(LITE_FEATURES[c] for c in code) if code != "CORE" else "Nothing else"
        if "H" in code and "S" in code:
            features += " (DESR DVR)"
        ra_cell = "-"
        if f"{ra}.ELF" in names:
            ra_cell = (cell(("ZIP", f"{ra}-{version}.zip"), ("ELF", f"{ra}.ELF"), ("PSU", f"APP_{ra}.psu"))
                       + "<br>UNPAKT: " + cell(("ZIP", f"{ra}-UNPAKT-{version}.zip"), ("ELF", f"{ra}-UNPAKT.ELF"),
                                               ("PSU", f"APP_{ra}-UNPAKT.psu")))
        rows.append(f"| {code} | {features} "
                    f"| {cell(('ELF', stem + '.ELF'), ('PSU', f'APP_{stem}.psu'))} "
                    f"| {cell(('ELF', stem + '-UNPAKT.ELF'), ('PSU', f'APP_{stem}-UNPAKT.psu'))} | {ra_cell} |")
    if not rows:
        return ""
    heading = ("## RiptOPLite downloads\n\n**RiptOPLite downloads: " + str(len(rows)) + " feature builds**" if stable else
               "<details>\n<summary><strong>RiptOPLite downloads: " + str(len(rows)) + " feature builds</strong></summary>")
    guidance = ("Pick the smallest build that has your devices. All links below are for this stable release. " if stable else
                "Pick the smallest build that has your devices, or use the "
                "[RiptOPLite build picker](https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite). ")
    return (heading +
            "\n\nEvery build plays from USB and uses standard memory cards; the second column is what it adds. "
            + guidance +
            "**ELF** = standalone loader · **PSU** = memory-card install · UNPAKT skips decompression. "
            "RetroAchievements needs Networking; take its ZIP, which carries the RA runtime. "
            + xerabora.built_for() + "\n\n"
            "| Build | Adds | Packed | Unpacked | RetroAchievements (needs N) |\n|---|---|---|---|---|\n"
            + "\n".join(rows) + ("\n\n" if stable else "\n\n</details>\n\n"))


CHANGELOG_OPEN = "<details>\n<summary><strong>Changelog and release information</strong></summary>\n\n"
CHANGELOG_CLOSE = "\n</details>\n\n"
KIT_WHY = "Complete installation kit; recommended for new users."


def tables(names, downloads, version, kit, recommended=(), kit_why=KIT_WHY, modular=False, *, stable=False):
    """Visible download tables; stars identify specific recommended downloads."""
    names = sorted(set(names))
    recommendations = dict(recommended)
    for name in recommendations:
        if name not in names:
            raise ValueError(f"recommended download is not in the release: {name}")
    if kit.startswith("https://"):
        kit_link = f"[Full RiptOPL install kit]({kit})"
    elif kit in names:
        label = ("RetroAchievements install kit" if unversioned(kit, version) == "RIPTOPL-RetroAchievements.zip"
                 else "Full install kit")
        kit_link = link(downloads, kit, label)
    else:
        raise ValueError(f"the full kit is not in the release: {kit}")
    kits = [f"| ★ {kit_link} | {kit_why} |"]
    package_names = {kit}
    for name, why in recommended:
        if unversioned(name, version) == "RIPTOPL-RetroAchievements.zip" and name != kit:
            kits.append(f"| ★ {link(downloads, name, 'RetroAchievements install kit')} | {why} |")
            package_names.add(name)
    out = ["## Downloads", "", "★ = recommended for the stated use. Use these tables instead of GitHub Assets.", "",
           "| Installation kit | Choose this if… |", "|---|---|", *kits]
    if modular and stable:
        out += ["| [RiptOPLite stable download table](#riptoplite-downloads) | "
                "Choose custom features; RetroAchievements requires Networking. |"]
    elif modular:
        out += ["| [RiptOPLite build picker](https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite) | "
                "Choose custom features; RetroAchievements requires Networking. |"]
    builds, others = {}, []
    for name in names:
        if name in package_names:
            continue
        part = loader_part(name, version)
        if part is None:
            others.append((*describe(name, version), name))
        else:
            build, unpacked, kind = part
            builds.setdefault(build, {})[(unpacked, kind)] = name
    order = list(LOADERS)
    rows = []
    for build in sorted(builds, key=order.index):
        files = builds[build]

        def cell(unpacked):
            return " · ".join(("★ " if files[(unpacked, kind)] in recommendations else "") +
                              link(downloads, files[(unpacked, kind)], kind)
                              for kind in ("ELF", "PSU", "ZIP") if (unpacked, kind) in files) or "-"
        description = LOADERS[build]
        if build in ("RIPTOPL", "RIPTOPL-RA"):
            description += " ELF for existing installs; PSU for memory-card installation."
        rows.append(f"| {build} | {description} | {cell(False)} | {cell(True)} |")
    if rows:
        out += ["", f"### Loaders: {len(rows)} builds, packed and unpacked",
                "",
                "**ELF** = standalone loader · **PSU** = memory-card install · **ZIP** = bundled package. "
                "Packed is the usual choice; UNPAKT skips decompression.", "",
                "| Build | What it is | Packed | Unpacked |", "|---|---|---|---|", *rows]
    if others:
        out += ["", f"### Other files: {len(others)}", "",
                "| File | What it is |", "|---|---|",
                *(f"| {link(downloads, name)} | {text} |" for _, text, name in sorted(others))]
    return "\n".join(out) + "\n\n"
