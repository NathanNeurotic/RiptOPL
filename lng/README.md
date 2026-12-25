# Translation guide

## For translators

All translation files moved to the separate repository: <https://github.com/ps2homebrew/Open-PS2-Loader-lang>\\
Provide your submissions there.\\
Languages were moved there for reducing commit stress for the main repository.\\
Check if your `.yml` file has untranslated strings. Example:

```yml
  MENU:
  - untranslated
  - original: Menu
```

You should change this into:

```yml
  MENU: Menu_on_your_language
```

If you want to test your changes:

- run `python3 tools/assets.py fetch`
- make your changes in `lng_src/*.yml`
- run `python3 tools/assets.py lang`
- test generated file from `lng/lang_*.lng`.

## For developers

If you add the language string into the code,\\
propose your changes into `lng/tmpl/_base.yml` with the necessary comments, at the END of the file.\\
A `.lng` file is read by line number and the updater does not replace the LNG folder, so a label added in the middle,\\
removed or moved scrambles every older language file (`.github/scripts/test_lng_append_only.py` checks this).\\
For example, if you add the string `_STR_NETWORK_STARTUP_ERROR`,\\
then you should update the base file like:

```yml
- comment: Generic network error message.
  label: NETWORK_STARTUP_ERROR
  string: '%d: Network startup error.'
```

After running `python3 tools/assets.py lang` propose your changes into [the language repo](https://github.com/ps2homebrew/Open-PS2-Loader-lang).\\
Folder `lng_src` will contain updated files.

It is not recommended to rename or remove already existing strings.\\
In such a case, you will need to edit all language yml files manually.

## Fork-specific strings (the `lng/fork/` overlay)

This fork (RiptOPL) adds many UI strings that don't exist in upstream OPL — the
Neutrino core, MMCE, BDMA, UDPBD, VCD, Coverflow, Favorites, and more. The shared
upstream language repository above doesn't know about those labels, so without help
they would show in **English** in every translated language.

To fill that gap without forking the upstream language files, the fork keeps a small
per-language **translation overlay** under [`lng/fork/`](../lng/fork). Each file is just a
`translations:` map of the fork's labels:

```yml
# lng/fork/French.yml
translations:
  VCD_ON: Affichage des jeux VCD
  COVERFLOW_SETTINGS: Paramètres Coverflow
  NEUTRINO_PATH: Chemin ELF Neutrino
```

During `python3 tools/assets.py lang`, after each upstream `lng_src/<Language>.yml` is merged against
`lng/tmpl/_base.yml`, `tools/lang_compiler.py --overlay_translation_yml` applies the matching
`lng/fork/<Language>.yml`:

- It only **fills gaps.** A label that already carries a real (human) translation in the
  upstream language file is left untouched — the overlay never clobbers upstream work, and
  once upstream translates a label the overlay quietly steps aside.
- It is **idempotent** and **optional** per language: no overlay file simply means English
  fallback for the fork strings, exactly as before.

An overlay file may also carry an `overrides:` map. Those entries are corrections reviewed by a
native speaker and, unlike `translations:`, they **do** replace the upstream string. Use it only for
human-reviewed fixes (for example `lng/fork/Indonesian.yml`); everything else belongs in `translations:`.

```yml
overrides:
  SETTINGS: Pengaturan
```

The bundled overlays are **machine-generated, best-effort** translations — corrections are
very welcome. To fix or add one:

1. Edit `lng/fork/<Language>.yml` (use the English values in `lng/tmpl/_base.yml` as the source).
   Keep technical terms / acronyms / file paths / flags and `%s` `%d` `%i` format specifiers verbatim.
2. Run `python3 tools/assets.py lang`.
3. Check the result in `lng/lang_<Language>.lng`.
