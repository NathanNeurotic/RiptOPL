# Languages / translations — how they work and how to maintain them

RiptOPL's on-screen text is built from three sources that `tools/lang_compiler.py` merges at
build time. This doc explains the pipeline and the exact steps to add or update strings.

## The pieces

| Piece | What it is | Do you edit it? |
|---|---|---|
| `lng/tmpl/_base.yml` | The fork's **master list** of every string + its **English** text. Source of truth. | **Yes** — add strings here. |
| `lng/fork/<Language>.yml` | The fork's **own translations** of fork strings (and overrides). | **Yes** — add translations here. |
| `lng_src/` (git-ignored) | The **upstream** community translations, cloned from [`ps2homebrew/Open-PS2-Loader-lang`](https://github.com/ps2homebrew/Open-PS2-Loader-lang) by `tools/download_lng.sh`. | **No** — upstream owns these. |
| `tools/lang_compiler.py` | The tool that assembles everything into the binary `.lng` files + the C sources. | No (it's the machinery). |

### `_base.yml` entry format
```yaml
- label: MMCE_PREFIX
  string: MMCE Prefix Path
```

### `lng/fork/<Language>.yml` entry format
```yaml
translations:
  MMCE_PREFIX: Chemin du préfixe MMCE
```

## The build flow (`python3 tools/assets.py lang`, all via `tools/lang_compiler.py`)

1. **`--make_header` / `--make_source`** → generate `include/lang_autogen.h` (the `_STR_*`
   enum the code uses) and `src/core/lang_internal.c` (the built-in **English fallback**)
   straight from `_base.yml`. So English is always complete and automatic — you never
   translate English, and a missing translation always falls back to English, never blank.
2. **`--update_translation_yml`** → sync each upstream `lng_src/<Lang>.yml` against
   `_base.yml`; any label it lacks is marked `untranslated`.
3. **`--overlay_translation_yml --overlay lng/fork/<Lang>.yml`** → pour the fork's own
   translations on top. If upstream later translates a label, the overlay quietly steps
   aside (upstream wins). Idempotent — safe to re-run.
4. **`--make_lng`** → compile the merged `.yml` into the binary `lng/lang_<Lang>.lng`.

`lang_autogen.h` and `lang_internal.c` are generated (git-ignored) — never hand-edit them.

## How to ADD a new string

1. Add it to the **END** of `lng/tmpl/_base.yml`, below the APPEND-ONLY banner (~line 923):

   ```yaml
   - label: MY_NEW_SETTING
     string: My New Setting
   ```

   External `lang_*.lng` files are consumed by **line position** (`lang.c`), so inserting a
   label mid-list shifts every later string ID and makes stale user language packs show the
   **wrong text** — never an English fallback.
2. Use `_STR_MY_NEW_SETTING` in code (the enum id is auto-generated).
3. That's enough to ship — it shows English everywhere until translated.

## How to TRANSLATE a string (per language)

Add the key under `translations:` in the target `lng/fork/<Language>.yml`:
```yaml
translations:
  MY_NEW_SETTING: Mon nouveau réglage
```
Repeat per language you want to cover. Untranslated languages fall back to English.

## Important: there is **no auto-translator** in the build

`tools/lang_compiler.py` only *merges* translations that already exist in `lng/fork/*.yml`. The
texts in `lng/fork/` (33 languages) come from **translation passes outside the build**, mostly by
machine. So to keep translations current you must
supply the translated text for `lng/fork/*.yml` yourself (by hand, an external MT tool, or
an assistant) — the build will not invent it.

## Which languages are built, and adding one

The `TRANSLATIONS` list in `tools/assets.py` decides which `lang_<Language>.lng` files get built. A
language exists upstream as `lng_src/<Language>.yml`; to ship it, add its name to that list.

- **Fonts.** A language that needs glyphs the built-in font lacks has a `font_<Language>.ttf` (or
  `.otf`) in the upstream repo's `thirdparty/` folder. `tools/package_edition.py` copies it beside the
  `.lng` in the `RIPTOPL-LANGS` pack, and the loader picks it up from the same folder. (The old
  `tools/lng_pack.sh` is no longer run by any build and does not carry the Japanese font below.)
  A character that font lacks is drawn from the built-in font, such as `« » — …` in Russian.
- **Serbian** has no font upstream, and the built-in font has no `č`, `ć` or `đ`. Serbian Latin uses
  exactly Croatian's letters, so the pack ships `font_Croatian.ttf` as `font_Serbian.ttf`.
  Check a new language's characters against the built-in font before assuming it needs no font.
- **Japanese** ships `third_party/fonts/MPLUS1p-Regular-JIS.ttf` (M PLUS 1p, SIL OFL 1.1, licence in
  `MPLUS1P-OFL.txt`, packed beside it) as `font_Japanese.ttf`, not upstream's `font_Japanese.otf`: that one
  holds only the 325 characters the menu uses, so game titles drew boxes. It covers all of JIS X 0208 (about
  1.3 MB; the Chinese fonts are 5.4 MB) and is rebuilt by `tools/japanese_font_subset.py`. The loader tries
  `.ttf` before `.otf`, so an old `font_Japanese.otf` left in `LNG/` is not used.
- **Arabic** ships `third_party/fonts/DejaVuSans-Arabic.ttf` (DejaVu Sans 2.37, free to use and change, licence in
  the font's own name table) as `font_Arabic.ttf`. Upstream's has no joined letters, so up to 1.0.8 every Arabic
  letter was an empty square: replace an old `font_Arabic.ttf` with the one from the new language pack. Rebuild it with
  `python -m fontTools.subset DejaVuSans.ttf --unicodes=U+20-7E,U+A0-FF,U+600-6FF,U+2010-2026,U+FB50-FDFF,U+FE70-FEFF
  --no-hinting --layout-features= --name-IDs=* --notdef-outline --output-file=third_party/fonts/DejaVuSans-Arabic.ttf`.
- **Fork strings.** A language with no `lng/fork/<Language>.yml` shows
  the fork's own strings in English until someone adds that file.

## Building just the languages

```sh
python3 tools/assets.py fetch   # once: puts the upstream language files into lng_src/
python3 tools/assets.py lang
```
Requires `python3` + `PyYAML` (`py3-yaml`), and network access for `fetch`. CI does this automatically.

## Where the fork strings live

Fork-added strings are the labels in `lng/tmpl/_base.yml` that upstream doesn't have. To
see which are still English-only in a given language, run `python3 tools/assets.py lang` and look for
`untranslated` entries in `lng_src/<Language>.yml` after the overlay step.

## Where language files are found

Language registration grows as needed (no 15-file limit). Precedence, highest first:

1. **Beside the launched ELF (CWD)**, e.g. `mass0:/APPS/APP_RIPTOPL/lang_French.lng`.
2. **CWD/LNG/**, e.g. `mass0:/APPS/APP_RIPTOPL/LNG/lang_French.lng`.
3. **Other locations**: `mc0:/OPL/` and each enabled device's `LNG/` folder.

Only files named `lang_<Name>.lng` (any case) count. A name appears once in the menu; a
higher-priority copy wins, including one whose folder only becomes readable after the storage
drivers mount. A matching `font_<Name>.ttf`/`.otf` beside the file is loaded with it.

The settings folder (and its `LNG/`) counts like the ELF's folder. When you pick a language under
Settings > Language whose file was found only on a game device or server (USB, SMB, UDPFS and so on), RiptOPL offers to keep an offline copy. For the language already in use it offers this once in a session: open the page with Cross and then go on to another page or leave Settings. Declining never changes the selected language. Accepting copies `lang_<Name>.lng` (up to 256 KiB) into the settings folder. If a matching custom font exists, a separate prompt lets you include it (up to 1 MiB) or save space with a text-only cache. Some characters may be missing without the custom font. If the translation cannot be cached there, it tries the already available boot ELF directory, which is also searched at startup. It does not start any additional device.

On a PS2 memory card, the cache checks free clusters before each new file and leaves at least 64 KiB plus directory overhead for settings. Existing files are never overwritten or deleted to make room; identical copies need no new space. A failed new write removes only its own incomplete file. If there is no space or the file cannot be written, RiptOPL reports that the language was not cached without changing the current selection. If only its font cannot be cached, it warns that some glyphs may be missing offline. A language with no matching custom font needs only the small translation file. You can also place the translation and font manually beside the ELF or in its LNG folder on an accessible boot device.

## Right-to-left and CJK text

Credit: [akilluminati47](https://gitlab.com/akilluminati247) (`src/gfx/textshape.cpp`). Arabic and Japanese were checked on a PS2.

- **Arabic and Persian** letters are joined into their presentation forms (lam-alef as one
  letter), and each line is laid out right to left. Latin words and numbers keep their own order,
  and brackets are turned round. Centred Arabic stays centred, and zero-width marks draw nothing.
  The forms table is generated from Unicode 16.0.0.
- **CJK, Thai and Lao** lines may break between letters, but never before closing punctuation or
  before a vowel that belongs to the letter in front of it.
- The settings hint box and message boxes wrap with these rules, break an over-wide word anywhere,
  and never cut a character in half.

A translation needs no markup for any of this: write the text in logical order, as typed. The
language still needs a font that has the glyphs.

## Translations that misread their arguments

Every string in a loaded `.lng` is checked against its English string's printf conversions. A
translation that would read different arguments (upstream French "Auto start" has `%s` where
English has `%i`, which crashed the countdown) is replaced by the English string. The same
conversions, or fewer of them in the same order, are kept.

`python3 tools/audit_translations.py` reports, per language, how many strings are translated and how
many fall back to English. With `--strict` (run by the host tests) it fails on an overlay label the
base does not have, or an overlay string whose conversions differ from English. Community strings
that differ are listed as warnings, since the loader already shows English for them.

The fork overlays were backfilled from the original project's `lng_fork/` translations, only for
labels whose English text is identical here and only where an overlay lacked the label. Galician
and Serbian now have overlays too. These are machine-assisted and still need speaker review. The
Spanish fork overlay (`lng/fork/Spanish.yml`) was completed and verified on real PS2 hardware by
[Rob1ts](https://github.com/Rob1ts) ([#938](https://github.com/NathanNeurotic/RiptOPL/pull/938)), who also
added the labels missing from the 31 others ([#941](https://github.com/NathanNeurotic/RiptOPL/pull/941)).

For **UDPFS Files**, language files on the PC belong directly in the served root's `LNG/` folder
(any case), e.g. `LNG/lang_Portuguese.lng`, with its font beside it. RiptOPL registers that folder
once the server answers, including while a remembered PS1 page is shown. Copy the files out of the
release pack's language subfolder rather than placing the whole pack directory under `LNG/`. This
does not apply to UDPFS IMG or UDPBD disk-image roots.

To keep the menu language available while changing game sources, put the
language file and its matching font beside the RiptOPL ELF or in its `LNG/`
folder. If the saved translation is only on an unavailable device, the menu
can show English until that device answers. Saving other settings preserves
the selected translation.

**Check for Updates** can refresh the language files it has found from the
matching release pack. For files on UDPFS Files, keep the server running
and the files writable through the update. RiptOPL reconnects after the
download to write them to their original locations.
