#include "Utils/FormUtils.h"
#include "Building/PlacementStore.h"

namespace Krypton::FormUtils
{
	namespace
	{
		std::mutex                                  g_nativeEdidMutex;
		bool                                        g_nativeEdidBuilt = false;
		std::unordered_map<RE::FormID, std::string> g_nativeEdidByFormID;

		void BuildNativeEditorIDs()  // g_nativeEdidMutex held
		{
			if (g_nativeEdidBuilt) {
				return;
			}
			const auto& [map, lock] = RE::TESForm::GetAllFormsByEditorID();
			if (!map) {
				return;
			}
			RE::BSReadLockGuard guard(lock.get());
			if (map->empty()) {
				return;
			}
			g_nativeEdidByFormID.reserve(map->size());
			for (const auto& [edid, form] : *map) {
				const char* cstr = edid.c_str();
				if (form && cstr && cstr[0] != '\0') {
					g_nativeEdidByFormID.emplace(form->GetFormID(), cstr);
				}
			}
			g_nativeEdidBuilt = true;
			logger::info("[FormUtils] Built reverse native EditorID index ({} entries).", g_nativeEdidByFormID.size());
		}

		std::string LookupNativeEditorID(RE::FormID a_formID)
		{
			if (a_formID == 0) {
				return {};
			}
			std::scoped_lock lk(g_nativeEdidMutex);
			BuildNativeEditorIDs();
			if (const auto it = g_nativeEdidByFormID.find(a_formID); it != g_nativeEdidByFormID.end()) {
				return it->second;
			}
			return {};
		}
	}

	void PrepareEditorIDs()
	{
		static std::once_flag s_once;
		std::call_once(s_once, []() {
			std::thread([]() {
				try {
					std::scoped_lock lk(g_nativeEdidMutex);
					BuildNativeEditorIDs();
				} catch (const std::exception& e) {
					logger::error("[FormUtils] EditorID index failed: {}", e.what());
				}
			}).detach();
		});
	}

	std::string Trim(std::string_view a_str)
	{
		const auto first = a_str.find_first_not_of(" \t\r\n");
		if (first == std::string_view::npos) {
			return {};
		}
		const auto last = a_str.find_last_not_of(" \t\r\n");
		return std::string(a_str.substr(first, last - first + 1));
	}

	std::vector<std::string> Split(std::string_view a_str, std::string_view a_delim)
	{
		std::vector<std::string> result;
		std::size_t              start = 0;
		while (start <= a_str.size()) {
			const auto pos = a_str.find(a_delim, start);
			if (pos == std::string_view::npos) {
				result.emplace_back(a_str.substr(start));
				break;
			}
			result.emplace_back(a_str.substr(start, pos - start));
			start = pos + a_delim.size();
		}
		return result;
	}

