// Copyright (c) 2026, kiwec, All rights reserved.
#include "i18n.h"
#include "Algorithms.h"

// Stub-mode builds get all their i18n behavior
// from i18n.h's passthrough branch, so this TU compiles to empty there.
#if defined(MCENGINE_FEATURE_I18N)

#include "binary_embed.h"
#include "ContainerRanges.h"
#include "Logging.h"
#include "SString.h"
#include "Thread.h"
#include "types.h"

#include <array>
#include <string_view>

namespace i18n {

namespace {

// nullptr while the source language (English) is in use
const Language* current_language{nullptr};
// empty where the .mo file has no translation
std::array<Mc::cstr_view, std::size(TRANSLATABLE_STRINGS)> translations;

struct MOHeader {
    u32 magic;
    u32 version;
    u32 nb_strings;
    u32 orig_offset;
    u32 trans_offset;
    u32 hash_table_size;
    u32 hash_table_offset;
};

struct MOString {
    u32 length;
    u32 offset;
};

// Reference: https://www.gnu.org/software/gettext/manual/html_node/MO-Files.html
void load_translation(const char* data) {
    // "data" is assumed to be well-formed, we will not do any size checks!
    // (should be ok because we build and embed the .mo files during compilation)
    const MOHeader* mo = reinterpret_cast<const MOHeader*>(data);
    assert(mo->magic == 0x950412de || mo->magic == 0xde120495);
    assert(mo->version == 0);

    // In case .mo file is outdated or a translation is missing.
    // Shouldn't happen in releases, but it would be annoying to crash during development.
    translations.fill({});

    const MOString* origs = reinterpret_cast<const MOString*>(data + mo->orig_offset);
    const MOString* trans = reinterpret_cast<const MOString*>(data + mo->trans_offset);

    // .mo files store msgids sorted by strcmp (gettext spec), which matches the byte-order
    // sort of TRANSLATABLE_STRINGS (enforced by a static_assert below). Binary-search per
    // .mo entry: O(M log N) instead of the prior O(M*N) nested scan.
    for(u32 i = 0; i < mo->nb_strings; i++) {
        const std::string_view orig{data + origs[i].offset};

        auto it = Mc::ranges::lower_bound(TRANSLATABLE_STRINGS, orig);
        if(it == std::end(TRANSLATABLE_STRINGS) || *it != orig) continue;

        // the first form, for msgids with plural forms
        const Mc::cstr_view translation{data + trans[i].offset};
        if(!translation.empty()) {
            translations[it - std::begin(TRANSLATABLE_STRINGS)] = translation;
        }
    }

    for(u32 i = 0; i < std::size(TRANSLATABLE_STRINGS); i++) {
        if(translations[i].empty()) {
            debugLog("Failed to find translation for '{}'!", TRANSLATABLE_STRINGS[i]);
        }
    }
}

}  // namespace

// gen_translations.py emits TRANSLATABLE_STRINGS via Python's sorted(set(...)) over the
// .po-decoded msgids, which matches std::string_view::operator< (byte order) for
// well-formed UTF-8. string_index() relies on this sort invariant for its binary search;
// guard it so any future change to the generator that breaks the order fails to compile
// instead of silently making _() return -1 for valid strings.

// (this is moved to the .cpp to avoid redundantly running is_sorted on all strings in every compilation unit that includes it)
static_assert(Mc::is_sorted(std::begin(TRANSLATABLE_STRINGS), std::end(TRANSLATABLE_STRINGS)),
              "TRANSLATABLE_STRINGS must be sorted (string_index relies on binary search)");

std::span<const Language> get_available_languages() { return {std::data(LANGUAGES), std::size(LANGUAGES)}; }

const Language& get_current_language() { return current_language ? *current_language : LANGUAGES[0]; }

void load(std::string_view locale) {
    // The translations[] and current_language globals are read
    // unsynchronized by every _() / tformat() call across all threads. This is safe only
    // because load() runs single-threaded from the main thread (cv::language callback,
    // which fires from convar updates, plus engine->restart() teardown). Wiring this up
    // from a worker thread would race readers; assert here so the invariant fails loudly.
    assert(McThread::is_main_thread());

    // Empty means "no default detected" (e.g. macOS without CoreFoundation, headless Linux
    // with no LANG/LANGUAGE/LC_*). Treat it the same as English so we don't log a noisy
    // "Failed to load locale ''" on every startup.
    if(locale.empty() || locale == "en"sv) {
        current_language = nullptr;
        return;
    }

    // en_US.UTF-8 -> en-US -> en + US
    std::string tag{SString::split(locale, '.')[0]};
    Mc::ranges::replace(tag, '_', '-');
    std::string lang{SString::split(tag, '-')[0]};

    // English is the source language; no .mo blob is embedded for it. Re-check after parsing
    // to catch "en_US", "en_CA", etc. that the literal early-return above misses. "C" and "POSIX"
    // are the libc "no locale set" sentinels - emscripten defaults LANG=C.UTF-8 when neither
    // navigator.language nor a user-set env var is available, so we treat them as English too
    // instead of logging a spurious "Failed to load locale 'C.UTF-8'" on every WASM startup.
    if(lang == "en" || lang == "C" || lang == "POSIX") {
        current_language = nullptr;
        return;
    }

    // prefer the exact locale (pt-BR), then the bare language (fr-CA -> fr), then another region of it (pt-PT -> pt-BR)
    const Language* match = nullptr;
    int best_rank = 0;
    for(const auto& language : LANGUAGES) {
        std::string candidate{language.code};
        Mc::ranges::replace(candidate, '_', '-');
        const int rank = candidate == tag ? 3 : candidate == lang ? 2 : candidate.starts_with(lang + '-') ? 1 : 0;
        if(rank > best_rank) {
            match = &language;
            best_rank = rank;
        }
    }

    if(match) {
        std::string blob_key{"locale_"};
        blob_key.append(match->code);
        assert(ALL_BINMAP.contains(blob_key));
        load_translation(ALL_BINMAP.at(blob_key).data() /* NOLINT(bugprone-suspicious-stringview-data-usage) */);
        current_language = match;
        return;
    }

    current_language = nullptr;
    debugLog("Failed to load locale '{}' (doesn't exist!)", locale);
}

Mc::cstr_view translate(int index, Mc::cstr_view original) {
    if(!current_language || index == -1 || translations[index].empty()) return original;
    return translations[index];
}

}  // namespace i18n

#endif  // MCENGINE_FEATURE_I18N
