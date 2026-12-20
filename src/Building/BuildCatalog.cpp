#include "Building/BuildCatalog.h"
#include "Core/MainTask.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

namespace Krypton::Building
{
	namespace
	{
		constexpr std::array kTypes{
			RE::FormType::Static,
			RE::FormType::MovableStatic,
			RE::FormType::StaticCollection,
			RE::FormType::Furniture,
			RE::FormType::Container,
			RE::FormType::Door,
			RE::FormType::Light,
			RE::FormType::Tree,
			RE::FormType::Flora,
			RE::FormType::Activator,
			RE::FormType::Misc,
			// Items, for shelves, racks and tables.
			RE::FormType::Weapon,
			RE::FormType::Armor,
			RE::FormType::Book,
			RE::FormType::AlchemyItem,
			RE::FormType::Ingredient,
			RE::FormType::KeyMaster,
			RE::FormType::Ammo,
			RE::FormType::SoulGem,
			RE::FormType::Scroll,
			RE::FormType::Sound,  // sound markers: no model, heard around the spot
		};
	}

	BuildCatalog* BuildCatalog::GetSingleton()
	{
		static BuildCatalog instance;
		return &instance;
	}

	std::span<const RE::FormType> BuildCatalog::Types()
	{
		return kTypes;
	}

	const char* BuildCatalog::TypeLabel(RE::FormType a_type)
	{
		switch (a_type) {
		case RE::FormType::Static: return UI::TrN("Static");
		case RE::FormType::MovableStatic: return UI::TrN("Movable static");
		case RE::FormType::StaticCollection: return UI::TrN("Static collection");
		case RE::FormType::Furniture: return UI::TrN("Furniture");
		case RE::FormType::Container: return UI::TrN("Container");
		case RE::FormType::Door: return UI::TrN("Door");
		case RE::FormType::Light: return UI::TrN("Light");
		case RE::FormType::Tree: return UI::TrN("Tree");
		case RE::FormType::Flora: return UI::TrN("Flora");
		case RE::FormType::Activator: return UI::TrN("Activator");
		case RE::FormType::Misc: return UI::TrN("Clutter");
		case RE::FormType::Weapon: return UI::TrN("Weapon");
		case RE::FormType::Armor: return UI::TrN("Armor");
		case RE::FormType::Book: return UI::TrN("Book");
		case RE::FormType::AlchemyItem: return UI::TrN("Potion / food");
		case RE::FormType::Ingredient: return UI::TrN("Ingredient");
		case RE::FormType::KeyMaster: return UI::TrN("Key");
		case RE::FormType::Ammo: return UI::TrN("Ammo");
		case RE::FormType::SoulGem: return UI::TrN("Soul gem");
		case RE::FormType::Scroll: return UI::TrN("Scroll");
		case RE::FormType::Sound: return UI::TrN("Sound");
		default: return UI::TrN("Other");
		}
	}

	std::string BuildCatalog::Label(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return {};
		}
		if (auto edid = FormUtils::GetEditorID(a_form); !edid.empty()) {
			return edid;
		}
		if (const char* name = a_form->GetName(); name && name[0]) {
			return name;
		}
		return FormUtils::FormatHexFormID(a_form->GetFormID());
	}

	const CatalogEntry* BuildCatalog::Find(RE::FormID a_id) const
	{
		if (!IsReady()) {
			return nullptr;
		}
		const auto it = byID_.find(a_id);
		return it != byID_.end() ? &entries_[it->second] : nullptr;
	}

	void BuildCatalog::RequestBuild()
	{
		if (requested_.exchange(true)) {
			return;
		}
		Core::QueueMainTask([this]() { Build(); });
	}

	void BuildCatalog::Build()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			requested_.store(false);
			return;
		}
		const auto                t0 = std::chrono::steady_clock::now();
		std::vector<CatalogEntry> out;
		for (const auto type : kTypes) {
			// Non-templated GetFormArray: the templated one breaks on classes with a non-zero
			// TESForm base offset (see EffectLibrary).
			for (auto* form : dh->GetFormArray(type)) {
				if (!form || form->IsDeleted()) {
					continue;
				}
				CatalogEntry e;
				e.formID = form->GetFormID();
				e.type = type;
				e.model = FormUtils::GetModelPath(form);
				if (e.model.empty() && type != RE::FormType::Light && type != RE::FormType::Sound) {
					continue;  // nothing to see in the world
				}
				e.editorID = FormUtils::GetEditorID(form);
				if (const char* name = form->GetName(); name) {
					e.name = name;
				}
				e.plugin = FormUtils::GetPluginName(form);
				e.haystack = FormUtils::ToLower(std::format("{} {} {} {} {:08x}", e.editorID, e.name, e.plugin, e.model, e.formID));
				out.push_back(std::move(e));
			}
		}
		std::ranges::sort(out, [](const CatalogEntry& a, const CatalogEntry& b) {
			const auto& ka = a.editorID.empty() ? a.name : a.editorID;
			const auto& kb = b.editorID.empty() ? b.name : b.editorID;
			return _stricmp(ka.c_str(), kb.c_str()) < 0;
		});
		// Plugins in load order, then anything else (dynamic forms...) by name.
		std::unordered_map<std::string, int> counts;
		for (const auto& e : out) {
			++counts[e.plugin];
		}
		std::vector<CatalogPlugin> plugins;
		for (auto* file : dh->files) {
			if (!file) {
				continue;
			}
			std::string name(file->GetFilename());
			if (const auto it = counts.find(name); it != counts.end()) {
				plugins.push_back({ name, FormUtils::ToLower(name), it->second });
				counts.erase(it);
			}
		}
		std::vector<std::string> rest;
		for (const auto& [name, n] : counts) {
			rest.push_back(name);
		}
		std::ranges::sort(rest);
		for (auto& name : rest) {
			plugins.push_back({ name, FormUtils::ToLower(name), counts[name] });
		}
		std::unordered_map<std::string, int> index;
		for (int i = 0; i < static_cast<int>(plugins.size()); ++i) {
			index.emplace(plugins[i].name, i);
		}
		for (auto& e : out) {
			e.pluginIndex = index[e.plugin];
		}
		plugins_ = std::move(plugins);
		entries_ = std::move(out);
		byID_.clear();
		for (std::size_t i = 0; i < entries_.size(); ++i) {
			byID_.emplace(entries_[i].formID, i);
		}
		ready_.store(true, std::memory_order_release);
		logger::info("[Build] Catalog: {} placeable base objects in {} ms.", entries_.size(),
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
	}
}
