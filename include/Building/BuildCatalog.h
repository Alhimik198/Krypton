#pragma once

namespace Krypton::Building
{
	// Every base object that can be placed in the world (statics, furniture, containers, doors,
	// lights, trees, activators, flora, clutter...), for the build-mode search.
	struct CatalogEntry
	{
		RE::FormID   formID{ 0 };
		RE::FormType type{ RE::FormType::None };
		std::string  editorID;
		std::string  name;
		std::string  plugin;
		std::string  model;
		std::string  haystack;  // lower-case "editorID name plugin model" for the search
	};

	class BuildCatalog
	{
	public:
		static BuildCatalog* GetSingleton();

		// Built on the main thread the first time it is asked for; any thread afterwards.
		void RequestBuild();
		bool IsReady() const { return ready_.load(std::memory_order_acquire); }
		const std::vector<CatalogEntry>& Entries() const { return entries_; }  // only once IsReady()
		const CatalogEntry*              Find(RE::FormID a_id) const;          // null until ready / unknown

		static std::span<const RE::FormType> Types();
		static const char*                   TypeLabel(RE::FormType a_type);  // English, pass through Tr()

		// "EditorID" or the name, for lists and the HUD.
		static std::string Label(const RE::TESForm* a_form);

	private:
		BuildCatalog() = default;
		void Build();

		std::vector<CatalogEntry>                      entries_;
		std::unordered_map<RE::FormID, std::size_t>    byID_;
		std::atomic<bool>         ready_{ false };
		std::atomic<bool>         requested_{ false };
	};
}
