#pragma once

#include "UI/Localization.h"

namespace Krypton::UI::Widgets
{
	// ---- Dialogs ---------------------------------------------------------------------------------
	// One modal at a time, drawn by DrawDialogs() at the end of the Krypton window.
	struct DialogChoice
	{
		std::string           label;
		std::function<void()> action;  // may be empty (just closes)
		bool                  danger{ false };
		bool                  primary{ false };
	};

	// Generic modal with up to three buttons plus "Cancel".
	void Ask(std::string a_title, std::string a_body, std::vector<DialogChoice> a_choices);

	// Asks before a destructive action (respects the "confirm dangerous actions" setting).
	void Confirm(std::string a_title, std::string a_body, std::string a_okLabel, std::function<void()> a_onOk);

	bool IsDialogOpen();
	void DrawDialogs();

	// ---- Status messages -------------------------------------------------------------------------
	// Feed the session status every frame; changes become toasts and log entries.
	void TrackStatus(const std::string& a_status);
	void Notify(const std::string& a_text);  // UI-side message (already translated)
	void DrawToasts();                        // bottom-right corner of the screen
	std::vector<std::pair<std::string, std::string>> RecentMessages(std::size_t a_max);  // time and text, newest first. Render thread.
	void DrawStatusBar(const char* a_idleHint);
	std::string TranslateStatus(std::string_view a_status);

	// ---- Small controls --------------------------------------------------------------------------
	void HelpMarker(const char* a_text);  // "(?)" with a tooltip
	void Tooltip(const char* a_text);     // tooltip for the last item (also when disabled)
	// Cut in the middle to a width: names of one family differ at the end.
	std::string FitName(const std::string& a_name, float a_width);
	bool Chip(const char* a_label, bool a_active, const char* a_tooltip = nullptr);
	bool DangerButton(const char* a_label, const ImVec2& a_size = ImVec2(0, 0), bool a_small = false);
	bool PrimaryButton(const char* a_label, const ImVec2& a_size = ImVec2(0, 0), bool a_small = false);
	void SectionTitle(const char* a_text);
	void BulletWrapped(const std::string& a_text);
	// Width of a table column that holds these small buttons side by side (already translated labels).
	float ButtonsWidth(std::initializer_list<const char*> a_labels);
	void Badge(const char* a_text, const ImVec4& a_color);
	bool SearchBox(const char* a_id, char* a_buf, std::size_t a_bufSize, const char* a_hint, float a_width = -1.0f);

	// Human names for rule scopes ("only this object", "all copies", ...).
	const char* ScopeName(int a_scope);  // Runtime::EffectScope as int

	// ---- Search ----------------------------------------------------------------------------------
	// Splits a query into lower-case words. "fire -small" -> must contain "fire", must not contain "small".
	struct Query
	{
		std::vector<std::string> include;
		std::vector<std::string> exclude;
		bool                     Empty() const { return include.empty() && exclude.empty(); }
	};
	Query ParseQuery(std::string_view a_text);

	// Returns -1 when the lower-case haystack does not match, otherwise a relevance score
	// (higher = better: whole-word and prefix hits rank first).
	int MatchScore(std::string_view a_hayLower, const Query& a_q);

	// ---- Textures --------------------------------------------------------------------------------
	// Human name of a lighting texture slot (Runtime::TexSlot order 0..7), translated.
	const char* TextureSlotName(std::size_t a_slot);
	// "textures: color, normal" for the replaced slots ("" when none), translated.
	std::string SummarizeTextures(const std::array<std::string, 8>& a_slots);

	// Tooltip for the last item with a picture of a .dds (read from loose files or BSAs on the first
	// hover, then cached). a_path: "textures\\...\\x.dds" or relative to Data\textures. Cube maps show
	// text only.
	void TexturePreviewTooltip(const std::string& a_path, const std::string& a_text, bool a_cubeMap = false);
	// Tooltip for a whole texture set (BSTextureSet slot order): pictures of the color, normal and
	// glow maps, then every slot's path.
	void TextureSetPreviewTooltip(const std::array<std::string, 8>& a_slots, const std::string& a_text);
}
