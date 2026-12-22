#include "Items/ItemForge.h"
#include "Building/BuildOutput.h"
#include "Core/MainTask.h"
#include "Runtime/EffectCommon.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Items
{
	namespace
	{
		using json = nlohmann::json;

		constexpr std::uint32_t kFirstLocal = 0x800;
		constexpr std::uint32_t kLastLocal = 0xFFF;

		constexpr std::array kFields{
			FieldInfo{ Field::Weight, "weight", UI::TrN("Weight"), UI::TrN("Carry weight."), false, 0.0, 10000.0 },
			FieldInfo{ Field::Value, "value", UI::TrN("Value"), UI::TrN("Base price in gold (merchants adjust it)."), true, 0.0, 1000000.0 },
			FieldInfo{ Field::Damage, "damage", UI::TrN("Damage"), UI::TrN("Base damage before skills, perks and smithing."), true, 0.0, 65535.0 },
			FieldInfo{ Field::Speed, "speed", UI::TrN("Speed"), UI::TrN("Attack speed multiplier (1 = normal)."), false, 0.05, 10.0 },
			FieldInfo{ Field::Reach, "reach", UI::TrN("Reach"), UI::TrN("Melee reach multiplier (1 = normal)."), false, 0.05, 10.0 },
			FieldInfo{ Field::Stagger, "stagger", UI::TrN("Stagger"), UI::TrN("How much a hit staggers the target."), false, 0.0, 10.0 },
			FieldInfo{ Field::CritDamage, "critDamage", UI::TrN("Critical damage"), UI::TrN("Extra damage of a critical hit."), true, 0.0, 65535.0 },
			FieldInfo{ Field::CritMult, "critMult", UI::TrN("Critical multiplier"), UI::TrN("Critical hit damage multiplier."), false, 0.0, 100.0 },
			FieldInfo{ Field::MinRange, "minRange", UI::TrN("Min range"), UI::TrN("Bows and crossbows: shortest aiming range."), false, 0.0, 100000.0 },
			FieldInfo{ Field::MaxRange, "maxRange", UI::TrN("Max range"), UI::TrN("Bows and crossbows: longest aiming range."), false, 0.0, 100000.0 },
			FieldInfo{ Field::ArmorRating, "armor", UI::TrN("Armor rating"), UI::TrN("Base armor rating before skills, perks and smithing."), false, 0.0, 100000.0 },
			FieldInfo{ Field::AmmoDamage, "ammoDamage", UI::TrN("Arrow damage"), UI::TrN("Damage added by the arrow or bolt."), false, 0.0, 10000.0 },
		};
		static_assert(kFields.size() == static_cast<std::size_t>(Field::kCount));

		constexpr std::array kItemTypes{
			RE::FormType::Weapon, RE::FormType::Armor, RE::FormType::Ammo, RE::FormType::Misc, RE::FormType::Book,
			RE::FormType::AlchemyItem, RE::FormType::Ingredient, RE::FormType::KeyMaster, RE::FormType::SoulGem, RE::FormType::Scroll
		};

		std::filesystem::path ReadPath() { return Runtime::GetKryptonDataDir() / "Krypton_Items.json"; }
		std::filesystem::path WritePath() { return Building::Output::PathFor(std::filesystem::path{ "SKSE" } / "Plugins" / "Krypton" / "Krypton_Items.json"); }

		std::optional<Field> FieldByKey(std::string_view a_key)
		{
			for (const auto& f : kFields) {
				if (a_key == f.key) {
					return f.field;
				}
			}
			return std::nullopt;
		}

		void Write(RE::TESForm* a_form, Field a_field, double a_v)
		{
			auto* weap = a_form->As<RE::TESObjectWEAP>();
			switch (a_field) {
			case Field::Weight:
				if (auto* w = a_form->As<RE::TESWeightForm>()) {
					w->weight = static_cast<float>(a_v);
				}
				break;
			case Field::Value:
				if (auto* v = a_form->As<RE::TESValueForm>()) {
					v->value = static_cast<std::int32_t>(std::lround(a_v));
				} else if (auto* alch = a_form->As<RE::AlchemyItem>()) {
					alch->data.costOverride = static_cast<std::int32_t>(std::lround(a_v));
					alch->data.flags.set(RE::AlchemyItem::AlchemyFlag::kCostOverride);
				} else if (auto* ingr = a_form->As<RE::IngredientItem>()) {
					ingr->data.costOverride = static_cast<std::int32_t>(std::lround(a_v));
					ingr->data.flags.set(RE::IngredientItem::IngredientFlag::kCostOverride);
				}
				break;
			case Field::Damage:
				if (auto* d = a_form->As<RE::TESAttackDamageForm>()) {
					d->attackDamage = static_cast<std::uint16_t>(std::clamp(std::lround(a_v), 0L, 65535L));
				}
				break;
			case Field::Speed:
				if (weap) weap->weaponData.speed = static_cast<float>(a_v);
				break;
			case Field::Reach:
				if (weap) weap->weaponData.reach = static_cast<float>(a_v);
				break;
			case Field::Stagger:
				if (weap) weap->weaponData.staggerValue = static_cast<float>(a_v);
				break;
			case Field::CritDamage:
				if (weap) weap->criticalData.damage = static_cast<std::uint16_t>(std::clamp(std::lround(a_v), 0L, 65535L));
				break;
			case Field::CritMult:
				if (weap) weap->criticalData.prcntMult = static_cast<float>(a_v);
				break;
			case Field::MinRange:
				if (weap) weap->weaponData.minRange = static_cast<float>(a_v);
				break;
			case Field::MaxRange:
				if (weap) weap->weaponData.maxRange = static_cast<float>(a_v);
				break;
			case Field::ArmorRating:
				if (auto* armo = a_form->As<RE::TESObjectARMO>()) {
					armo->armorRating = static_cast<std::uint32_t>(std::lround(std::max(0.0, a_v) * 100.0));
				}
				break;
			case Field::AmmoDamage:
				if (auto* ammo = a_form->As<RE::TESAmmo>()) {
					ammo->GetRuntimeData().data.damage = static_cast<float>(a_v);
				}
				break;
			default:
				break;
			}
		}

		void SetFormName(RE::TESForm* a_form, const std::string& a_name)
		{
			if (auto* n = a_form->As<RE::TESFullName>()) {
				n->fullName = a_name.c_str();
			}
		}

		// Copies one component (keywords, model, name...) when both forms have it.
		template <class T>
		void CopyComp(RE::TESForm* a_dst, RE::TESForm* a_src)
		{
			auto* d = a_dst->As<T>();
			auto* s = a_src->As<T>();
			if (d && s) {
				d->CopyComponent(s);
			}
		}

		bool CanHold(RE::TESForm* a_target, RE::TESForm* a_item)
		{
			if (auto* ll = a_target->As<RE::TESLeveledList>()) {
				return ll->GetCanContainFormsOfType(a_item->GetFormType());
			}
			return a_target->As<RE::TESContainer>() != nullptr;
		}

		TargetKind KindOf(const RE::TESForm* a_target)
		{
			if (a_target->Is(RE::FormType::LeveledItem)) {
				return TargetKind::LeveledList;
			}
			if (a_target->Is(RE::FormType::NPC)) {
				return TargetKind::NPC;
			}
			return TargetKind::Container;
		}

		void InsertLeveled(RE::TESLeveledList& a_ll, RE::TESForm* a_item, std::uint16_t a_level, std::uint16_t a_count)
		{
			std::vector<RE::LEVELED_OBJECT> tmp(a_ll.entries.begin(), a_ll.entries.end());
			RE::LEVELED_OBJECT e{};
			e.form = a_item;
			e.level = a_level;
			e.count = a_count;
			e.itemExtra = nullptr;
			const auto at = std::ranges::find_if(tmp, [&](const RE::LEVELED_OBJECT& o) { return o.level > a_level; });
			tmp.insert(at, e);
			a_ll.entries.resize(tmp.size());
			std::ranges::copy(tmp, a_ll.entries.begin());
			a_ll.numEntries = static_cast<std::uint8_t>(tmp.size());
		}

		bool EraseLeveled(RE::TESLeveledList& a_ll, RE::TESForm* a_item, std::uint16_t a_level, std::uint16_t a_count)
		{
			std::vector<RE::LEVELED_OBJECT> tmp(a_ll.entries.begin(), a_ll.entries.end());
			const auto it = std::ranges::find_if(tmp, [&](const RE::LEVELED_OBJECT& o) {
				return o.form == a_item && o.level == a_level && o.count == a_count && !o.itemExtra;
			});
			if (it == tmp.end()) {
				return false;
			}
			tmp.erase(it);
			a_ll.entries.resize(tmp.size());
			std::ranges::copy(tmp, a_ll.entries.begin());
			a_ll.numEntries = static_cast<std::uint8_t>(tmp.size());
			return true;
		}

		void EraseFromContainer(RE::TESContainer& a_cont, RE::TESBoundObject* a_item, std::int32_t a_count)
		{
			for (std::uint32_t i = 0; i < a_cont.numContainerObjects; ++i) {
				auto* e = a_cont.containerObjects[i];
				if (e && e->obj == a_item) {
					if (e->count > a_count) {
						e->count -= a_count;
					} else {
						a_cont.RemoveObjectFromContainer(a_item, e->count);
					}
					return;
				}
			}
		}
	}

	std::span<const FieldInfo> Fields() { return kFields; }
	const FieldInfo&           Info(Field a_field) { return kFields[static_cast<std::size_t>(a_field)]; }

	std::span<const RE::FormType> ItemTypes()
	{
		return kItemTypes;
	}

	bool IsEditableItem(const RE::TESForm* a_form)
	{
		return a_form && std::ranges::find(kItemTypes, a_form->GetFormType()) != kItemTypes.end();
	}

	bool Supports(const RE::TESForm* a_form, Field a_field)
	{
		if (!IsEditableItem(a_form)) {
			return false;
		}
		auto*       f = const_cast<RE::TESForm*>(a_form);
		const auto* weap = f->As<RE::TESObjectWEAP>();
		switch (a_field) {
		case Field::Weight:
			return f->As<RE::TESWeightForm>() != nullptr;
		case Field::Value:
			return f->As<RE::TESValueForm>() || f->As<RE::AlchemyItem>() || f->As<RE::IngredientItem>();
		case Field::Damage:
			return f->As<RE::TESAttackDamageForm>() != nullptr;
		case Field::Speed:
		case Field::Reach:
		case Field::Stagger:
		case Field::CritDamage:
		case Field::CritMult:
			return weap != nullptr;
		case Field::MinRange:
		case Field::MaxRange:
			return weap && weap->IsRanged();
		case Field::ArmorRating:
			return f->As<RE::TESObjectARMO>() != nullptr;
		case Field::AmmoDamage:
			return f->As<RE::TESAmmo>() != nullptr;
		default:
			return false;
		}
	}

	std::optional<double> Read(const RE::TESForm* a_form, Field a_field)
	{
		if (!Supports(a_form, a_field)) {
			return std::nullopt;
		}
		auto* f = const_cast<RE::TESForm*>(a_form);
		auto* weap = f->As<RE::TESObjectWEAP>();
		switch (a_field) {
		case Field::Weight:
			return f->As<RE::TESWeightForm>()->weight;
		case Field::Value:
			if (auto* v = f->As<RE::TESValueForm>()) {
				return v->value;
			}
			return f->GetGoldValue();
		case Field::Damage:
			return f->As<RE::TESAttackDamageForm>()->attackDamage;
		case Field::Speed:
			return weap->weaponData.speed;
		case Field::Reach:
			return weap->weaponData.reach;
		case Field::Stagger:
			return weap->weaponData.staggerValue;
		case Field::CritDamage:
			return weap->criticalData.damage;
		case Field::CritMult:
			return weap->criticalData.prcntMult;
		case Field::MinRange:
			return weap->weaponData.minRange;
		case Field::MaxRange:
			return weap->weaponData.maxRange;
		case Field::ArmorRating:
			return f->As<RE::TESObjectARMO>()->armorRating / 100.0;
		case Field::AmmoDamage:
			return f->As<RE::TESAmmo>()->GetRuntimeData().data.damage;
		default:
			return std::nullopt;
		}
	}

	ItemForge* ItemForge::GetSingleton()
	{
		static ItemForge instance;
		return &instance;
	}

	// ---------------------------------------------------------------- ids and specs

	RE::FormID ItemForge::IdFor(std::uint32_t a_local) const
	{
		return 0xFE000000u | (static_cast<std::uint32_t>(placeholderIndex_) << 12) | (a_local & 0xFFF);
	}

	std::string ItemForge::SpecOf(const RE::TESForm* a_form) const
	{
		if (!a_form) {
			return {};
		}
		const auto id = a_form->GetFormID();
		if (PlaceholderLoaded() && (id & 0xFFFFF000u) == (IdFor(0) & 0xFFFFF000u)) {
			return std::format("0x{:03X}~{}", id & 0xFFF, kPlaceholderName);
		}
		return FormUtils::FormatBosFormSpec(a_form);
	}

	RE::FormID ItemForge::Resolve(std::string_view a_spec) const
	{
		const auto tilde = a_spec.find('~');
		if (tilde != std::string_view::npos && FormUtils::IEquals(FormUtils::Trim(a_spec.substr(tilde + 1)), kPlaceholderName)) {
			if (!PlaceholderLoaded()) {
				return 0;
			}
			try {
				const auto local = static_cast<std::uint32_t>(std::stoul(std::string{ a_spec.substr(0, tilde) }, nullptr, 16));
				const auto id = IdFor(local);
				return RE::TESForm::LookupByID(id) ? id : 0;
			} catch (...) {
				return 0;
			}
		}
		const auto id = FormUtils::ResolveFormSpec(a_spec);
		return id && RE::TESForm::LookupByID(id) ? id : 0;
	}

	std::uint32_t ItemForge::NextLocalLocked() const
	{
		std::set<std::uint32_t> used;
		for (const auto& c : clones_) {
			used.insert(c.local);
			used.insert(c.recipeLocals.begin(), c.recipeLocals.end());
		}
		for (std::uint32_t l = kFirstLocal; l <= kLastLocal; ++l) {
			if (!used.contains(l) && !RE::TESForm::LookupByID(IdFor(l))) {
				return l;
			}
		}
		return 0;
	}

	std::size_t ItemForge::FreeCloneSlots() const
	{
		std::scoped_lock lk(m_);
		std::size_t      used = 0;
		for (const auto& c : clones_) {
			used += 1 + c.recipeLocals.size();
		}
		const std::size_t total = kLastLocal - kFirstLocal + 1;
		return used >= total ? 0 : total - used;
	}

	// ---------------------------------------------------------------- placeholder plugin

	bool ItemForge::PlaceholderFileExists() const
	{
		return !Building::Output::RealPath(std::filesystem::path{ std::string{ kPlaceholderName } }).empty();
	}

	std::filesystem::path ItemForge::CreatePlaceholder(std::string& a_err)
	{
		const auto path = Building::Output::PathFor(std::filesystem::path{ std::string{ kPlaceholderName } });
		try {
			std::vector<std::uint8_t> b;
			const auto put = [&](const void* a_p, std::size_t a_n) {
				const auto* p = static_cast<const std::uint8_t*>(a_p);
				b.insert(b.end(), p, p + a_n);
			};
			const auto put32 = [&](std::uint32_t a_v) { put(&a_v, 4); };
			const auto put16 = [&](std::uint16_t a_v) { put(&a_v, 2); };
			const char author[] = "Krypton";
			put("TES4", 4);
			put32(6 + 12 + 6 + sizeof(author));  // HEDR + CNAM
			put32(0x201);                        // master + light
			put32(0);
			put32(0);
			put16(44);
			put16(0);
			put("HEDR", 4);
			put16(12);
			const float version = 1.7f;
			put(&version, 4);
			put32(0);
			put32(kFirstLocal);
			put("CNAM", 4);
			put16(static_cast<std::uint16_t>(sizeof(author)));
			put(author, sizeof(author));

			std::filesystem::create_directories(path.parent_path());
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
			if (!out) {
				a_err = "Could not write " + FormUtils::PathToUtf8(path);
				logger::error("[Items] {}", a_err);
				return {};
			}
		} catch (const std::exception& e) {
			a_err = e.what();
			logger::error("[Items] Could not write {}: {}", FormUtils::PathToUtf8(path), a_err);
			return {};
		}
		logger::info("[Save] Wrote '{}' (empty light plugin for Krypton's items).", FormUtils::PathToUtf8(path));
		return path;
	}

	// ---------------------------------------------------------------- load / save

	void ItemForge::LoadFile()
	{
		std::scoped_lock lk(m_);
		edits_.clear();
		heldEdits_.clear();
		clones_.clear();
		dist_.clear();

		const auto path = ReadPath();
		std::ifstream in(path, std::ios::binary);
		if (!in) {
			return;
		}
		json j;
		try {
			j = json::parse(in);
		} catch (const std::exception& e) {
			logger::error("[Items] Could not read {}: {}", FormUtils::PathToUtf8(path), e.what());
			Runtime::QuarantineBrokenConfig(path, e.what());
			return;
		}

		for (const auto& c : j.value("clones", json::array())) {
			Clone_ clone;
			try {
				clone.local = static_cast<std::uint32_t>(std::stoul(c.value("id", std::string{}), nullptr, 16));
			} catch (...) {
				continue;
			}
			clone.templateSpec = c.value("template", std::string{});
			clone.editorID = c.value("editorID", std::string{});
			clone.sameLists = c.value("sameLists", true);
			clone.recipes = c.value("recipes", true);
			for (const auto& r : c.value("recipeIDs", json::array())) {
				try {
					clone.recipeLocals.push_back(static_cast<std::uint32_t>(std::stoul(r.get<std::string>(), nullptr, 16)));
				} catch (...) {
				}
			}
			if (clone.local >= kFirstLocal && clone.local <= kLastLocal && !clone.templateSpec.empty()) {
				clones_.push_back(std::move(clone));
			}
		}
		// Edits are resolved after the clones exist (ApplyAll); keep them as json until then.
		for (const auto& e : j.value("edits", json::array())) {
			heldEdits_.push_back(e.dump());
		}
		for (const auto& d : j.value("distribution", json::array())) {
			Distribution r;
			r.item = d.value("item", std::string{});
			r.target = d.value("target", std::string{});
			r.level = static_cast<std::uint16_t>(std::clamp(d.value("level", 1), 1, 65535));
			r.count = static_cast<std::uint16_t>(std::clamp(d.value("count", 1), 1, 65535));
			if (!r.item.empty() && !r.target.empty()) {
				dist_.push_back(std::move(r));
			}
		}
		logger::info("[Items] Read {}: {} edit(s), {} clone(s), {} distribution rule(s).",
			FormUtils::PathToUtf8(path), heldEdits_.size(), clones_.size(), dist_.size());
	}

	bool ItemForge::Save(std::string& a_err)
	{
		json j;
		{
			std::scoped_lock lk(m_);
			j["version"] = 1;
			auto& edits = j["edits"] = json::array();
			for (const auto& [id, e] : edits_) {
				const auto spec = SpecOf(RE::TESForm::LookupByID(id));
				if (spec.empty() || (e.values.empty() && !e.name)) {
					continue;
				}
				json o{ { "form", spec } };
				if (e.name) {
					o["name"] = *e.name;
				}
				for (const auto& [f, v] : e.values) {
					o[Info(f).key] = v;
				}
				edits.push_back(std::move(o));
			}
			for (const auto& h : heldEdits_) {
				try {
					edits.push_back(json::parse(h));
				} catch (...) {
				}
			}
			auto& clones = j["clones"] = json::array();
			for (const auto& c : clones_) {
				if (c.deleted) {
					continue;
				}
				json r = json::array();
				for (const auto l : c.recipeLocals) {
					r.push_back(std::format("0x{:03X}", l));
				}
				clones.push_back({ { "id", std::format("0x{:03X}", c.local) }, { "template", c.templateSpec }, { "editorID", c.editorID },
					{ "sameLists", c.sameLists }, { "recipes", c.recipes }, { "recipeIDs", r } });
			}
			auto& dist = j["distribution"] = json::array();
			for (const auto& d : dist_) {
				dist.push_back({ { "item", d.item }, { "target", d.target }, { "level", d.level }, { "count", d.count } });
			}
			logger::info("[Save] Items requested: {} edit(s) ({} held), {} clone(s), {} distribution rule(s).",
				edits.size(), heldEdits_.size(), clones.size(), dist.size());
		}
		if (!Runtime::WriteTextAtomicWithBackup(WritePath(), Runtime::GetKryptonBackupDir(), "Krypton_Items", j.dump(1, '\t'), a_err)) {
			return false;
		}
		dirty_ = false;
		return true;
	}

	void ItemForge::Discard()
	{
		Core::QueueMainTask([this] {
			UnapplyAll();
			LoadFile();
			ApplyAll();
			dirty_ = false;
			logger::info("[Items] Unsaved item changes discarded.");
		});
	}

	void ItemForge::OnDataLoaded()
	{
		if (loaded_) {
			return;
		}
		loaded_ = true;
		if (auto* dh = RE::TESDataHandler::GetSingleton()) {
			if (const auto* file = dh->LookupLoadedLightModByName(kPlaceholderName)) {
				placeholderIndex_ = file->GetSmallFileCompileIndex();
				logger::info("[Items] {} is loaded (light index {:03X}).", kPlaceholderName, placeholderIndex_);
			} else {
				logger::info("[Items] {} is not in the load order: items cannot be cloned.", kPlaceholderName);
			}
		}
		LoadFile();
		ApplyAll();
	}

	// ---------------------------------------------------------------- applying

	void ItemForge::CaptureOriginalLocked(RE::TESForm* a_form)
	{
		const auto id = a_form->GetFormID();
		if (!origValues_.contains(id)) {
			auto& vals = origValues_[id];
			for (const auto& f : kFields) {
				if (const auto v = Read(a_form, f.field)) {
					vals[f.field] = *v;
				}
			}
		}
		if (!origNames_.contains(id)) {
			if (auto* n = a_form->As<RE::TESFullName>()) {
				origNames_[id] = n->fullName.c_str();
			}
		}
	}

	void ItemForge::ApplyEditLocked(RE::FormID a_form, const Edit& a_edit)
	{
		auto* form = RE::TESForm::LookupByID(a_form);
		if (!form) {
			return;
		}
		CaptureOriginalLocked(form);
		for (const auto& [f, v] : a_edit.values) {
			if (Supports(form, f)) {
				Write(form, f, v);
			}
		}
		if (a_edit.name) {
			SetFormName(form, *a_edit.name);
		}
	}

	RE::TESForm* ItemForge::CreateCloneForm(RE::TESForm* a_template, RE::FormID a_id)
	{
		auto* factory = RE::IFormFactory::GetFormFactoryByType(a_template->GetFormType());
		auto* form = factory ? factory->Create() : nullptr;
		if (!form) {
			return nullptr;
		}
		form->Copy(a_template);  // armor and magic items copy themselves; the rest is done below

		CopyComp<RE::TESFullName>(form, a_template);
		CopyComp<RE::TESModel>(form, a_template);
		CopyComp<RE::TESIcon>(form, a_template);
		CopyComp<RE::BGSMessageIcon>(form, a_template);
		CopyComp<RE::TESValueForm>(form, a_template);
		CopyComp<RE::TESWeightForm>(form, a_template);
		CopyComp<RE::TESAttackDamageForm>(form, a_template);
		CopyComp<RE::TESEnchantableForm>(form, a_template);
		CopyComp<RE::BGSDestructibleObjectForm>(form, a_template);
		CopyComp<RE::BGSEquipType>(form, a_template);
		CopyComp<RE::BGSPickupPutdownSounds>(form, a_template);
		CopyComp<RE::BGSBlockBashData>(form, a_template);
		CopyComp<RE::BGSKeywordForm>(form, a_template);
		CopyComp<RE::TESDescription>(form, a_template);
		CopyComp<RE::TESBipedModelForm>(form, a_template);
		CopyComp<RE::BGSBipedObjectForm>(form, a_template);
		CopyComp<RE::TESRaceForm>(form, a_template);

		if (auto* w = form->As<RE::TESObjectWEAP>()) {
			const auto* t = a_template->As<RE::TESObjectWEAP>();
			w->weaponData = t->weaponData;
			w->criticalData = t->criticalData;
			w->scopeArt = t->scopeArt;
			w->attackSound = t->attackSound;
			w->attackSound2D = t->attackSound2D;
			w->attackLoopSound = t->attackLoopSound;
			w->attackFailSound = t->attackFailSound;
			w->idleSound = t->idleSound;
			w->equipSound = t->equipSound;
			w->unequipSound = t->unequipSound;
			w->impactDataSet = t->impactDataSet;
			w->firstPersonModelObject = t->firstPersonModelObject;
			w->templateWeapon = t->templateWeapon;
			w->embeddedNode = t->embeddedNode;
			w->soundLevel = t->soundLevel;
		} else if (auto* a = form->As<RE::TESObjectARMO>()) {
			const auto* t = a_template->As<RE::TESObjectARMO>();
			a->armorRating = t->armorRating;
			if (a->armorAddons.empty()) {
				for (auto* addon : t->armorAddons) {
					a->armorAddons.push_back(addon);
				}
			}
			a->templateArmor = t->templateArmor;
		} else if (auto* am = form->As<RE::TESAmmo>()) {
			am->GetRuntimeData().data = a_template->As<RE::TESAmmo>()->GetRuntimeData().data;
			am->GetRuntimeData().shortDesc = a_template->As<RE::TESAmmo>()->GetRuntimeData().shortDesc;
		} else if (auto* bk = form->As<RE::TESObjectBOOK>()) {
			bk->data = a_template->As<RE::TESObjectBOOK>()->data;
			bk->inventoryModel = a_template->As<RE::TESObjectBOOK>()->inventoryModel;
		} else if (auto* sg = form->As<RE::TESSoulGem>()) {
			const auto* t = a_template->As<RE::TESSoulGem>();
			sg->linkedSoulGem = t->linkedSoulGem;
			sg->currentSoul = t->currentSoul;
			sg->soulCapacity = t->soulCapacity;
		} else if (auto* al = form->As<RE::AlchemyItem>()) {
			al->data = a_template->As<RE::AlchemyItem>()->data;
		} else if (auto* in = form->As<RE::IngredientItem>()) {
			in->data = a_template->As<RE::IngredientItem>()->data;
		}
		if (auto* b = form->As<RE::TESBoundObject>(); b && a_template->As<RE::TESBoundObject>()) {
			b->boundData = a_template->As<RE::TESBoundObject>()->boundData;
		}

		form->SetFormID(a_id, false);
		if (auto* dh = RE::TESDataHandler::GetSingleton()) {
			dh->GetFormArray(form->GetFormType()).push_back(form);
		}
		return form;
	}

	RE::TESForm* ItemForge::CreateRecipeCopy(RE::BGSConstructibleObject* a_src, RE::TESForm* a_made, RE::FormID a_id)
	{
		auto* factory = RE::IFormFactory::GetFormFactoryByType(RE::FormType::ConstructibleObject);
		auto* form = factory ? factory->Create() : nullptr;
		auto* cobj = form ? form->As<RE::BGSConstructibleObject>() : nullptr;
		if (!cobj) {
			return nullptr;
		}
		cobj->requiredItems.CopyComponent(&a_src->requiredItems);
		cobj->conditions.head = a_src->conditions.head;  // shared: forms are never freed
		cobj->createdItem = a_made;
		cobj->benchKeyword = a_src->benchKeyword;
		cobj->data = a_src->data;
		cobj->SetFormID(a_id, false);
		if (auto* dh = RE::TESDataHandler::GetSingleton()) {
			dh->GetFormArray(RE::FormType::ConstructibleObject).push_back(cobj);
		}
		return cobj;
	}

	void ItemForge::ApplyCloneLocked(Clone_& a_clone)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		const auto tmplID = Resolve(a_clone.templateSpec);
		auto*      tmpl = RE::TESForm::LookupByID(tmplID);
		if (!tmpl || !IsEditableItem(tmpl)) {
			logger::warn("[Items] Clone 0x{:03X} ({}): template '{}' is not loaded; the clone is not created this session.",
				a_clone.local, a_clone.editorID, a_clone.templateSpec);
			return;
		}
		const auto id = IdFor(a_clone.local);
		auto*      form = RE::TESForm::LookupByID(id);
		if (form && form->GetFormType() != tmpl->GetFormType()) {
			logger::error("[Items] Clone 0x{:03X}: FormID {:08X} is already used by another form.", a_clone.local, id);
			return;
		}
		if (!form) {
			form = CreateCloneForm(tmpl, id);
		}
		if (!form) {
			logger::error("[Items] Clone 0x{:03X} ({}): the game could not create a {}.", a_clone.local, a_clone.editorID, FormUtils::GetFormTypeName(tmpl->GetFormType()));
			return;
		}
		a_clone.formID = id;
		a_clone.templateID = tmplID;

		// Recipes: copies of the template's forge and temper recipes, made for the clone.
		a_clone.recipeIDs.clear();
		if (dh) {
			std::vector<RE::BGSConstructibleObject*> sources;
			const auto ours = IdFor(0) & 0xFFFFF000u;
			for (auto* cobj : dh->GetFormArray<RE::BGSConstructibleObject>()) {
				if (cobj && cobj->createdItem == tmpl && (cobj->GetFormID() & 0xFFFFF000u) != ours) {
					sources.push_back(cobj);
				}
			}
			bool changed = false;
			while (a_clone.recipeLocals.size() < sources.size()) {
				const auto l = NextLocalLocked();
				if (!l) {
					break;
				}
				a_clone.recipeLocals.push_back(l);
				changed = true;
			}
			for (std::size_t i = 0; i < sources.size() && i < a_clone.recipeLocals.size(); ++i) {
				const auto rid = IdFor(a_clone.recipeLocals[i]);
				auto*      r = RE::TESForm::LookupByID<RE::BGSConstructibleObject>(rid);
				if (!r && !RE::TESForm::LookupByID(rid)) {
					r = static_cast<RE::BGSConstructibleObject*>(CreateRecipeCopy(sources[i], form, rid));
				}
				if (r) {
					r->createdItem = form;
					r->benchKeyword = (a_clone.recipes && !a_clone.deleted) ? sources[i]->benchKeyword : nullptr;  // no bench: never offered
					a_clone.recipeIDs.push_back(rid);
				}
			}
			if (changed) {
				dirty_ = true;
			}
		}
		logger::info("[Items] Clone {:08X} '{}' of {} ready ({} recipe(s){}).", id, a_clone.editorID, a_clone.templateSpec,
			a_clone.recipeIDs.size(), a_clone.recipes ? "" : ", turned off");
	}

	bool ItemForge::AddEntryLocked(RE::TESForm* a_target, RE::TESBoundObject* a_item, std::uint16_t a_level, std::uint16_t a_count)
	{
		if (!CanHold(a_target, a_item)) {
			return false;
		}
		if (auto* ll = a_target->As<RE::TESLeveledList>()) {
			if (ll->entries.size() >= 255) {
				logger::warn("[Items] Leveled list {:08X} is full (255 entries); {:08X} not added.", a_target->GetFormID(), a_item->GetFormID());
				return false;
			}
			InsertLeveled(*ll, a_item, a_level, a_count);
		} else if (auto* c = a_target->As<RE::TESContainer>()) {
			c->AddObjectToContainer(a_item, a_count, nullptr);
		}
		added_.push_back({ a_target->GetFormID(), a_item->GetFormID(), a_level, a_count });
		return true;
	}

	void ItemForge::RemoveAddedLocked()
	{
		for (auto it = added_.rbegin(); it != added_.rend(); ++it) {
			auto* target = RE::TESForm::LookupByID(it->target);
			auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(it->item);
			if (!target || !item) {
				continue;
			}
			if (auto* ll = target->As<RE::TESLeveledList>()) {
				EraseLeveled(*ll, item, it->level, it->count);
			} else if (auto* c = target->As<RE::TESContainer>()) {
				EraseFromContainer(*c, item, it->count);
			}
		}
		added_.clear();
	}

	void ItemForge::ApplyDistributionsLocked()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}
		std::size_t ok = 0;
		for (const auto& d : dist_) {
			auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(Resolve(d.item));
			auto* target = RE::TESForm::LookupByID(Resolve(d.target));
			if (!item || !target) {
				logger::warn("[Items] Distribution {} -> {}: {} is not loaded.", d.item, d.target, item ? d.target : d.item);
				continue;
			}
			ok += AddEntryLocked(target, item, d.level, d.count) ? 1 : 0;
		}

		// Clones that follow their template: next to it in every leveled list and container.
		std::size_t inherited = 0;
		std::vector<std::pair<RE::TESForm*, RE::TESBoundObject*>> pairs;
		for (const auto& c : clones_) {
			if (c.deleted || !c.sameLists || !c.formID) {
				continue;
			}
			auto* tmpl = RE::TESForm::LookupByID(c.templateID);
			auto* clone = RE::TESForm::LookupByID<RE::TESBoundObject>(c.formID);
			if (tmpl && clone) {
				pairs.emplace_back(tmpl, clone);
			}
		}
		if (!pairs.empty()) {
			struct Hit
			{
				RE::TESForm*        target;
				RE::TESBoundObject* clone;
				std::uint16_t       level;
				std::uint16_t       count;
			};
			std::vector<Hit> hits;
			for (auto* ll : dh->GetFormArray<RE::TESLevItem>()) {
				if (!ll) {
					continue;
				}
				for (const auto& e : ll->entries) {
					for (const auto& [tmpl, clone] : pairs) {
						if (e.form == tmpl) {
							hits.push_back({ ll, clone, e.level, e.count });
						}
					}
				}
			}
			for (auto* cont : dh->GetFormArray<RE::TESObjectCONT>()) {
				if (!cont) {
					continue;
				}
				for (std::uint32_t i = 0; i < cont->numContainerObjects; ++i) {
					const auto* e = cont->containerObjects[i];
					for (const auto& [tmpl, clone] : pairs) {
						if (e && e->obj == tmpl) {
							hits.push_back({ cont, clone, 1, static_cast<std::uint16_t>(std::clamp(e->count, 1, 65535)) });
						}
					}
				}
			}
			for (const auto& h : hits) {
				inherited += AddEntryLocked(h.target, h.clone, h.level, h.count) ? 1 : 0;
			}
		}
		if (ok || inherited) {
			logger::info("[Items] Distribution: {} rule entr(ies) and {} entr(ies) next to clone templates added.", ok, inherited);
		}
	}

	void ItemForge::ApplyAll()
	{
		std::scoped_lock lk(m_);
		std::size_t      created = 0;
		if (PlaceholderLoaded()) {
			for (auto& c : clones_) {
				ApplyCloneLocked(c);
				created += c.formID ? 1 : 0;
			}
		} else if (!clones_.empty()) {
			logger::warn("[Items] {} clone(s) are kept in the file but not created: {} is not loaded.", clones_.size(), kPlaceholderName);
		}

		// Stat edits (now that clones exist they resolve too).
		std::vector<std::string> stillHeld;
		for (const auto& h : heldEdits_) {
			try {
				const auto j = json::parse(h);
				const auto id = Resolve(j.value("form", std::string{}));
				if (!id) {
					stillHeld.push_back(h);
					continue;
				}
				Edit e;
				for (const auto& [k, v] : j.items()) {
					if (k == "name" && v.is_string()) {
						e.name = v.get<std::string>();
					} else if (const auto f = FieldByKey(k); f && v.is_number()) {
						e.values[*f] = v.get<double>();
					}
				}
				edits_[id] = e;
				ApplyEditLocked(id, e);
			} catch (...) {
				stillHeld.push_back(h);
			}
		}
		heldEdits_ = std::move(stillHeld);
		ApplyDistributionsLocked();
		logger::info("[Items] Applied: {} edited item(s), {} clone(s) created, {} edit(s) held for missing plugins.", edits_.size(), created, heldEdits_.size());
	}

	void ItemForge::UnapplyAll()
	{
		std::scoped_lock lk(m_);
		RemoveAddedLocked();
		for (const auto& [id, e] : edits_) {
			auto* form = RE::TESForm::LookupByID(id);
			if (!form) {
				continue;
			}
			if (const auto it = origValues_.find(id); it != origValues_.end()) {
				for (const auto& [f, v] : e.values) {
					if (const auto o = it->second.find(f); o != it->second.end()) {
						Write(form, f, o->second);
					}
				}
			}
			if (e.name) {
				if (const auto o = origNames_.find(id); o != origNames_.end()) {
					SetFormName(form, o->second);
				}
			}
		}
		edits_.clear();
		// Clone forms stay (the game cannot delete forms); their recipes are switched off.
		for (auto& c : clones_) {
			for (const auto rid : c.recipeIDs) {
				if (auto* r = RE::TESForm::LookupByID<RE::BGSConstructibleObject>(rid)) {
					r->benchKeyword = nullptr;
				}
			}
		}
	}

	// ---------------------------------------------------------------- stats

	void ItemForge::SetField(RE::FormID a_form, Field a_field, double a_value)
	{
		const auto& info = Info(a_field);
		a_value = std::clamp(a_value, info.min, info.max);
		if (info.integer) {
			a_value = std::round(a_value);
		}
		Core::QueueMainTask([this, a_form, a_field, a_value] {
			std::scoped_lock lk(m_);
			auto*            form = RE::TESForm::LookupByID(a_form);
			if (!form || !Supports(form, a_field)) {
				return;
			}
			CaptureOriginalLocked(form);
			auto& e = edits_[a_form];
			const auto orig = origValues_[a_form].find(a_field);
			if (orig != origValues_[a_form].end() && std::abs(orig->second - a_value) < 1e-6) {
				e.values.erase(a_field);
			} else {
				e.values[a_field] = a_value;
			}
			Write(form, a_field, a_value);
			dirty_ = true;
		});
	}

	void ItemForge::SetName(RE::FormID a_form, std::string a_name)
	{
		Core::QueueMainTask([this, a_form, name = std::move(a_name)] {
			std::scoped_lock lk(m_);
			auto*            form = RE::TESForm::LookupByID(a_form);
			if (!form || !form->As<RE::TESFullName>()) {
				return;
			}
			CaptureOriginalLocked(form);
			auto& e = edits_[a_form];
			if (origNames_[a_form] == name) {
				e.name.reset();
			} else {
				e.name = name;
			}
			SetFormName(form, name);
			dirty_ = true;
		});
	}

	void ItemForge::ResetField(RE::FormID a_form, Field a_field)
	{
		Core::QueueMainTask([this, a_form, a_field] {
			std::scoped_lock lk(m_);
			auto*            form = RE::TESForm::LookupByID(a_form);
			const auto       ov = origValues_.find(a_form);
			if (!form || ov == origValues_.end()) {
				return;
			}
			if (const auto o = ov->second.find(a_field); o != ov->second.end()) {
				Write(form, a_field, o->second);
			}
			if (const auto e = edits_.find(a_form); e != edits_.end()) {
				e->second.values.erase(a_field);
			}
			dirty_ = true;
		});
	}

	void ItemForge::ResetName(RE::FormID a_form)
	{
		Core::QueueMainTask([this, a_form] {
			std::scoped_lock lk(m_);
			auto*            form = RE::TESForm::LookupByID(a_form);
			const auto       on = origNames_.find(a_form);
			if (!form || on == origNames_.end()) {
				return;
			}
			SetFormName(form, on->second);
			if (const auto e = edits_.find(a_form); e != edits_.end()) {
				e->second.name.reset();
			}
			dirty_ = true;
		});
	}

	void ItemForge::ResetAll(RE::FormID a_form)
	{
		for (const auto& f : kFields) {
			if (IsEdited(a_form, f.field)) {
				ResetField(a_form, f.field);
			}
		}
		if (IsNameEdited(a_form)) {
			ResetName(a_form);
		}
	}

	std::optional<double> ItemForge::Original(RE::FormID a_form, Field a_field) const
	{
		std::scoped_lock lk(m_);
		if (const auto it = origValues_.find(a_form); it != origValues_.end()) {
			if (const auto o = it->second.find(a_field); o != it->second.end()) {
				return o->second;
			}
		}
		return std::nullopt;
	}

	std::optional<std::string> ItemForge::OriginalName(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		if (const auto it = origNames_.find(a_form); it != origNames_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	bool ItemForge::IsEdited(RE::FormID a_form, Field a_field) const
	{
		std::scoped_lock lk(m_);
		const auto       it = edits_.find(a_form);
		return it != edits_.end() && it->second.values.contains(a_field);
	}

	bool ItemForge::IsNameEdited(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		const auto       it = edits_.find(a_form);
		return it != edits_.end() && it->second.name.has_value();
	}

	std::size_t ItemForge::EditCount(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		const auto       it = edits_.find(a_form);
		return it == edits_.end() ? 0 : it->second.values.size() + (it->second.name ? 1 : 0);
	}

	std::vector<RE::FormID> ItemForge::EditedForms() const
	{
		std::scoped_lock        lk(m_);
		std::vector<RE::FormID> out;
		for (const auto& [id, e] : edits_) {
			if (!e.values.empty() || e.name) {
				out.push_back(id);
			}
		}
		return out;
	}

	// ---------------------------------------------------------------- clones

	bool ItemForge::EditorIDTaken(std::string_view a_editorID) const
	{
		std::scoped_lock lk(m_);
		for (const auto& c : clones_) {
			if (!c.deleted && FormUtils::IEquals(c.editorID, a_editorID)) {
				return true;
			}
		}
		return RE::TESForm::LookupByEditorID(std::string{ a_editorID }) != nullptr;
	}

	RE::FormID ItemForge::Clone(RE::FormID a_template, const std::string& a_editorID, const std::string& a_name,
		bool a_sameLists, bool a_recipes, std::string& a_err)
	{
		std::scoped_lock lk(m_);
		if (!PlaceholderLoaded()) {
			a_err = std::string{ kPlaceholderName } + " is not loaded";
			return 0;
		}
		auto* tmpl = RE::TESForm::LookupByID(a_template);
		if (!IsEditableItem(tmpl)) {
			a_err = UI::TrN("This kind of object cannot be cloned");
			return 0;
		}
		const auto spec = SpecOf(tmpl);
		if (spec.empty()) {
			a_err = UI::TrN("The template has no plugin (made at runtime)");
			return 0;
		}
		const auto local = NextLocalLocked();
		if (!local) {
			a_err = std::string{ kPlaceholderName } + " is full";
			return 0;
		}
		Clone_ c;
		c.local = local;
		c.templateSpec = spec;
		c.editorID = a_editorID;
		c.sameLists = a_sameLists;
		c.recipes = a_recipes;
		clones_.push_back(std::move(c));
		auto& clone = clones_.back();
		ApplyCloneLocked(clone);
		if (!clone.formID) {
			clones_.pop_back();
			a_err = UI::TrN("The game could not create the form (see Krypton.log)");
			return 0;
		}
		if (!a_name.empty()) {
			auto* form = RE::TESForm::LookupByID(clone.formID);
			CaptureOriginalLocked(form);
			edits_[clone.formID].name = a_name;
			SetFormName(form, a_name);
		}
		RemoveAddedLocked();
		ApplyDistributionsLocked();
		dirty_ = true;
		logger::info("[Items] Cloned {} as {:08X} '{}'.", spec, clone.formID, a_editorID);
		return clone.formID;
	}

	void ItemForge::DeleteClone(RE::FormID a_clone)
	{
		Core::QueueMainTask([this, a_clone] {
			std::scoped_lock lk(m_);
			const auto       it = std::ranges::find_if(clones_, [&](const Clone_& c) { return c.formID == a_clone && !c.deleted; });
			if (it == clones_.end()) {
				return;
			}
			it->deleted = true;
			for (const auto rid : it->recipeIDs) {
				if (auto* r = RE::TESForm::LookupByID<RE::BGSConstructibleObject>(rid)) {
					r->benchKeyword = nullptr;
				}
			}
			const auto spec = SpecOf(RE::TESForm::LookupByID(a_clone));
			std::erase_if(dist_, [&](const Distribution& d) { return d.item == spec; });
			edits_.erase(a_clone);
			RemoveAddedLocked();
			ApplyDistributionsLocked();
			dirty_ = true;
			logger::info("[Items] Clone {:08X} '{}' deleted (gone from inventories after the next launch).", a_clone, it->editorID);
		});
	}

	void ItemForge::SetCloneOptions(RE::FormID a_clone, bool a_sameLists, bool a_recipes)
	{
		Core::QueueMainTask([this, a_clone, a_sameLists, a_recipes] {
			std::scoped_lock lk(m_);
			const auto       it = std::ranges::find_if(clones_, [&](const Clone_& c) { return c.formID == a_clone && !c.deleted; });
			if (it == clones_.end()) {
				return;
			}
			it->sameLists = a_sameLists;
			it->recipes = a_recipes;
			ApplyCloneLocked(*it);
			RemoveAddedLocked();
			ApplyDistributionsLocked();
			dirty_ = true;
		});
	}

	bool ItemForge::IsClone(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		return std::ranges::any_of(clones_, [&](const Clone_& c) { return c.formID == a_form && !c.deleted; });
	}

	std::optional<CloneInfo> ItemForge::GetClone(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		for (const auto& c : clones_) {
			if (c.formID == a_form && !c.deleted) {
				return CloneInfo{ c.formID, c.templateID, c.editorID, c.sameLists, c.recipes, c.recipeIDs.size() };
			}
		}
		return std::nullopt;
	}

	std::vector<CloneInfo> ItemForge::Clones() const
	{
		std::scoped_lock       lk(m_);
		std::vector<CloneInfo> out;
		for (const auto& c : clones_) {
			if (c.formID && !c.deleted) {
				out.push_back({ c.formID, c.templateID, c.editorID, c.sameLists, c.recipes, c.recipeIDs.size() });
			}
		}
		return out;
	}

	// ---------------------------------------------------------------- distribution

	void ItemForge::AddDistribution(Distribution a_rule)
	{
		Core::QueueMainTask([this, rule = std::move(a_rule)] {
			std::scoped_lock lk(m_);
			auto*            item = RE::TESForm::LookupByID<RE::TESBoundObject>(Resolve(rule.item));
			auto*            target = RE::TESForm::LookupByID(Resolve(rule.target));
			if (!item || !target || !CanHold(target, item)) {
				logger::warn("[Items] Distribution {} -> {} refused (not loaded or the target cannot hold it).", rule.item, rule.target);
				return;
			}
			if (AddEntryLocked(target, item, rule.level, rule.count)) {
				dist_.push_back(rule);
				dirty_ = true;
				logger::info("[Items] {} added to {} (level {}, count {}).", rule.item, rule.target, rule.level, rule.count);
			}
		});
	}

	void ItemForge::RemoveDistribution(std::size_t a_index)
	{
		Core::QueueMainTask([this, a_index] {
			std::scoped_lock lk(m_);
			if (a_index >= dist_.size()) {
				return;
			}
			const auto rule = dist_[a_index];
			dist_.erase(dist_.begin() + static_cast<std::ptrdiff_t>(a_index));
			RemoveAddedLocked();
			ApplyDistributionsLocked();
			dirty_ = true;
			logger::info("[Items] {} removed from {}.", rule.item, rule.target);
		});
	}

	std::vector<Distribution> ItemForge::Distributions() const
	{
		std::scoped_lock lk(m_);
		return dist_;
	}

	std::vector<Appearance> ItemForge::Appearances(RE::FormID a_item) const
	{
		std::vector<Appearance> out;
		auto*                   dh = RE::TESDataHandler::GetSingleton();
		auto*                   item = RE::TESForm::LookupByID(a_item);
		if (!dh || !item) {
			return out;
		}
		std::scoped_lock lk(m_);
		const auto       spec = SpecOf(item);
		// Krypton's own entries, so they can be marked (and removed).
		auto added = added_;
		const auto takeAdded = [&](RE::FormID a_target, std::uint16_t a_level, std::uint16_t a_count, Appearance& a_out) {
			const auto it = std::ranges::find_if(added, [&](const Added& x) {
				return x.target == a_target && x.item == a_item && (a_out.kind != TargetKind::LeveledList || (x.level == a_level && x.count == a_count));
			});
			if (it == added.end()) {
				return;
			}
			a_out.krypton = true;
			const auto* tf = RE::TESForm::LookupByID(a_target);
			const auto  tspec = SpecOf(tf);
			a_out.inherited = true;
			for (std::size_t i = 0; i < dist_.size(); ++i) {
				if (dist_[i].item == spec && dist_[i].target == tspec && dist_[i].level == it->level && dist_[i].count == it->count) {
					a_out.inherited = false;
					a_out.ruleIndex = static_cast<int>(i);
					break;
				}
			}
			added.erase(it);
		};
		for (auto* ll : dh->GetFormArray<RE::TESLevItem>()) {
			if (!ll) {
				continue;
			}
			for (const auto& e : ll->entries) {
				if (e.form == item) {
					Appearance a{ ll->GetFormID(), TargetKind::LeveledList, e.level, e.count };
					takeAdded(ll->GetFormID(), e.level, e.count, a);
					out.push_back(a);
				}
			}
		}
		const auto scanContainer = [&](RE::TESForm* a_form, RE::TESContainer* a_cont) {
			for (std::uint32_t i = 0; i < a_cont->numContainerObjects; ++i) {
				const auto* e = a_cont->containerObjects[i];
				if (e && e->obj == item) {
					Appearance a{ a_form->GetFormID(), KindOf(a_form), 0, static_cast<std::uint16_t>(std::clamp(e->count, 0, 65535)) };
					takeAdded(a_form->GetFormID(), 0, 0, a);
					out.push_back(a);
				}
			}
		};
		for (auto* c : dh->GetFormArray<RE::TESObjectCONT>()) {
			if (c) {
				scanContainer(c, c);
			}
		}
		for (auto* n : dh->GetFormArray<RE::TESNPC>()) {
			if (n) {
				scanContainer(n, n);
			}
		}
		return out;
	}

	std::vector<RecipeView> ItemForge::Recipes(RE::FormID a_item) const
	{
		std::vector<RecipeView> out;
		auto*                   dh = RE::TESDataHandler::GetSingleton();
		auto*                   item = RE::TESForm::LookupByID(a_item);
		if (!dh || !item) {
			return out;
		}
		std::scoped_lock lk(m_);
		for (auto* cobj : dh->GetFormArray<RE::BGSConstructibleObject>()) {
			if (!cobj || cobj->createdItem != item || !cobj->benchKeyword) {
				continue;
			}
			RecipeView r;
			r.formID = cobj->GetFormID();
			r.bench = FormUtils::GetEditorID(cobj->benchKeyword);
			if (r.bench.empty()) {
				r.bench = cobj->benchKeyword->formEditorID.c_str();
			}
			r.made = cobj->data.numConstructed;
			for (std::uint32_t i = 0; i < cobj->requiredItems.numContainerObjects; ++i) {
				const auto* e = cobj->requiredItems.containerObjects[i];
				if (e && e->obj) {
					r.needs.emplace_back(e->obj->GetFormID(), e->count);
				}
			}
			r.krypton = std::ranges::any_of(clones_, [&](const Clone_& c) { return std::ranges::find(c.recipeIDs, r.formID) != c.recipeIDs.end(); });
			out.push_back(std::move(r));
		}
		return out;
	}
}
