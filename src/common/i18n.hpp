// Translations for the openhouse apps (overlay, installer, dongle manager, updater).
//
// gettext style: the English text is the key. TR("Manage base stations") gives the active language's text, or
// the English one when the catalog has none. Catalogs are .po files, resources/locales/<lang>/<app>.po (common,
// overlay, installer, dongle-manager, updater), all embedded in every app. The English templates,
// resources/locales/<app>.pot, are written from the code by scripts/i18n-extract.py.
//
// The language is shared by every app: a one-word file in the config folder (language.txt, "auto" or a code),
// read again by each running app within a second of a change. "auto" (and no file) is the system's language when
// there's a catalog for it, else English.
//
// Testing: OPENHOUSE_LANGUAGE=<code> overrides the setting; "qps" is a pseudo-language that shows every
// translated string as [[text]], so text missing TR() stands out on a screenshot.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace lh::i18n {

// The text in the active language. The pointer stays valid for the life of the process.
const char* Tr(const char* msgid);
// msgid in a context ("Off" as a power state vs a setting), for translators who need them apart.
const char* TrC(const char* context, const char* msgid);
// Singular / plural by n, with the active language's plural rules (Russian has 3 forms, Japanese 1).
const char* TrN(const char* singular, const char* plural, long n);

// printf into a std::string: Fmt(TR("Mode %d pinned"), m). Whole sentences with placeholders, not pieces glued
// together: a translator can only reorder words within one string.
std::string Fmt(const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// The active language's code ("en", "ru", "zh-Hans"...).
std::string Language();
// The setting: "auto" or a code.
std::string Setting();
// Saves the setting for every app ("auto" or a code); applied here at once. False when it can't be written.
bool SetSetting(const std::string& setting);
// The languages there are catalogs for, English first: code and the language's own name ("Русский").
std::vector<std::pair<std::string, std::string>> Available();
// Picks up a setting another app changed (call it each frame; it looks at the file once a second). True when
// the language changed: text built and cached from TR() should be rebuilt.
bool Poll();

}  // namespace lh::i18n

#define TR(s) ::lh::i18n::Tr(s)
#define TRC(c, s) ::lh::i18n::TrC(c, s)
#define TRN(s, p, n) ::lh::i18n::TrN(s, p, n)
// English on purpose (an ID, a log line, the Debug page): scripts/i18n-wrap.py --check lets it through.
#define NOTR(s) s
