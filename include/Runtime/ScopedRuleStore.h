#pragma once

#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

namespace Krypton::Runtime
{
	// Rules keyed by scope, shared by every effect engine (light, VFX, material, shader, sound):
	//   preview  - unsaved live preview per reference (wins over everything)
	//   byRef    - saved rule for one reference      ("0x123~Mod.esp")
	//   byBase   - saved rule for every copy of a base form
	//   byModel  - saved rule for everything using one .nif
	// The store does no locking: the owning engine guards it with its own mutex.
	// RuleT needs: scope, key, formID, displayName, enabled.
	template <class RuleT>
	class ScopedRuleStore
	{
	public:
		using Map = std::unordered_map<std::string, RuleT>;

		std::unordered_map<RE::FormID, RuleT> preview;
		Map                                   byRef;
		Map                                   byBase;
		Map                                   byModel;
		// Rules brought by mods (Building/ProjectRules.h): for the same scope and key a saved rule wins.
		Map modRef, modBase, modModel;

		static std::string NormalizeKey(EffectScope a_scope, std::string_view a_key)
		{
			return a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		}

		Map& MapFor(EffectScope a_scope)
		{
			switch (a_scope) {
			case EffectScope::BaseForm: return byBase;
			case EffectScope::ModelPath: return byModel;
			default: return byRef;
			}
		}

		const Map& MapFor(EffectScope a_scope) const
		{
			return const_cast<ScopedRuleStore*>(this)->MapFor(a_scope);
		}

		// Saved rule for exactly this scope + key (no fallback).
		std::optional<RuleT> FindSaved(EffectScope a_scope, std::string_view a_key) const
		{
			const auto& map = MapFor(a_scope);
			if (const auto it = map.find(NormalizeKey(a_scope, a_key)); it != map.end()) {
				return it->second;
			}
			return std::nullopt;
		}

		void PutSaved(const RuleT& a_rule) { MapFor(a_rule.scope)[a_rule.key] = a_rule; }

		bool EraseSaved(EffectScope a_scope, std::string_view a_key) { return MapFor(a_scope).erase(NormalizeKey(a_scope, a_key)) > 0; }

		// The rule that applies to a reference: preview > reference > base form > model.
		std::optional<RuleT> Resolve(const RE::TESObjectREFR* a_ref) const
		{
			if (!a_ref) {
				return std::nullopt;
			}
			if (const auto it = preview.find(a_ref->GetFormID()); it != preview.end()) {
				return it->second;
			}
			if (const auto placed = PlacedKeyOf(a_ref); !placed.empty()) {
				if (const auto it = byRef.find(placed); it != byRef.end()) {
					return it->second;
				}
			}
			if (const auto refSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref)); !refSpec.empty()) {
				if (const auto it = byRef.find(refSpec); it != byRef.end()) {
					return it->second;
				}
				if (const auto it = modRef.find(refSpec); it != modRef.end()) {
					return it->second;
				}
			}
			if (const auto* base = a_ref->GetBaseObject(); base) {
				if (const auto baseSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(base)); !baseSpec.empty()) {
					if (const auto it = byBase.find(baseSpec); it != byBase.end()) {
						return it->second;
					}
					if (const auto it = modBase.find(baseSpec); it != modBase.end()) {
						return it->second;
					}
				}
				if (const auto modelKey = NormalizeModelKey(FormUtils::GetModelPath(base)); !modelKey.empty()) {
					if (const auto it = byModel.find(modelKey); it != byModel.end()) {
						return it->second;
					}
					if (const auto it = modModel.find(modelKey); it != modModel.end()) {
						return it->second;
					}
				}
			}
			return std::nullopt;
		}

		std::optional<RuleT> FindPreview(RE::FormID a_refID) const
		{
			if (const auto it = preview.find(a_refID); it != preview.end()) {
				return it->second;
			}
			return std::nullopt;
		}

		// All saved rules, sorted by scope then key (the order of the JSON file).
		std::vector<RuleT> AllSaved() const
		{
			std::vector<RuleT> out;
			out.reserve(SavedCount());
			for (const auto& [k, r] : byRef) out.push_back(r);
			for (const auto& [k, r] : byBase) out.push_back(r);
			for (const auto& [k, r] : byModel) out.push_back(r);
			std::ranges::sort(out, [](const RuleT& a, const RuleT& b) {
				return a.scope != b.scope ? static_cast<int>(a.scope) < static_cast<int>(b.scope) : a.key < b.key;
			});
			return out;
		}

		std::size_t SavedCount() const { return byRef.size() + byBase.size() + byModel.size(); }
		bool        Empty() const { return preview.empty() && byRef.empty() && byBase.empty() && byModel.empty() && modRef.empty() && modBase.empty() && modModel.empty(); }

		void ReplaceMods(std::vector<RuleT> a_rules)
		{
			modRef.clear();
			modBase.clear();
			modModel.clear();
			for (auto& r : a_rules) {
				AddTo(modRef, modBase, modModel, std::move(r));
			}
		}

		// Visits every rule that can be active (previews and saved), stops when a_fn returns true.
		template <class Fn>
		bool AnyRule(Fn&& a_fn) const
		{
			for (const auto& [k, r] : preview) if (a_fn(r)) return true;
			for (const auto& [k, r] : byRef) if (a_fn(r)) return true;
			for (const auto& [k, r] : byBase) if (a_fn(r)) return true;
			for (const auto& [k, r] : byModel) if (a_fn(r)) return true;
			for (const auto* m : { &modRef, &modBase, &modModel }) for (const auto& [k, r] : *m) if (a_fn(r)) return true;
			return false;
		}

		void ReplaceSaved(Map a_ref, Map a_base, Map a_model)
		{
			byRef = std::move(a_ref);
			byBase = std::move(a_base);
			byModel = std::move(a_model);
		}

		// Inserts a loaded rule into the matching map of a load-in-progress triple.
		static void AddTo(Map& a_ref, Map& a_base, Map& a_model, RuleT a_rule)
		{
			switch (a_rule.scope) {
			case EffectScope::BaseForm: a_base[a_rule.key] = std::move(a_rule); break;
			case EffectScope::ModelPath: a_model[a_rule.key] = std::move(a_rule); break;
			default: a_ref[a_rule.key] = std::move(a_rule); break;
			}
		}
	};
}
