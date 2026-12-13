#pragma once

#include <format>

namespace Krypton::UI
{
	// Interface languages are plain JSON files in Data/SKSE/Plugins/Krypton/Languages/<code>.json.
	// English is the source language: it is built in and needs no file. Any other file in that
	// folder becomes a selectable language (files starting with '_' are templates and ignored).
	//
	//   {
	//     "code":   "ru",                 // optional, defaults to the file name
	//     "name":   "Русский",            // shown in the language tooltip
	//     "glyphs": ["cyrillic"],         // optional extra font glyph ranges
	//     "font":   "C:/Windows/Fonts/x.ttf", // optional font merged in for those glyphs
	//     "strings": { "English text": "Translation", ... },
	//     "help":    [ { "title": "...", "body": "..." }, ... ]  // optional, else English help
	//   }
	struct LanguageInfo
	{
		std::string              code;   // lower-case, e.g. "en", "ru"
		std::string              name;   // display name
		std::vector<std::string> glyphs; // "cyrillic", "greek", "vietnamese", "thai", "japanese", "korean", "chinese"
		std::string              font;   // optional extra font file
		std::size_t              strings{ 0 };
	};

	struct HelpSectionText
	{
		std::string title;
		std::string body;  // paragraphs separated by '\n'; lines starting with "- " are bullets
	};

	// Scans the language folder once (later calls are no-ops). Called lazily by the functions below.
	void LoadLanguages();

	// Built-in English first, then every loaded file, sorted by code.
	const std::vector<LanguageInfo>& GetLanguages();

	// Active language code ("en" by default).
	std::string GetLanguageCode();
	bool        IsEnglish() noexcept;

	// Switches the active language. Unknown codes fall back to English; returns the code now active.
	std::string SetLanguageCode(std::string_view a_code);

	// Help sections of the active language, or nullptr when it has none (use the English help).
	const std::vector<HelpSectionText>* GetLanguageHelp();

	// Translate an English UI string. With English active this returns the argument unchanged.
	// ImGui ID suffixes ("Label##id", "Label###id") are preserved: only the visible part is looked
	// up. Unknown strings fall back to English. Returned pointers stay valid for the whole session.
	const char* Tr(const char* a_en);

	// Marks an English string for translation without translating it now (for tables built once,
	// e.g. panel titles; pass the stored pointer through Tr() when drawing). Seen by i18n_check.
	constexpr const char* TrN(const char* a_en) { return a_en; }

	// std::format with a translated format string (falls back to English if a translation is malformed).
	template <class... Args>
	std::string TrF(const char* a_fmt, Args&&... a_args)
	{
		try {
			return std::vformat(Tr(a_fmt), std::make_format_args(a_args...));
		} catch (...) {
			try {
				return std::vformat(a_fmt, std::make_format_args(a_args...));
			} catch (...) {
				return a_fmt;
			}
		}
	}
}