	std::string ToLower(std::string_view a_str)
	{
		std::string out(a_str);
		std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
			return static_cast<char>(std::tolower(c));
		});
		return out;
	}

	bool IEquals(std::string_view a_a, std::string_view a_b)
	{
		if (a_a.size() != a_b.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_a.size(); ++i) {
			if (std::tolower(static_cast<unsigned char>(a_a[i])) != std::tolower(static_cast<unsigned char>(a_b[i]))) {
				return false;
			}
		}
		return true;
	}

	bool EndsWithIgnoreCase(std::string_view a_str, std::string_view a_suffix)
	{
		if (a_str.size() < a_suffix.size()) {
			return false;
		}
		return IEquals(a_str.substr(a_str.size() - a_suffix.size()), a_suffix);
	}

	std::string FormatTimestampNow()
	{
		const auto now = std::chrono::system_clock::now();
		const auto t = std::chrono::system_clock::to_time_t(now);
		std::tm    tmBuf{};
		localtime_s(&tmBuf, &t);
		return std::format("{:02d}:{:02d}:{:02d}", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
	}

	std::string FormatDateTimeNow()
	{
		const auto now = std::chrono::system_clock::now();
		const auto t = std::chrono::system_clock::to_time_t(now);
		std::tm    tmBuf{};
		localtime_s(&tmBuf, &t);
		return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}",
			tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
			tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
	}

	std::string FormatFilenameTimestampNow()
	{
		const auto now = std::chrono::system_clock::now();
		const auto msTotal = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
		const auto ms = static_cast<int>(msTotal % 1000);
		const auto t = std::chrono::system_clock::to_time_t(now);
		std::tm    tmBuf{};
		localtime_s(&tmBuf, &t);
		return std::format("{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}_{:03d}",
			tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
			tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, ms);
	}

	std::string PathToUtf8(const std::filesystem::path& a_path)
	{
		try {
			const auto u8 = a_path.u8string();
			return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
		} catch (...) {
			return "<unrepresentable-path>";
		}
	}

	const RE::TESFile* GetMasterFile(const RE::TESForm* a_form)
	{
		return a_form ? GetMasterFile(a_form->GetFormID()) : nullptr;
	}

	const RE::TESFile* GetMasterFile(RE::FormID formID)
	{
		const auto modIndex = static_cast<std::uint8_t>((formID >> 24) & 0xFF);
		if (modIndex == 0xFF) {
			return nullptr;
		}
		auto* dataHandler = RE::TESDataHandler::GetSingleton();
		if (!dataHandler) {
			return nullptr;
		}
		if (modIndex == 0xFE) {
			const auto eslIndex = static_cast<std::uint16_t>((formID >> 12) & 0xFFF);
			return dataHandler->LookupLoadedLightModByIndex(eslIndex);
		}
		return dataHandler->LookupLoadedModByIndex(modIndex);
	}

	std::string GetPluginName(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return "None";
		}
		if (a_form->IsDynamicForm()) {
			return "Dynamic";
		}
		if (const auto* file = GetMasterFile(a_form); file) {
			return std::string(file->GetFilename());
		}
		if (const auto* file0 = a_form->GetFile(0); file0) {
			return std::string(file0->GetFilename());
		}
		return "Unknown";
	}

	std::string TruncateUtf8(std::string_view a_str, std::size_t a_maxChars)
	{
		std::size_t chars = 0;
		std::size_t keep = 0;  // bytes of the first a_maxChars - 1 characters
		for (std::size_t i = 0; i < a_str.size(); ++i) {
			if ((static_cast<unsigned char>(a_str[i]) & 0xC0u) == 0x80u) {
				continue;
			}
			if (++chars == a_maxChars) {
				keep = i;
			} else if (chars > a_maxChars) {
				return std::string(a_str.substr(0, keep)) + "...";
			}
		}
		return std::string(a_str);
	}

	std::size_t GetFormOverrideCount(const RE::TESForm* a_form)
	{
		if (!a_form || a_form->IsDynamicForm()) {
			return 1;
		}
		const auto* master = GetMasterFile(a_form);
		if (const auto* files = a_form->sourceFiles.array; files && !files->empty()) {
			std::size_t count = files->size();
			if (master) {
				const auto mName = master->GetFilename();
				bool       hasMaster = false;
				for (const auto* f : *files) {
					if (f == master || (f && IEquals(f->GetFilename(), mName))) {
						hasMaster = true;
						break;
					}
				}
				if (!hasMaster) {
					++count;
				}
			}
			return count;
		}
		return 1;
	}
	ImU32 PluginColor32(std::string_view a_pluginName)
	{
		if (a_pluginName.empty() || a_pluginName == "Skyrim.esm") {
			return IM_COL32(95, 175, 235, 240);
		}
		if (a_pluginName == "Update.esm" || a_pluginName == "Dawnguard.esm" ||
		    a_pluginName == "HearthFires.esm" || a_pluginName == "Dragonborn.esm") {
			return IM_COL32(125, 200, 145, 240);
		}
		std::uint32_t h = 2166136261u;
		for (unsigned char c : a_pluginName) {
			h ^= static_cast<unsigned char>(std::tolower(c));
			h *= 16777619u;
		}
		const float hue = static_cast<float>(h % 360u) / 360.0f;
		const float sat = 0.72f + static_cast<float>((h >> 12) % 20u) * 0.01f;
		const float val = 0.92f;
		float r = 0.0f, g = 0.0f, b = 0.0f;
		ImGui::ColorConvertHSVtoRGB(hue, sat, val, r, g, b);
		return IM_COL32(
			static_cast<int>(r * 255.0f),
			static_cast<int>(g * 255.0f),
			static_cast<int>(b * 255.0f),
			240);
	}
	std::vector<std::string> GetFormOverrideChain(const RE::TESForm* a_form)
	{
		std::vector<std::string> out;
		const auto* files = a_form ? a_form->sourceFiles.array : nullptr;
		if (!files) {
			return out;
		}
		out.reserve(files->size());
		for (const auto* file : *files) {
			if (file) {
				out.emplace_back(file->GetFilename());
			}
		}
		return out;
	}

	std::string GetEditorID(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return {};
		}

		if (const char* nativeEdid = a_form->GetFormEditorID(); nativeEdid && nativeEdid[0] != '\0') {
			return nativeEdid;
		}

		using _GetFormEditorID = const char* (*)(std::uint32_t);
		static std::atomic<_GetFormEditorID> s_tweaksFunc{ nullptr };
		auto                                 tweaksFunc = s_tweaksFunc.load(std::memory_order_acquire);
		if (!tweaksFunc) {
			// Krypton.dll sorts before po3_Tweaks.dll alphabetically, so poll dynamically until loaded.
			if (const auto mod = ::GetModuleHandleW(L"po3_Tweaks.dll"); mod) {
				if (const auto fn = reinterpret_cast<_GetFormEditorID>(::GetProcAddress(mod, "GetFormEditorID")); fn) {
					s_tweaksFunc.store(fn, std::memory_order_release);
					tweaksFunc = fn;
				}
			}
		}

		if (tweaksFunc) {
			if (const char* edid = tweaksFunc(a_form->GetFormID()); edid && edid[0] != '\0') {
				return edid;
			}
		}

		// Native reverse lookup for forms like BGSSoundDescriptorForm / BGSSoundCategory that register into
		// GetAllFormsByEditorID() via SetFormEditorID without overriding GetFormEditorID() or po3_Tweaks.
		if (auto native = LookupNativeEditorID(a_form->GetFormID()); !native.empty()) {
			return native;
		}
		return {};
	}

	std::string FormatBosFormSpec(const RE::TESForm* a_form)
	{
		return a_form && !a_form->IsDynamicForm() ? FormatBosFormSpec(a_form->GetFormID()) : std::string{};
	}

	std::string FormatBosFormSpec(RE::FormID formID)
	{
		const auto* file = GetMasterFile(formID);
		if (!file) {
			return {};
		}
		if (file->IsLight()) {
			return std::format("0x{:03X}~{}", formID & 0xFFF, file->GetFilename());
		}
		return std::format("0x{:06X}~{}", formID & 0x00FFFFFF, file->GetFilename());
	}

	std::string FormatHexFormID(RE::FormID a_formID)
	{
		return std::format("0x{:08X}", a_formID);
	}

	RE::FormID ResolveFormSpec(std::string_view a_spec)
	{
		const std::string s = Trim(a_spec);
		if (s.empty() || IEquals(s, "NONE")) {
			return 0;
		}
		if (s.starts_with("placed:")) {  // an object placed with Krypton, see Runtime::PlacedKeyOf
			return Building::PlacementStore::GetSingleton()->RefOf(s.substr(7));
		}

		if (const auto tilde = s.find('~'); tilde != std::string::npos) {
			const std::string idPart = Trim(s.substr(0, tilde));
			const std::string modPart = Trim(s.substr(tilde + 1));
			if (idPart.empty() || modPart.empty()) {
				return 0;
			}
			try {
				const auto localID = static_cast<RE::FormID>(std::stoul(idPart, nullptr, 16));
				if (auto* dh = RE::TESDataHandler::GetSingleton(); dh) {
					return dh->LookupFormID(localID, modPart);
				}
			} catch (...) {
				return 0;
			}
			return 0;
		}

		// Check hex FormID
		const bool looksHex = (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ||
		                      std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
		if (looksHex && s.size() <= 10) {
			try {
				const auto rawID = static_cast<RE::FormID>(std::stoul(s, nullptr, 16));
				if (RE::TESForm::LookupByID(rawID)) {
					return rawID;
				}
			} catch (...) {
				// Fallback to EditorID
			}
		}

		if (const auto* form = RE::TESForm::LookupByEditorID(s); form) {
			return form->GetFormID();
		}

		return 0;
	}

	std::string GetModelPath(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return {};
		}
		if (const auto* model = a_form->As<RE::TESModel>(); model) {
			if (const char* path = model->GetModel(); path && path[0] != '\0') {
				return path;
			}
		}
		// Armor has no TESModel: its model on the ground is the world model (male, else female).
		if (const auto* armor = a_form->As<RE::TESObjectARMO>(); armor) {
			for (const auto& world : armor->worldModels) {
				if (const char* path = world.GetModel(); path && path[0] != '\0') {
					return path;
				}
			}
		}
		return {};
	}

	std::string GetFormTypeName(RE::FormType a_type)
	{
		switch (a_type) {
		case RE::FormType::Static:
			return "STAT";
		case RE::FormType::StaticCollection:
			return "SCOL";
		case RE::FormType::MovableStatic:
			return "MSTT";
		case RE::FormType::Tree:
			return "TREE";
		case RE::FormType::Flora:
			return "FLOR";
		case RE::FormType::Furniture:
			return "FURN";
		case RE::FormType::Activator:
			return "ACTI";
		case RE::FormType::TalkingActivator:
			return "TACT";
		case RE::FormType::Container:
			return "CONT";
		case RE::FormType::Door:
			return "DOOR";
		case RE::FormType::Light:
			return "LIGH";
		case RE::FormType::Misc:
			return "MISC";
		case RE::FormType::Book:
			return "BOOK";
		case RE::FormType::Weapon:
			return "WEAP";
		case RE::FormType::Armor:
			return "ARMO";
		case RE::FormType::Ingredient:
			return "INGR";
		case RE::FormType::AlchemyItem:
			return "ALCH";
		case RE::FormType::LeveledItem:
			return "LVLI";
		case RE::FormType::NPC:
			return "NPC_";
		case RE::FormType::ActorCharacter:
			return "ACHR";
		default:
			return std::format("Type({})", static_cast<int>(a_type));
		}
	}

	std::string GetDisplayName(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return "None";
		}
		if (const char* name = a_form->GetName(); name && name[0] != '\0') {
			return name;
		}
		if (auto edid = GetEditorID(a_form); !edid.empty()) {
			return edid;
		}
		return FormatHexFormID(a_form->GetFormID());
	}

	bool IsSafeSwapTarget(const RE::TESObjectREFR* a_ref, std::string& a_outWarning)
	{
		a_outWarning.clear();
		if (!a_ref) {
			a_outWarning = "Null reference";
			return false;
		}
		if (a_ref->As<RE::Actor>() || a_ref->IsPlayerRef()) {
			a_outWarning = "Blocked: Actors/NPCs are not supported for BOS Base Swap";
			return false;
		}
		if (a_ref->IsDynamicForm()) {
			a_outWarning = "Blocked: Dynamic reference (0xFF) cannot be saved into BOS INI";
			return false;
		}
		const auto* base = a_ref->GetBaseObject();
		if (!base) {
			a_outWarning = "Blocked: Reference has no base object";
			return false;
		}

		std::vector<std::string> warns;
		if (a_ref->extraList.HasType<RE::ExtraEnableStateParent>() ||
		    a_ref->extraList.HasType<RE::ExtraEnableStateChildren>()) {
			warns.emplace_back("Linked EnableParent/Child (3D rebuilt via Disable/Enable or MoveTo)");
		}
		if (a_ref->extraList.HasType<RE::ExtraAliasInstanceArray>()) {
			warns.emplace_back("Attached to Quest Alias");
		}
		const auto ft = base->GetFormType();
		if (ft == RE::FormType::Container || ft == RE::FormType::Door || ft == RE::FormType::Activator) {
			warns.emplace_back("Interactive type (" + GetFormTypeName(ft) + ") - check scripts/inventory");
		}

		for (std::size_t i = 0; i < warns.size(); ++i) {
			if (i > 0) {
				a_outWarning += "; ";
			}
			a_outWarning += warns[i];
		}
		return true;
	}
}
