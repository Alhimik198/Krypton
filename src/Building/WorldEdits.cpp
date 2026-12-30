#include "Building/WorldEdits.h"
#include "Building/PlacementStore.h"
#include "Override/OverrideGenerator.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Building
{
	namespace FormKeys
	{
		std::optional<Esl::FormKey> KeyOf(const RE::TESForm* a_form)
		{
			// By the form id, not by the form's file list: for cells the first file listed can be a plugin
			// that only overrides it (seen with 0001A27A: AI Overhaul.esp instead of Skyrim.esm).
			const auto* file = a_form && !a_form->IsDynamicForm() ? FormUtils::GetMasterFile(a_form) : nullptr;
			if (!file) {
				return std::nullopt;
			}
			const auto id = a_form->GetFormID();
			return Esl::FormKey{ std::string{ file->GetFilename() }, file->IsLight() ? (id & 0xFFF) : (id & 0x00FFFFFF) };
		}

		std::optional<Esl::FormKey> FromSpec(std::string_view a_spec)
		{
			const auto tilde = a_spec.find('~');
			if (tilde == std::string_view::npos) {
				return std::nullopt;
			}
			try {
				return Esl::FormKey{ std::string{ FormUtils::Trim(a_spec.substr(tilde + 1)) },
					static_cast<std::uint32_t>(std::stoul(std::string{ a_spec.substr(0, tilde) }, nullptr, 16)) };
			} catch (...) {
				return std::nullopt;
			}
		}

		std::string Winner(const RE::TESForm* a_form)
		{
			auto* file = a_form ? a_form->GetFile(-1) : nullptr;
			return file ? std::string{ file->GetFilename() } : std::string{};
		}

		std::vector<std::string> Others(const RE::TESForm* a_form)
		{
			std::vector<std::string> out;
			const auto               winner = Winner(a_form);
			const auto               add = [&](const std::string& a_name) {
                if (!a_name.empty() && !FormUtils::IEquals(a_name, winner) &&
                    std::ranges::none_of(out, [&](const std::string& o) { return FormUtils::IEquals(o, a_name); })) {
                    out.push_back(a_name);
                }
			};
			auto chain = FormUtils::GetFormOverrideChain(a_form);
			for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
				add(*it);
			}
			if (const auto key = KeyOf(a_form); key) {
				add(key->file);
			}
			return out;
		}

		std::vector<std::string> Sources(const RE::TESForm* a_form, const std::string& a_set)
		{
			auto out = Others(a_form);
			if (auto winner = Winner(a_form); !winner.empty()) {
				out.insert(out.begin(), std::move(winner));
			}
			std::erase_if(out, [&](const std::string& n) { return IsSetPlugin(n, a_set); });
			return out;
		}

		std::string NameOf(const RE::TESForm* a_form)
		{
			const char* n = a_form ? a_form->GetName() : nullptr;
			return n ? n : "";
		}
	}

	namespace WorldEdits
	{
		namespace
		{
			// "Delete object" writes [Transforms] lines with flags(0x800) to Krypton's BOS ini.
			std::vector<std::string> DeletedSpecs()
			{
				std::vector<std::string> out;
				std::ifstream            in(Override::OverrideGenerator::GetOutputIniPath());
				std::string              line;
				bool                     inTransforms = false;
				while (std::getline(in, line)) {
					const auto t = FormUtils::Trim(line);
					if (t.empty() || t[0] == ';' || t[0] == '#') {
						continue;
					}
					if (t[0] == '[') {
						inTransforms = FormUtils::IEquals(t, "[Transforms]");
						continue;
					}
					const auto bar = t.find('|');
					if (inTransforms && bar != std::string::npos && FormUtils::ToLower(t).find("flags(0x00000800)") != std::string::npos) {
						out.push_back(FormUtils::Trim(std::string_view{ t }.substr(0, bar)));
					}
				}
				return out;
			}

			std::mutex                            g_countLock;
			Counts                                g_count;
			std::chrono::steady_clock::time_point g_countAt{};
		}

		Counts Count()
		{
			std::scoped_lock lk(g_countLock);
			const auto       now = std::chrono::steady_clock::now();
			if (g_countAt.time_since_epoch().count() != 0 && now - g_countAt < std::chrono::seconds(3)) {
				return g_count;
			}
			g_countAt = now;
			Counts c;
			for (const auto& r : Runtime::TransformOverrideEngine::GetSingleton()->GetAllRecords()) {
				c.moved += (r.enabled && r.hasTransform && !r.refSpec.empty()) ? 1 : 0;
			}
			c.hidden = DeletedSpecs().size();
			g_count = c;
			return c;
		}

		std::vector<WorldEdit> Collect(const std::vector<WorldEdit>& a_previous, std::size_t& a_skipped,
			const std::function<bool(const std::string&)>& a_wanted, std::vector<WorldEdit>* a_left)
		{
			a_skipped = 0;
			std::map<std::string, WorldEdit> wanted;  // by lower-case spec
			for (const auto& r : Runtime::TransformOverrideEngine::GetSingleton()->GetAllRecords()) {
				if (!r.enabled || !r.hasTransform || r.refSpec.empty()) {
					continue;
				}
				auto& e = wanted[FormUtils::ToLower(r.refSpec)];
				e.refSpec = r.refSpec;
				e.label = r.displayName;
				e.moved = true;
				e.pos = { r.posX, r.posY, r.posZ };
				e.rotDeg = { r.rotX, r.rotY, r.rotZ };
				e.scale = r.scale;
				e.staticLock = r.staticLock;
				e.noCollision = r.disableCollision;
			}
			for (const auto& spec : DeletedSpecs()) {
				auto& e = wanted[FormUtils::ToLower(spec)];
				e.refSpec = spec;
				e.disable = true;
			}
			if (a_wanted) {
				std::erase_if(wanted, [&](const auto& kv) { return !a_wanted(Runtime::NormalizeSpecKey(kv.second.refSpec)); });
			}
			std::map<std::string, const WorldEdit*> before;
			for (const auto& e : a_previous) {
				before[FormUtils::ToLower(e.refSpec)] = &e;
			}

			std::vector<WorldEdit> out;
			for (auto& [key, e] : wanted) {
				auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(FormUtils::ResolveFormSpec(e.refSpec));
				// The cell its record sits in: the grid cell, or the worldspace's persistent cell for a
				// persistent reference outdoors. (GetSaveParentCell() also answers the persistent cell
				// for references the game made persistent while playing, which plugins keep in grid cells.)
				auto* cell = ref ? ref->GetParentCell() : nullptr;
				if (ref && ref->IsPersistent() && cell && !cell->IsInteriorCell()) {
					if (auto* world = cell->GetRuntimeData().worldSpace; world && world->persistentCell) {
						cell = world->persistentCell;
					}
				}
				if (ref && !cell) {
					cell = ref->GetSaveParentCell();
				}
				if (ref && cell && !ref->IsDynamicForm()) {
					e.source = FormKeys::Winner(ref);
					e.cellSpec = FormUtils::FormatBosFormSpec(cell);
					auto* world = cell->IsInteriorCell() ? nullptr : cell->GetRuntimeData().worldSpace;
					e.worldSpec = world ? FormUtils::FormatBosFormSpec(world) : std::string{};
					e.persistentCell = world && world->persistentCell == cell;
					if (const auto* mm = ref->extraList.GetByType<RE::ExtraMapMarker>(); mm && mm->mapData) {
						e.name = mm->mapData->locationName.GetFullName();
					}
					if (e.label.empty()) {
						e.label = FormUtils::GetDisplayName(ref->GetBaseObject() ? static_cast<const RE::TESForm*>(ref->GetBaseObject()) : ref);
					}
				} else if (const auto it = before.find(key); it != before.end()) {
					const auto& b = *it->second;
					e.source = b.source;
					e.name = b.name;
					e.cellSpec = b.cellSpec;
					e.worldSpec = b.worldSpec;
					e.persistentCell = b.persistentCell;
					if (e.label.empty()) {
						e.label = b.label;
					}
				} else {
					++a_skipped;
					logger::info("[ESL] {} is not loaded and was never saved before: left out (visit its cell and save again).", e.refSpec);
					if (a_left) {
						a_left->push_back(std::move(e));
					}
					continue;
				}
				if (e.source.empty() || e.cellSpec.empty()) {
					++a_skipped;
					logger::warn("[ESL] {} left out: no source plugin or cell (source '{}', cell '{}').", e.refSpec, e.source, e.cellSpec);
					if (a_left) {
						a_left->push_back(std::move(e));
					}
					continue;
				}
				logger::info("[ESL] Edit {} '{}': {}{} | record from {} | cell {}{}{} | {}", e.refSpec, e.label, e.disable ? "deleted" : "moved",
					ref ? "" : " (not loaded: from the last save)", e.source, e.cellSpec, e.worldSpec.empty() ? "" : " in ", e.worldSpec,
					e.persistentCell ? "persistent cell" : "grid cell");
				out.push_back(std::move(e));
			}
			logger::info("[ESL] Changes of existing objects: {} to write, {} left out.", out.size(), a_skipped);
			return out;
		}

		void AvoidOwnSource(std::vector<WorldEdit>& a_edits, const std::string& a_set)
		{
			for (auto& e : a_edits) {
				if (!IsSetPlugin(e.source, a_set)) {
					continue;
				}
				const auto own = e.source;
				const auto* ref = RE::TESForm::LookupByID(FormUtils::ResolveFormSpec(e.refSpec));
				if (const auto from = FormKeys::Sources(ref, a_set); !from.empty()) {
					e.source = from.front();
				} else if (const auto key = FormKeys::FromSpec(e.refSpec); key) {
					e.source = key->file;  // not loaded: the plugin that defines it
				}
				logger::info("[ESL] Edit {}: record taken from {}, not from the set's own {}.", e.refSpec, e.source, own);
			}
		}

		nlohmann::json ToJson(const WorldEdit& a_e)
		{
			nlohmann::json j{ { "ref", a_e.refSpec }, { "source", a_e.source }, { "cell", a_e.cellSpec } };
			if (!a_e.label.empty()) {
				j["label"] = a_e.label;
			}
			if (!a_e.worldSpec.empty()) {
				j["world"] = a_e.worldSpec;
			}
			if (a_e.persistentCell) {
				j["persistentCell"] = true;
			}
			if (!a_e.name.empty()) {
				j["name"] = a_e.name;
			}
			if (a_e.moved) {
				j["pos"] = { a_e.pos.x, a_e.pos.y, a_e.pos.z };
				j["rot"] = { a_e.rotDeg.x, a_e.rotDeg.y, a_e.rotDeg.z };
				j["scale"] = a_e.scale;
			}
			if (a_e.disable) {
				j["disable"] = true;
			}
			if (a_e.staticLock) {
				j["staticLock"] = true;
			}
			if (a_e.noCollision) {
				j["noCollision"] = true;
			}
			return j;
		}

		bool Same(const std::vector<WorldEdit>& a, const std::vector<WorldEdit>& b)
		{
			return std::ranges::equal(a, b, [](const WorldEdit& l, const WorldEdit& r) { return ToJson(l) == ToJson(r); });
		}

		std::optional<WorldEdit> FromJson(const nlohmann::json& a_j, bool a_loose)
		{
			if (!a_j.is_object()) {
				return std::nullopt;
			}
			WorldEdit e;
			e.refSpec = a_j.value("ref", std::string{});
			e.source = a_j.value("source", std::string{});
			e.cellSpec = a_j.value("cell", std::string{});
			e.worldSpec = a_j.value("world", std::string{});
			e.persistentCell = a_j.value("persistentCell", false);
			e.label = a_j.value("label", std::string{});
			e.name = a_j.value("name", std::string{});
			e.disable = a_j.value("disable", false);
			e.staticLock = a_j.value("staticLock", false);
			e.noCollision = a_j.value("noCollision", false);
			const auto vec = [&](const char* a_key, RE::NiPoint3& a_out) {
				if (const auto it = a_j.find(a_key); it != a_j.end() && it->is_array() && it->size() == 3) {
					a_out = { (*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>() };
					return true;
				}
				return false;
			};
			e.moved = vec("pos", e.pos);
			vec("rot", e.rotDeg);
			e.scale = a_j.value("scale", 1.0f);
			if (e.refSpec.empty() || (!a_loose && (e.source.empty() || e.cellSpec.empty()))) {
				return std::nullopt;
			}
			return e;
		}
	}
}
