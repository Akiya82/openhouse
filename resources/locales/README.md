# Translations

The openhouse apps (overlay, installer, dongle manager, updater) are translated with gettext `.po` files

## Adding a language

1. Make a folder named after the language code, for example `tr` or `pt-BR`, and copy every `.pot` into it as `.po` (`overlay.pot` becomes `tr/overlay.po`).
2. Fill in the header of each file:
   ```
   "Language: tr\n"
   "X-Language-Name: Türkçe\n"
   ```
   `X-Language-Name` is what the language picker shows.
3. Translate each `msgstr`. Leave a string empty to keep it as English
4. Keep the placeholders (`%s`, `%d`, `%%`) in the same order!
5. Open a pull request!

## Updating a language

`scripts/i18n-extract.py` refreshes the `.pot` files and adds new strings to every `.po` (empty). So make sure to run it after adding new text to the apps

## For developers

- UI text goes through `TR("...")`; use `lh::i18n::Fmt(TR("Turn %s off?"), name)` for sentences with values
- `TRN("%d device", "%d devices", n)` for plurals.
- `NOTR("...")` marks text that stays English (IDs, the Debug page). Logs stay English.
- `OPENHOUSE_LANGUAGE=qps` shows every translated string as `[[text]]`, so missing ones stand out.
- CI: `scripts/i18n-wrap.py --check` (no untranslated UI text) and `scripts/i18n-extract.py --check` (template up to date).
