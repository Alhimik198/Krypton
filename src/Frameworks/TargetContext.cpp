#include "Frameworks/RuleMatch.h"
#include "Utils/FormUtils.h"

namespace Krypton::Frameworks
{
	namespace
	{
		std::string Lower(const RE::TESForm* a_form)
		{
			return a_form ? FormUtils::ToLower(FormUtils::GetEditorID(a_form)) : std::string{};
		}

		void AddKeywords(TargetContext& a_ctx, const RE::BGSKeywordForm* a_form)
		{
			if (!a_form) {
				return;
			}
			a_form->ForEachKeyword([&](RE::BGSKeyword* a_kw) {
				if (a_kw) {
					a_ctx.keywordIDs.insert(a_kw->GetFormID());
					auto name = FormUtils::ToLower(FormUtils::GetDisplayName(a_kw));
					if (!name.empty() && a_ctx.keywordSetLower.insert(name).second) {
						a_ctx.keywordEdidsLower.push_back(std::move(name));
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		void AddActor(TargetContext& a_ctx, const RE::Actor* a_actor)
		{
			a_ctx.isActor = true;
			a_ctx.actorLevel = static_cast<int>(a_actor->GetLevel());
			a_ctx.isDead = a_actor->IsDead();
			a_ctx.isTeammate = a_actor->IsPlayerTeammate();
			if (const auto* race = a_actor->GetRace(); race) {
				a_ctx.raceFormID = race->GetFormID();
				a_ctx.raceEdidLower = Lower(race);
				AddKeywords(a_ctx, race);
			}
			const_cast<RE::Actor*>(a_actor)->VisitFactions([&](RE::TESFaction* a_fac, std::int8_t) {
				if (a_fac) {
					a_ctx.factionIDs.insert(a_fac->GetFormID());
					if (auto e = Lower(a_fac); !e.empty()) {
						a_ctx.factionEdidsLower.push_back(std::move(e));
					}
				}
				return false;
			});
			for (const auto* spell : a_actor->GetActorRuntimeData().addedSpells) {
				if (spell) {
					a_ctx.appliedDistributedIDs.insert(spell->GetFormID());
				}
			}
			auto* npc = const_cast<RE::TESNPC*>(a_actor->GetActorBase());
			if (!npc) {
				return;
			}
			a_ctx.isFemale = npc->IsFemale();
			a_ctx.isUnique = npc->IsUnique();
			a_ctx.isSummonable = npc->IsSummonable();
			if (npc->npcClass) {
				a_ctx.classFormID = npc->npcClass->GetFormID();
				a_ctx.classEdidLower = Lower(npc->npcClass);
			}
			if (npc->combatStyle) {
				a_ctx.combatStyleFormID = npc->combatStyle->GetFormID();
			}
			if (npc->voiceType) {
				a_ctx.voiceTypeFormID = npc->voiceType->GetFormID();
				a_ctx.voiceTypeEdidLower = Lower(npc->voiceType);
			}
			if (npc->defaultOutfit) {
				a_ctx.defaultOutfitFormID = npc->defaultOutfit->GetFormID();
				a_ctx.appliedDistributedIDs.insert(a_ctx.defaultOutfitFormID);
			}
			if (const auto* sl = npc->GetSpellList(); sl) {
				for (std::uint32_t i = 0; sl->spells && i < sl->numSpells; ++i) {
					if (sl->spells[i]) a_ctx.appliedDistributedIDs.insert(sl->spells[i]->GetFormID());
				}
				for (std::uint32_t i = 0; sl->shouts && i < sl->numShouts; ++i) {
					if (sl->shouts[i]) a_ctx.appliedDistributedIDs.insert(sl->shouts[i]->GetFormID());
				}
			}
			for (std::uint32_t i = 0; npc->perks && i < npc->perkCount; ++i) {
				if (npc->perks[i].perk) a_ctx.appliedDistributedIDs.insert(npc->perks[i].perk->GetFormID());
			}
			a_ctx.isChild = a_ctx.keywordSetLower.contains("actortypechild") || a_ctx.raceEdidLower.find("child") != std::string::npos;
		}
	}

	TargetContext BuildTargetContext(const RE::TESObjectREFR* a_ref)
	{
		TargetContext ctx;
		if (!a_ref) {
			return ctx;
		}
		const auto* base = a_ref->GetBaseObject();
		ctx.refFormID = a_ref->GetFormID();
		ctx.baseFormID = base ? base->GetFormID() : 0;
		ctx.primaryType = base ? base->GetFormType() : a_ref->GetFormType();
		ctx.displayNameLower = FormUtils::ToLower(FormUtils::GetDisplayName(a_ref));
		ctx.baseEdidLower = Lower(base);
		ctx.refEdidLower = Lower(a_ref);
		ctx.basePluginLower = base ? FormUtils::ToLower(FormUtils::GetPluginName(base)) : std::string{};
		ctx.refPluginLower = FormUtils::ToLower(FormUtils::GetPluginName(a_ref));
		if (base) {
			ctx.modelPathLower = FormUtils::ToLower(FormUtils::GetModelPath(base));
			std::ranges::replace(ctx.modelPathLower, '/', '\\');
			AddKeywords(ctx, base->As<RE::BGSKeywordForm>());
		}
		if (const auto* cell = a_ref->GetParentCell(); cell) {
			ctx.parentCellFormID = cell->GetFormID();
		}
		if (const auto* loc = a_ref->GetCurrentLocation(); loc) {
			ctx.locationFormID = loc->GetFormID();
		}
		if (const auto* armor = base ? base->As<RE::TESObjectARMO>() : nullptr; armor) {
			switch (armor->GetArmorType()) {
			case RE::BIPED_MODEL::ArmorType::kLightArmor: ctx.armorTypeLower = "light"; break;
			case RE::BIPED_MODEL::ArmorType::kHeavyArmor: ctx.armorTypeLower = "heavy"; break;
			case RE::BIPED_MODEL::ArmorType::kClothing: ctx.armorTypeLower = "clothing"; break;
			default: break;
			}
		}
		if (const auto* actor = a_ref->As<RE::Actor>(); actor) {
			AddActor(ctx, actor);
		}
		return ctx;
	}
}
