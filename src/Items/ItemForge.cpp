#include "Items/ItemForge.h"
#include "Building/BuildOutput.h"
#include "Building/EslWriter.h"
#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Core/MainTask.h"
#include "History/EditHistory.h"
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

		constexpr const char* kItem = "item";
		constexpr const char* kClone = "clone";
		constexpr const char* kLoot = "loot";

		std::string Norm(std::string_view a_spec) { return FormUtils::ToLower(FormUtils::Trim(a_spec)); }
		std::string IdOf(std::string_view a_kind, std::string_view a_key) { return std::format("{}|base|{}", a_kind, Norm(a_key)); }
		bool        Is(const std::string& a_id, std::string_view a_kind) { return a_id.starts_with(std::string(a_kind) + "|"); }
		std::string KeyOf(const std::string& a_id)
		{
			const auto a = a_id.find('|');
			const auto b = a == std::string::npos ? a : a_id.find('|', a + 1);
			return b == std::string::npos ? std::string{} : a_id.substr(b + 1);
		}
		// Names may hold bytes that are no UTF-8.
		std::string Text(const json& a_j) { return a_j.dump(-1, ' ', false, json::error_handler_t::replace); }

		std::uint32_t Hex(const std::string& a_text)
		{
			try {
				return static_cast<std::uint32_t>(std::stoul(a_text, nullptr, 16));
			} catch (...) {
				return 0;
			}
		}

		// "0x800~krypton_items.esl"
		std::pair<std::uint32_t, std::string> SplitSpec(std::string_view a_spec)
		{
			const auto tilde = a_spec.find('~');
			return tilde == std::string_view::npos ? std::pair<std::uint32_t, std::string>{} :
			                                         std::pair{ Hex(std::string{ a_spec.substr(0, tilde) }), Norm(a_spec.substr(tilde + 1)) };
		}
		bool OfPlaceholder(std::string_view a_spec) { return SplitSpec(a_spec).second == Norm(kPlaceholderName); }

		// First FormID of a loaded light plugin, 0: not loaded (as one).
		std::uint32_t LightBase(std::string_view a_file)
		{
			auto*       dh = RE::TESDataHandler::GetSingleton();
			const auto* file = dh ? dh->LookupLoadedLightModByName(a_file) : nullptr;
			return file ? 0xFE000000u | (static_cast<std::uint32_t>(file->GetSmallFileCompileIndex()) << 12) : 0;
		}

		std::string NewUid()
		{
			std::random_device rd;
			return std::format("{:08x}{:08x}", rd(), rd());
		}

		std::optional<Field> FieldByKey(std::string_view a_key)
		{
			for (const auto& f : kFields) {
				if (FormUtils::IEquals(a_key, f.key)) {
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

	// ---------------------------------------------------------------- rules

	struct ItemForge::CloneRule
	{
		std::string                key;           // "0x800~krypton_items.esl"
		std::string                templateSpec;
		std::string                editorID;
		std::string                uid;           // the same one here and in the exported mod
		bool                       sameLists{ true };
		bool                       recipes{ true };
		std::vector<std::uint32_t> recipeLocals;  // numbers of the copied recipes
	};

	struct ItemForge::Loot : Distribution
	{
		int n{ 1 };  // the same thing added twice
	};

	struct ItemForge::Codec
	{
		static json Head(const char* a_kind, const std::string& a_key) { return { { "kind", a_kind }, { "scope", "base" }, { "key", Norm(a_key) } }; }

		// One rule for each stat, so that every one belongs to the project it was changed in. Key: "<item>#<stat>".
		// Without a value it holds off the rule of a mod.
		static std::string FieldKey(const std::string& a_item, const char* a_field) { return Norm(a_item) + "#" + Norm(a_field); }
		static std::string FieldText(const std::string& a_item, const char* a_field, const json& a_value)
		{
			auto j = Head(kItem, FieldKey(a_item, a_field));
			j["value"] = a_value;
			return Text(j);
		}
		static std::pair<std::string, std::string> FieldRule(const std::string& a_item, const char* a_field, const json& a_value)
		{
			return { IdOf(kItem, FieldKey(a_item, a_field)), FieldText(a_item, a_field, a_value) };
		}
		static constexpr const char* kName = "name";

		static Rules Of(const std::string& a_item, const Edit& a_e)
		{
			Rules out;
			for (const auto& [f, v] : a_e.values) {
				out.insert(FieldRule(a_item, Info(f).key, v));
			}
			if (a_e.name) {
				out.insert(FieldRule(a_item, kName, *a_e.name));
			}
			return out;
		}

		// Puts the value of a rule into a_e; false: there is none (held off).
		static bool Take(const std::string& a_id, const std::string& a_text, Edit& a_e)
		{
			const auto j = json::parse(a_text);
			const auto value = j.value("value", json());
			const auto field = a_id.substr(a_id.rfind('#') + 1);
			if (field == kName && value.is_string()) {
				a_e.name = value.get<std::string>();
				return true;
			}
			if (const auto f = FieldByKey(field); f && value.is_number()) {
				a_e.values[*f] = value.get<double>();
				return true;
			}
			return false;
		}

		static std::string Clone(const CloneRule& a_c)
		{
			auto j = Head(kClone, a_c.key);
			j["template"] = Norm(a_c.templateSpec);
			j["editorID"] = a_c.editorID;
			j["sameLists"] = a_c.sameLists;
			j["recipes"] = a_c.recipes;
			j["uid"] = a_c.uid;
			auto& ids = j["recipeIDs"] = json::array();
			for (const auto l : a_c.recipeLocals) {
				ids.push_back(std::format("0x{:03X}", l));
			}
			return Text(j);
		}
		static CloneRule Clone(const std::string& a_text)
		{
			const auto j = json::parse(a_text);
			CloneRule  c;
			c.key = Norm(j.at("key").get<std::string>());
			c.templateSpec = j.value("template", std::string{});
			c.editorID = j.value("editorID", std::string{});
			c.uid = j.value("uid", std::string{});
			c.sameLists = j.value("sameLists", true);
			c.recipes = j.value("recipes", true);
			for (const auto& r : j.value("recipeIDs", json::array())) {
				if (const auto l = Hex(r.get<std::string>()); l >= kFirstLocal && l <= kLastLocal) {
					c.recipeLocals.push_back(l);
				}
			}
			return c;
		}

		static std::string LootKey(const Loot& a_l)
		{
			return std::format("{}>{}@{}x{}{}", Norm(a_l.item), Norm(a_l.target), a_l.level, a_l.count, a_l.n > 1 ? std::format("#{}", a_l.n) : std::string{});
		}
		static std::string LootText(const Loot& a_l)
		{
			auto j = Head(kLoot, LootKey(a_l));
			j["item"] = Norm(a_l.item);
			j["target"] = Norm(a_l.target);
			j["level"] = a_l.level;
			j["count"] = a_l.count;
			if (a_l.n > 1) {
				j["n"] = a_l.n;
			}
			return Text(j);
		}
		static Loot LootOf(const json& a_j)
		{
			Loot l;
			l.item = a_j.value("item", std::string{});
			l.target = a_j.value("target", std::string{});
			l.level = static_cast<std::uint16_t>(std::clamp(a_j.value("level", 1), 1, 65535));
			l.count = static_cast<std::uint16_t>(std::clamp(a_j.value("count", 1), 1, 65535));
			l.n = std::max(1, a_j.value("n", 1));
			return l;
		}

		// A rule from a project or a mod, in the form it is kept here. Empty: not one of these.
		static Rules Canon(const std::string& a_text)
		{
			const auto j = json::parse(a_text);
			const auto kind = j.value("kind", std::string{});
			const auto key = j.value("key", std::string{});
			if (key.empty()) {
				return {};
			}
			if (kind == kItem) {
				if (const auto at = key.rfind('#'); at != std::string::npos) {
					const auto field = key.substr(at + 1);
					return { FieldRule(key.substr(0, at), field.c_str(), j.value("value", json())) };
				}
				Rules out;  // 1.19.0: one rule for the whole item
				for (const auto& [k, v] : j.value("values", json::object()).items()) {
					if (v.is_number()) {
						out.insert(FieldRule(key, k.c_str(), v.get<double>()));
					}
				}
				if (j.contains("newName")) {
					out.insert(FieldRule(key, kName, j["newName"]));
				}
				return out;
			}
			if (kind == kClone) {
				const auto c = Clone(a_text);
				return c.templateSpec.empty() ? Rules{} : Rules{ { IdOf(kClone, key), Clone(c) } };
			}
			if (kind == kLoot) {
				const auto l = LootOf(j);
				return l.item.empty() || l.target.empty() ? Rules{} : Rules{ { IdOf(kLoot, LootKey(l)), LootText(l) } };
			}
			return {};
		}
	};

	bool ItemForge::IsKind(std::string_view a_kind) { return a_kind == kItem || a_kind == kClone || a_kind == kLoot; }

	std::string ItemForge::Find(const Rules& a_rules, const std::string& a_id)
	{
		const auto it = a_rules.find(a_id);
		return it != a_rules.end() ? it->second : std::string{};
	}

	std::string ItemForge::CloneOf(const std::string& a_id)
	{
		if (!Is(a_id, kItem) && !Is(a_id, kLoot)) {
			return {};
		}
		auto key = KeyOf(a_id);
		key = key.substr(0, key.find_first_of(">#"));
		return OfPlaceholder(key) ? IdOf(kClone, key) : std::string{};
	}

	std::vector<std::string> ItemForge::SavedRules() const
	{
		std::scoped_lock         lk(m_);
		std::vector<std::string> out;
		for (const auto& [id, text] : saved_) {
			out.push_back(id);
		}
		return out;
	}

	std::string ItemForge::LabelOf(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		if (const auto it = origNames_.find(a_form); it != origNames_.end() && !it->second.empty() && !made_.contains(a_form)) {
			return it->second;
		}
		const auto* form = RE::TESForm::LookupByID(a_form);
		if (!form) {
			return {};
		}
		const char* name = form->GetName();
		return name && *name ? std::string{ name } : FormUtils::GetEditorID(form);
	}

	std::optional<std::string> ItemForge::ReadRule(const std::string& a_id) const
	{
		std::scoped_lock lk(m_);
		const auto       text = Find(saved_, a_id);
		if (text.empty()) {
			return std::nullopt;
		}
		auto       j = json::parse(text);
		const auto labelOf = [&](const std::string& a_spec) {
			const auto label = LabelOf(Resolve(a_spec));
			return label.empty() ? a_spec : label;
		};
		j["name"] = Is(a_id, kClone) ? j.value("editorID", std::string{}) :
		            Is(a_id, kItem)  ? std::format("{} ({})", labelOf(KeyOf(a_id).substr(0, KeyOf(a_id).rfind('#'))), a_id.substr(a_id.rfind('#') + 1)) :
		                               std::format("{} -> {}", labelOf(j["item"].get<std::string>()), labelOf(j["target"].get<std::string>()));
		return Text(j);
	}

	bool ItemForge::PutRule(const std::string& a_json, std::string& a_err)
	{
		std::scoped_lock lk(m_);
		const auto rules = Codec::Canon(a_json);
		if (rules.empty()) {
			return true;
		}
		auto next = saved_;
		for (const auto& [id, text] : rules) {
			next[id] = text;
		}
		if (!WriteFileLocked(next, a_err)) {
			return false;
		}
		for (const auto& [id, text] : rules) {
			if (Find(live_, id) == Find(saved_, id)) {  // else changed and not saved: newer
				live_[id] = text;
			}
			++stamps_[id];
		}
		saved_ = std::move(next);
		SetDirtyLocked();
		QueueSync();
		return true;
	}

	bool ItemForge::DropRule(const std::string& a_id, std::string& a_err)
	{
		std::scoped_lock lk(m_);
		const auto       old = Find(saved_, a_id);
		if (old.empty()) {
			return true;
		}
		auto next = saved_;
		next.erase(a_id);
		if (!WriteFileLocked(next, a_err)) {
			return false;
		}
		if (Find(live_, a_id) == old) {
			live_.erase(a_id);
		}
		saved_ = std::move(next);
		++stamps_[a_id];
		SetDirtyLocked();
		QueueSync();
		return true;
	}

	void ItemForge::SetModRules(const std::vector<std::string>& a_rules)
	{
		std::scoped_lock lk(m_);
		mod_.clear();
		for (const auto& r : a_rules) {
			try {
				mod_.merge(Codec::Canon(r));
			} catch (const std::exception& e) {
				logger::error("[Items] A rule of an exported project is damaged: {}", e.what());
			}
		}
	}

	// ---------------------------------------------------------------- changes and undo

	void ItemForge::Change(std::string a_label, std::string a_mergeKey, const Rules& a_new)
	{
		auto                     deltas = std::make_shared<std::vector<Delta>>();
		std::vector<std::string> ids;
		{
			std::scoped_lock lk(m_);
			for (const auto& [id, text] : a_new) {
				const auto before = Find(live_, id);
				if (before == text) {
					continue;
				}
				deltas->push_back({ id, before, text, stamps_[id] });
				ids.push_back(id);
				if (text.empty()) {
					live_.erase(id);
				} else {
					live_[id] = text;
				}
			}
			SetDirtyLocked();
		}
		if (ids.empty()) {
			return;
		}
		Applied(ids);
		History::EditStep step;
		step.label = std::move(a_label);
		step.mergeKey = std::move(a_mergeKey);
		step.undo = [this, deltas]() { return Replay(*deltas, true); };
		step.redo = [this, deltas]() { return Replay(*deltas, false); };
		History::EditHistory::GetSingleton()->Push(std::move(step));
	}

	std::string ItemForge::Replay(const std::vector<Delta>& a_deltas, bool a_undo)
	{
		std::vector<std::string> ids;
		{
			std::scoped_lock lk(m_);
			for (const auto& d : a_deltas) {
				if (stamps_[d.id] != d.stamp) {
					return "The item changes were replaced since; nothing to do.";
				}
			}
			for (const auto& d : a_deltas) {
				const auto& text = a_undo ? d.before : d.after;
				if (text.empty()) {
					live_.erase(d.id);
				} else {
					live_[d.id] = text;
				}
				ids.push_back(d.id);
			}
			SetDirtyLocked();
		}
		Applied(ids);
		return {};
	}

	void ItemForge::Applied(const std::vector<std::string>& a_ids)
	{
		if (std::ranges::all_of(a_ids, [](const std::string& id) { return Is(id, kItem); })) {
			std::scoped_lock lk(m_);
			SyncItemsLocked();
		} else {
			Sync();
		}
	}

	// ---------------------------------------------------------------- ids and specs

	std::string ItemForge::SpecOf(const RE::TESForm* a_form) const
	{
		if (!a_form) {
			return {};
		}
		const auto id = a_form->GetFormID();
		{
			std::scoped_lock lk(m_);
			if (const auto it = made_.find(id); it != made_.end()) {
				return it->second.key;
			}
		}
		if (PlaceholderLoaded() && (id & 0xFFFFF000u) == placeholderBase_) {
			return std::format("0x{:03X}~{}", id & 0xFFF, kPlaceholderName);
		}
		return FormUtils::FormatBosFormSpec(a_form);
	}

	RE::FormID ItemForge::Resolve(std::string_view a_spec) const
	{
		if (const auto [local, file] = SplitSpec(a_spec); file == Norm(kPlaceholderName)) {
			const auto id = PlaceholderLoaded() ? placeholderBase_ | (local & 0xFFF) : 0;
			return id && RE::TESForm::LookupByID(id) ? id : 0;
		}
		const auto id = FormUtils::ResolveFormSpec(a_spec);
		return id && RE::TESForm::LookupByID(id) ? id : 0;
	}

	std::set<std::uint32_t> ItemForge::TakenLocalsLocked() const
	{
		std::set<std::uint32_t> used;
		for (const auto* rules : { &live_, &saved_, &held_ }) {
			for (const auto& [id, text] : *rules) {
				if (Is(id, kClone) && OfPlaceholder(KeyOf(id))) {
					const auto c = Codec::Clone(text);
					used.insert(SplitSpec(c.key).first);
					used.insert(c.recipeLocals.begin(), c.recipeLocals.end());
				}
			}
		}
		return used;
	}

	std::uint32_t ItemForge::NextLocalLocked(std::set<std::uint32_t>& a_taken) const
	{
		const auto from = std::clamp(nextLocal_, kFirstLocal, kLastLocal + 1);
		for (std::uint32_t i = 0; i <= kLastLocal - kFirstLocal; ++i) {
			auto l = from + i;
			if (l > kLastLocal) {
				l -= kLastLocal - kFirstLocal + 1;
			}
			if (!a_taken.contains(l) && !RE::TESForm::LookupByID(placeholderBase_ | l)) {
				a_taken.insert(l);
				return l;
			}
		}
		return 0;
	}

	std::size_t ItemForge::FreeCloneSlots() const
	{
		std::scoped_lock  lk(m_);
		const auto        used = TakenLocalsLocked().size();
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
		a_err = WriteEmptyPlugin(path);
		return a_err.empty() ? path : std::filesystem::path{};
	}

	std::string ItemForge::WriteEmptyPlugin(const std::filesystem::path& a_path)
	{
		const auto& path = a_path;
		if (std::error_code ec; std::filesystem::exists(path, ec)) {
			if (Building::Esl::WrittenByKrypton(path)) {
				return {};  // the game may hold it open; there is nothing to change in it
			}
			return UI::TrF("Another plugin named {} is already in Data. Rename it, or save to a new file.", FormUtils::PathToUtf8(path.filename()));
		}
		std::string err;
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
				err = "Could not write " + FormUtils::PathToUtf8(path);
				logger::error("[Items] {}", err);
				return err;
			}
		} catch (const std::exception& e) {
			err = e.what();
			logger::error("[Items] Could not write {}: {}", FormUtils::PathToUtf8(path), err);
			return err;
		}
		logger::info("[Save] Wrote '{}' (empty light plugin for new items).", FormUtils::PathToUtf8(path));
		return {};
	}

	// ---------------------------------------------------------------- load / save

	void ItemForge::LoadRules()
	{
		std::scoped_lock lk(m_);
		saved_.clear();
		const auto    path = ReadPath();
		std::ifstream in(path, std::ios::binary);
		json          j;
		if (in) {
			try {
				j = json::parse(in);
			} catch (const std::exception& e) {
				logger::error("[Items] Could not read {}: {}", FormUtils::PathToUtf8(path), e.what());
				in.close();
				Runtime::QuarantineBrokenConfig(path, e.what());
				j = json::object();
			}
		}
		if (!j.is_object()) {
			j = json::object();
		}
		bool        fresh = false;
		std::size_t edits = 0, clones = 0, loot = 0;
		const auto  each = [&](const char* a_list, auto&& a_fn) {
			for (const auto& e : j.value(a_list, json::array())) {
				try {
					a_fn(e);
				} catch (const std::exception& ex) {
					logger::error("[Items] An entry of '{}' is damaged and left out: {}", a_list, ex.what());
				}
			}
		};
		nextLocal_ = std::max(kFirstLocal, Hex(j.value("next", std::string{ "0x800" })));
		each("clones", [&](const json& c) {
			CloneRule  r;
			const auto local = Hex(c.value("id", std::string{}));
			r.key = std::format("0x{:03x}~{}", local, Norm(kPlaceholderName));
			r.templateSpec = c.value("template", std::string{});
			r.editorID = c.value("editorID", std::string{});
			r.sameLists = c.value("sameLists", true);
			r.recipes = c.value("recipes", true);
			r.uid = c.value("uid", std::string{});
			for (const auto& l : c.value("recipeIDs", json::array())) {
				r.recipeLocals.push_back(Hex(l.get<std::string>()));
			}
			if (local < kFirstLocal || local > kLastLocal || r.templateSpec.empty()) {
				return;
			}
			if (r.uid.empty()) {
				r.uid = NewUid();
				fresh = true;
			}
			nextLocal_ = std::max(nextLocal_, local + 1);
			for (const auto l : r.recipeLocals) {
				nextLocal_ = std::max(nextLocal_, l + 1);
			}
			saved_[IdOf(kClone, r.key)] = Codec::Clone(r);
			++clones;
		});
		each("edits", [&](const json& e) {
			const auto form = e.value("form", std::string{});
			if (form.empty()) {
				return;
			}
			for (const auto& [k, v] : e.items()) {
				if (k == Codec::kName && v.is_string()) {
					saved_.insert(Codec::FieldRule(form, Codec::kName, v));
				} else if (FieldByKey(k) && v.is_number()) {
					saved_.insert(Codec::FieldRule(form, k.c_str(), v.get<double>()));
				} else if (v.is_null()) {
					saved_.insert(Codec::FieldRule(form, k.c_str(), v));
				}
			}
			++edits;
		});
		each("distribution", [&](const json& d) {
			auto r = Codec::LootOf(d);
			if (r.item.empty() || r.target.empty()) {
				return;
			}
			while (saved_.contains(IdOf(kLoot, Codec::LootKey(r)))) {
				++r.n;
			}
			saved_[IdOf(kLoot, Codec::LootKey(r))] = Codec::LootText(r);
			++loot;
		});
		live_ = saved_;
		SetDirtyLocked();
		if (edits + clones + loot > 0) {
			logger::info("[Items] Read {}: {} edit(s), {} clone(s), {} distribution rule(s).", FormUtils::PathToUtf8(path), edits, clones, loot);
		}
		if (fresh) {  // clones of an earlier version get a mark by which an exported mod knows them
			if (std::string err; !WriteFileLocked(saved_, err)) {
				logger::error("[Items] {}", err);
			}
		}
	}

	bool ItemForge::WriteFileLocked(const Rules& a_rules, std::string& a_err) const
	{
		json  j{ { "version", 1 }, { "next", std::format("0x{:03X}", nextLocal_) } };
		auto& edits = j["edits"] = json::array();
		auto& clones = j["clones"] = json::array();
		auto& dist = j["distribution"] = json::array();
		for (const auto& [id, text] : a_rules) {
			auto r = json::parse(text);
			if (Is(id, kItem)) {
				const auto key = KeyOf(id);
				const auto at = key.rfind('#');
				const auto form = key.substr(0, at);
				const auto field = key.substr(at + 1);
				const auto f = FieldByKey(field);
				if (edits.empty() || edits.back()["form"] != form) {  // sorted: all of one item stand together
					edits.push_back({ { "form", form } });
				}
				edits.back()[f ? Info(*f).key : field.c_str()] = r["value"];
			} else if (Is(id, kClone)) {
				json o = r;
				for (const char* k : { "kind", "scope", "key" }) {
					o.erase(k);
				}
				o["id"] = std::format("0x{:03X}", SplitSpec(KeyOf(id)).first);
				clones.push_back(std::move(o));
			} else {
				for (const char* k : { "kind", "scope", "key" }) {
					r.erase(k);
				}
				dist.push_back(std::move(r));
			}
		}
		logger::info("[Save] Items requested: {} edit(s), {} clone(s), {} distribution rule(s).", edits.size(), clones.size(), dist.size());
		return Runtime::WriteTextAtomicWithBackup(ReadPath(), Runtime::GetKryptonBackupDir(), "Krypton_Items",
			j.dump(1, '\t', false, json::error_handler_t::replace), a_err);
	}

	bool ItemForge::Save(std::string& a_err, std::string* a_note)
	{
		std::vector<std::pair<std::string, bool>> changed;  // id, gone
		{
			std::scoped_lock lk(m_);
			if (!WriteFileLocked(live_, a_err)) {
				return false;
			}
			for (const auto& [id, text] : live_) {
				if (Find(saved_, id) != text) {
					changed.emplace_back(id, false);
				}
			}
			for (const auto& [id, text] : saved_) {
				if (!live_.contains(id)) {
					changed.emplace_back(id, true);
				}
			}
			saved_ = live_;
			SetDirtyLocked();
		}
		// To the project in use. New items come first (by name): what is about them follows them.
		for (const auto& [id, gone] : changed) {
			Building::ProjectRules::ChangedId(id, gone);
		}
		auto*                                        store = Building::PlacementStore::GetSingleton();
		const auto                                   current = store->Current();
		std::map<std::string, std::set<std::string>> elsewhere;
		for (const auto& [id, gone] : changed) {
			if (const auto owner = gone ? std::string{} : store->RuleOwner(id); !owner.empty() && owner != current) {
				const auto  key = KeyOf(id);
				const auto  at = key.rfind('#');
				if (Is(id, kItem) && at != std::string::npos) {  // in the language of the panel, unlike the name in the files
					const auto f = FieldByKey(key.substr(at + 1));
					const auto label = LabelOf(Resolve(key.substr(0, at)));
					elsewhere[owner].insert(std::format("{} ({})", label.empty() ? key.substr(0, at) : label, UI::Tr(f ? Info(*f).label : "Name")));
				} else {
					const auto rule = ReadRule(id);
					elsewhere[owner].insert(rule ? json::parse(*rule).value("name", id) : id);
				}
			}
		}
		for (const auto& [owner, names] : elsewhere) {
			std::string list;
			std::size_t n = 0;
			for (const auto& name : names) {
				if (n++ == 5) {
					list += ", ...";
					break;
				}
				list += (list.empty() ? "" : ", ") + name;
			}
			if (a_note) {
				*a_note += (a_note->empty() ? "" : "\n") + UI::TrF("These were changed in the project \"{}\" first and stay in it: {}.", owner, list);
			}
			logger::info("[Items] Changed in '{}', but owned by '{}': {}", current, owner, list);
		}
		return true;
	}

	void ItemForge::Discard()
	{
		Core::QueueMainTask([this] {
			{
				std::scoped_lock lk(m_);
				for (const auto* rules : { &live_, &saved_ }) {
					for (const auto& [id, text] : *rules) {
						if (Find(live_, id) != Find(saved_, id)) {
							++stamps_[id];
						}
					}
				}
				live_ = saved_;
				SetDirtyLocked();
			}
			Sync();
			logger::info("[Items] Unsaved item changes discarded.");
		});
	}

	void ItemForge::Reload()
	{
		{
			std::scoped_lock lk(m_);
			auto             old = live_;
			old.insert(saved_.begin(), saved_.end());
			LoadRules();
			for (const auto* rules : { &old, &live_ }) {
				for (const auto& [id, text] : *rules) {
					++stamps_[id];
				}
			}
		}
		Sync();
	}

	void ItemForge::OnDataLoaded()
	{
		if (loaded_) {
			return;
		}
		placeholderBase_ = LightBase(kPlaceholderName);
		if (PlaceholderLoaded()) {
			logger::info("[Items] {} is loaded ({:08X}).", kPlaceholderName, placeholderBase_);
		} else {
			logger::info("[Items] {} is not in the load order: items cannot be cloned.", kPlaceholderName);
		}
		loaded_ = true;
		Sync();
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

	std::vector<RE::BGSConstructibleObject*> ItemForge::RecipesOfLocked(const RE::TESForm* a_item) const
	{
		std::vector<RE::BGSConstructibleObject*> out;
		if (auto* dh = RE::TESDataHandler::GetSingleton()) {
			for (auto* cobj : dh->GetFormArray<RE::BGSConstructibleObject>()) {
				if (cobj && cobj->createdItem == a_item && !madeRecipes_.contains(cobj->GetFormID())) {
					out.push_back(cobj);
				}
			}
		}
		return out;
	}

	// The form of a clone and copies of its template's forge and temper recipes. nullptr: not possible (yet).
	ItemForge::Made* ItemForge::EnsureCloneLocked(const CloneRule& a_rule)
	{
		const auto [local, file] = SplitSpec(a_rule.key);
		const auto base = LightBase(file);
		auto*      tmpl = RE::TESForm::LookupByID(Resolve(a_rule.templateSpec));
		if (!base || !tmpl || !IsEditableItem(tmpl) || local < kFirstLocal || local > kLastLocal) {
			return nullptr;
		}
		const auto id = base | local;
		if (const auto it = made_.find(id); it != made_.end()) {
			return RE::TESForm::LookupByID(id)->GetFormType() == tmpl->GetFormType() ? &it->second : nullptr;
		}
		if (RE::TESForm::LookupByID(id)) {
			logger::error("[Items] Clone {}: FormID {:08X} is already used by another form.", a_rule.key, id);
			return nullptr;
		}
		auto* form = CreateCloneForm(tmpl, id);
		if (!form) {
			logger::error("[Items] Clone {} ({}): the game could not create a {}.", a_rule.key, a_rule.editorID, FormUtils::GetFormTypeName(tmpl->GetFormType()));
			return nullptr;
		}
		// The template as its mod has it: changes made to it here are a rule of their own.
		if (const auto it = origValues_.find(tmpl->GetFormID()); it != origValues_.end()) {
			for (const auto& [f, v] : it->second) {
				if (Read(form, f) != v) {
					Write(form, f, v);
				}
			}
		}
		if (const auto it = origNames_.find(tmpl->GetFormID()); it != origNames_.end()) {
			SetFormName(form, it->second);
		}
		auto& made = made_[id];
		made.key = Norm(a_rule.key);
		made.templateID = tmpl->GetFormID();
		const auto  sources = RecipesOfLocked(tmpl);
		std::size_t last = kLastLocal;  // recipes that came with a new mod: numbers from the end, not kept
		for (std::size_t i = 0; i < sources.size(); ++i) {
			std::uint32_t l = i < a_rule.recipeLocals.size() ? a_rule.recipeLocals[i] : 0;
			while (!l && last >= kFirstLocal) {
				if (!RE::TESForm::LookupByID(base | static_cast<std::uint32_t>(last))) {
					l = static_cast<std::uint32_t>(last);
				}
				--last;
			}
			if (!l || RE::TESForm::LookupByID(base | l)) {
				continue;
			}
			if (auto* r = static_cast<RE::BGSConstructibleObject*>(CreateRecipeCopy(sources[i], form, base | l))) {
				madeRecipes_.insert(base | l);
				made.recipes.emplace_back(sources[i], r);
			}
		}
		logger::info("[Items] Clone {:08X} '{}' of {} ready ({} recipe(s)).", id, a_rule.editorID, a_rule.templateSpec, made.recipes.size());
		return &made;
	}

	bool ItemForge::AddEntryLocked(RE::TESForm* a_target, RE::TESBoundObject* a_item, std::uint16_t a_level, std::uint16_t a_count, std::string a_rule, bool a_inherited)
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
		added_.push_back({ a_target->GetFormID(), a_item->GetFormID(), a_level, a_count, std::move(a_rule), a_inherited });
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

	void ItemForge::QueueSync()
	{
		if (!loaded_ || syncQueued_.exchange(true)) {
			return;
		}
		Core::QueueMainTask([this] {
			syncQueued_ = false;
			Sync();
		});
	}

	void ItemForge::Sync()
	{
		if (!loaded_) {
			return;
		}
		Rules held;  // asked for outside of the lock
		for (const auto& text : Building::PlacementStore::GetSingleton()->HeldItemRules()) {
			try {
				held.merge(Codec::Canon(text));
			} catch (const std::exception& e) {
				logger::error("[Items] A rule of a project is damaged: {}", e.what());
			}
		}
		std::scoped_lock lk(m_);
		auto*            dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}
		held_ = std::move(held);
		RemoveAddedLocked();

		// ---- clones ----
		struct Want
		{
			CloneRule rule;
			bool      active{ true };
			bool      fromMod{ false };
		};
		std::vector<Want>     want;
		std::set<std::string> uids;
		const auto            take = [&](const Rules& a_rules, bool a_active, bool a_mod) {
			for (const auto& [id, text] : a_rules) {
				if (!Is(id, kClone) || (!a_active && live_.contains(id))) {
					continue;
				}
				auto r = Codec::Clone(text);
				// Exported and still worked on here: one of the two is enough.
				const bool twice = a_mod && !r.uid.empty() && uids.contains(r.uid);
				if (a_active && !a_mod && LightBase(SplitSpec(r.key).second)) {
					uids.insert(r.uid);
				}
				want.push_back({ std::move(r), a_active && !twice, a_mod });
			}
		};
		take(live_, true, false);
		take(mod_, true, true);
		take(held_, false, false);
		clones_.clear();
		std::set<RE::FormID> inUse;
		for (bool more = true; more && !want.empty();) {  // a clone may be the template of another one
			more = false;
			std::erase_if(want, [&](const Want& w) {
				auto* made = EnsureCloneLocked(w.rule);
				if (!made) {
					return false;
				}
				more = true;
				if (w.active) {
					const auto id = LightBase(SplitSpec(w.rule.key).second) | SplitSpec(w.rule.key).first;
					inUse.insert(id);
					clones_.push_back({ id, made->templateID, w.rule.editorID, w.rule.sameLists, w.rule.recipes, made->recipes.size(), w.fromMod });
				}
				return true;
			});
		}
		for (const auto& w : want) {
			logger::warn("[Items] Clone {} ({}) is not created this session: its plugin or its template '{}' is not loaded.", w.rule.key, w.rule.editorID, w.rule.templateSpec);
		}
		for (auto& [id, made] : made_) {
			const auto c = std::ranges::find(clones_, id, &CloneInfo::formID);
			for (auto& [source, copy] : made.recipes) {
				copy->benchKeyword = c != clones_.end() && c->recipes ? source->benchKeyword : nullptr;  // no bench: never offered
			}
		}

		// ---- stats ----
		SyncItemsLocked();

		// ---- loot ----
		std::size_t ok = 0, inherited = 0;
		const auto  add = [&](const std::string& a_id, const std::string& a_text, bool a_mod) {
			const auto d = Codec::LootOf(json::parse(a_text));
			auto*      item = RE::TESForm::LookupByID<RE::TESBoundObject>(Resolve(d.item));
			auto*      target = RE::TESForm::LookupByID(Resolve(d.target));
			if (!item || !target) {
				logger::warn("[Items] Distribution {} -> {}: {} is not loaded.", d.item, d.target, item ? d.target : d.item);
				return;
			}
			if (made_.contains(item->GetFormID()) && !inUse.contains(item->GetFormID())) {
				return;
			}
			ok += AddEntryLocked(target, item, d.level, d.count, a_mod ? std::string{} : a_id, false) ? 1 : 0;
		};
		for (const auto& [id, text] : live_) {
			if (Is(id, kLoot)) {
				add(id, text, false);
			}
		}
		for (const auto& [id, text] : mod_) {
			if (Is(id, kLoot) && !live_.contains(id)) {
				add(id, text, true);
			}
		}

		// Clones that follow their template: next to it in every leveled list and container.
		std::vector<std::pair<RE::TESForm*, RE::TESBoundObject*>> pairs;
		for (const auto& c : clones_) {
			auto* tmpl = RE::TESForm::LookupByID(c.templateID);
			auto* clone = RE::TESForm::LookupByID<RE::TESBoundObject>(c.formID);
			if (c.sameLists && tmpl && clone) {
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
				inherited += AddEntryLocked(h.target, h.clone, h.level, h.count, {}, true) ? 1 : 0;
			}
		}
		++listRevision_;
		if (!edits_.empty() || !made_.empty() || ok || inherited) {
			logger::info("[Items] In use: {} edited item(s), {} clone(s) ({} kept for saves only), {} loot entr(ies), {} next to clone templates.", edits_.size(),
				clones_.size(), made_.size() - clones_.size(), ok, inherited);
		}
	}

	// Stats and names: the player's rule for an item, else the mod's, else that of a project that is not here.
	void ItemForge::SyncItemsLocked()
	{
		std::map<RE::FormID, Edit> want;
		std::set<std::string>      seen;
		for (const auto* rules : { &live_, &mod_, &held_ }) {
			for (const auto& [id, text] : *rules) {
				if (!Is(id, kItem)) {
					continue;
				}
				const auto key = KeyOf(id);
				if (const auto form = Resolve(key.substr(0, key.rfind('#'))); form && IsEditableItem(RE::TESForm::LookupByID(form)) && (rules != &held_ || IsGoneClone(form))) {
					if (seen.insert(id).second) {
						Codec::Take(id, text, want[form]);
					}
				}
			}
		}
		for (const auto& [id, e] : edits_) {  // what is not wanted any more, back
			auto*      form = RE::TESForm::LookupByID(id);
			const auto now = want.find(id);
			if (!form) {
				continue;
			}
			for (const auto& [f, v] : e.values) {
				if (const auto o = origValues_[id].find(f); o != origValues_[id].end() && (now == want.end() || !now->second.values.contains(f))) {
					Write(form, f, o->second);
				}
			}
			if (e.name && (now == want.end() || !now->second.name)) {
				SetFormName(form, origNames_[id]);
			}
		}
		for (const auto& [id, e] : want) {
			auto* form = RE::TESForm::LookupByID(id);
			CaptureOriginalLocked(form);
			for (const auto& [f, v] : e.values) {
				if (Supports(form, f)) {
					Write(form, f, v);
				}
			}
			if (e.name) {
				SetFormName(form, *e.name);
			}
		}
		edits_ = std::move(want);
	}

	// ---------------------------------------------------------------- stats

	// Main thread. The rule starts from what applies now, also when that comes from a mod.
	void ItemForge::EditItem(RE::FormID a_form, std::string a_merge, const std::function<bool(RE::TESForm*, Edit&)>& a_change)
	{
		Rules rules;
		{
			std::scoped_lock lk(m_);
			auto*            form = RE::TESForm::LookupByID(a_form);
			const auto       spec = form ? SpecOf(form) : std::string{};
			if (spec.empty()) {
				return;
			}
			CaptureOriginalLocked(form);
			Edit before;
			if (const auto it = edits_.find(a_form); it != edits_.end()) {
				before = it->second;
			}
			auto after = before;
			if (!a_change(form, after)) {
				return;
			}
			const auto was = Codec::Of(spec, before);
			rules = Codec::Of(spec, after);
			std::erase_if(rules, [&](const auto& kv) { return Find(was, kv.first) == kv.second; });
			for (const auto& [id, text] : was) {
				const auto key = KeyOf(id);
				if (!Codec::Of(spec, after).contains(id)) {  // gone, or the one of a mod is held off
					rules[id] = mod_.contains(id) ? Codec::FieldText(spec, key.substr(key.rfind('#') + 1).c_str(), json()) : std::string{};
				}
			}
		}
		Change(std::format("Item changed: {}", LabelOf(a_form)), std::move(a_merge), rules);
	}

	void ItemForge::SetField(RE::FormID a_form, Field a_field, double a_value)
	{
		const auto& info = Info(a_field);
		a_value = std::clamp(a_value, info.min, info.max);
		if (info.integer) {
			a_value = std::round(a_value);
		}
		Core::QueueMainTask([this, a_form, a_field, a_value] {
			EditItem(a_form, std::format("item:{:08X}:{}", a_form, static_cast<int>(a_field)), [&](RE::TESForm* a_f, Edit& a_e) {
				if (!Supports(a_f, a_field)) {
					return false;
				}
				const auto orig = origValues_[a_form].find(a_field);
				if (orig != origValues_[a_form].end() && std::abs(orig->second - a_value) < 1e-6) {
					a_e.values.erase(a_field);
				} else {
					a_e.values[a_field] = a_value;
				}
				return true;
			});
		});
	}

	void ItemForge::SetName(RE::FormID a_form, std::string a_name)
	{
		Core::QueueMainTask([this, a_form, name = std::move(a_name)] {
			EditItem(a_form, std::format("item:{:08X}:name", a_form), [&](RE::TESForm* a_f, Edit& a_e) {
				if (!a_f->As<RE::TESFullName>()) {
					return false;
				}
				a_e.name = origNames_[a_form] == name ? std::nullopt : std::optional{ name };
				return true;
			});
		});
	}

	void ItemForge::ResetField(RE::FormID a_form, Field a_field)
	{
		Core::QueueMainTask([this, a_form, a_field] {
			EditItem(a_form, {}, [&](RE::TESForm*, Edit& a_e) { return a_e.values.erase(a_field) > 0; });
		});
	}

	void ItemForge::ResetName(RE::FormID a_form)
	{
		Core::QueueMainTask([this, a_form] {
			EditItem(a_form, {}, [&](RE::TESForm*, Edit& a_e) {
				const bool had = a_e.name.has_value();
				a_e.name.reset();
				return had;
			});
		});
	}

	void ItemForge::ResetAll(RE::FormID a_form)
	{
		Core::QueueMainTask([this, a_form] {
			EditItem(a_form, {}, [&](RE::TESForm*, Edit& a_e) {
				a_e = {};
				return true;
			});
		});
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
			if ((!e.values.empty() || e.name) && !IsGoneClone(id)) {
				out.push_back(id);
			}
		}
		return out;
	}

	// ---------------------------------------------------------------- clones

	bool ItemForge::EditorIDTaken(std::string_view a_editorID) const
	{
		std::scoped_lock lk(m_);
		return std::ranges::any_of(clones_, [&](const CloneInfo& c) { return FormUtils::IEquals(c.editorID, a_editorID); }) ||
		       RE::TESForm::LookupByEditorID(std::string{ a_editorID }) != nullptr;
	}

	RE::FormID ItemForge::Clone(RE::FormID a_template, const std::string& a_editorID, const std::string& a_name,
		bool a_sameLists, bool a_recipes, std::string& a_err)
	{
		CloneRule  c;
		RE::FormID id = 0;
		Rules      rules;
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
			c.templateSpec = SpecOf(tmpl);
			if (c.templateSpec.empty()) {
				a_err = UI::TrN("The template has no plugin (made at runtime)");
				return 0;
			}
			auto       taken = TakenLocalsLocked();
			const auto local = NextLocalLocked(taken);
			if (!local) {
				a_err = std::string{ kPlaceholderName } + " is full";
				return 0;
			}
			c.key = std::format("0x{:03x}~{}", local, Norm(kPlaceholderName));
			c.editorID = a_editorID;
			c.uid = NewUid();
			c.sameLists = a_sameLists;
			c.recipes = a_recipes;
			for (std::size_t i = RecipesOfLocked(tmpl).size(); i > 0; --i) {
				if (const auto l = NextLocalLocked(taken)) {
					c.recipeLocals.push_back(l);
				}
			}
			if (!EnsureCloneLocked(c)) {
				a_err = UI::TrN("The game could not create the form (see Krypton.log)");
				return 0;
			}
			id = placeholderBase_ | local;
			nextLocal_ = std::max(nextLocal_, local + 1);
			for (const auto l : c.recipeLocals) {
				nextLocal_ = std::max(nextLocal_, l + 1);
			}
			// It starts as the template is now, changes made here included.
			Edit e;
			if (const auto it = edits_.find(a_template); it != edits_.end()) {
				e = it->second;
			}
			auto* form = RE::TESForm::LookupByID(id);
			CaptureOriginalLocked(form);
			if (!a_name.empty() && form->As<RE::TESFullName>()) {
				e.name = a_name == origNames_[id] ? std::nullopt : std::optional{ a_name };
			}
			rules[IdOf(kClone, c.key)] = Codec::Clone(c);
			if (!e.values.empty() || e.name) {
				rules.merge(Codec::Of(c.key, e));
			}
		}
		Change(std::format("New item: {}", a_editorID), {}, rules);
		logger::info("[Items] Cloned {} as {:08X} '{}'.", c.templateSpec, id, a_editorID);
		return id;
	}

	void ItemForge::DeleteClone(RE::FormID a_clone)
	{
		Core::QueueMainTask([this, a_clone] {
			Rules       rules;
			std::string label;
			{
				std::scoped_lock lk(m_);
				const auto       it = made_.find(a_clone);
				const auto       id = it != made_.end() ? IdOf(kClone, it->second.key) : std::string{};
				const auto       text = Find(live_, id);
				if (text.empty()) {
					return;
				}
				label = Codec::Clone(text).editorID;
				rules[id] = {};
				for (const auto& [other, t] : live_) {
					if (CloneOf(other) == id) {
						rules[other] = {};
					}
				}
			}
			Change(std::format("Clone deleted: {}", label), {}, rules);
			logger::info("[Items] Clone {:08X} '{}' deleted (gone from inventories after the next launch).", a_clone, label);
		});
	}

	void ItemForge::SetCloneOptions(RE::FormID a_clone, bool a_sameLists, bool a_recipes)
	{
		Core::QueueMainTask([this, a_clone, a_sameLists, a_recipes] {
			CloneRule c;
			{
				std::scoped_lock lk(m_);
				const auto       it = made_.find(a_clone);
				const auto       text = it != made_.end() ? Find(live_, IdOf(kClone, it->second.key)) : std::string{};
				if (text.empty()) {
					return;
				}
				c = Codec::Clone(text);
				c.sameLists = a_sameLists;
				c.recipes = a_recipes;
			}
			Change(std::format("Clone options: {}", c.editorID), {}, { { IdOf(kClone, c.key), Codec::Clone(c) } });
		});
	}

	bool ItemForge::IsClone(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		return std::ranges::contains(clones_, a_form, &CloneInfo::formID);
	}

	bool ItemForge::IsGoneClone(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		return made_.contains(a_form) && !IsClone(a_form);
	}

	std::optional<CloneInfo> ItemForge::GetClone(RE::FormID a_form) const
	{
		std::scoped_lock lk(m_);
		const auto       it = std::ranges::find(clones_, a_form, &CloneInfo::formID);
		return it != clones_.end() ? std::optional{ *it } : std::nullopt;
	}

	std::vector<CloneInfo> ItemForge::Clones() const
	{
		std::scoped_lock lk(m_);
		return clones_;
	}

	// ---------------------------------------------------------------- distribution

	void ItemForge::AddDistribution(Distribution a_rule)
	{
		Core::QueueMainTask([this, a_rule = std::move(a_rule)] {
			Loot rule{ a_rule };
			auto label = std::string{};
			{
				std::scoped_lock lk(m_);
				auto*            item = RE::TESForm::LookupByID<RE::TESBoundObject>(Resolve(rule.item));
				auto*            target = RE::TESForm::LookupByID(Resolve(rule.target));
				if (!item || !target || !CanHold(target, item)) {
					logger::warn("[Items] Distribution {} -> {} refused (not loaded or the target cannot hold it).", rule.item, rule.target);
					return;
				}
				if (const auto* ll = target->As<RE::TESLeveledList>(); ll && ll->entries.size() >= 255) {
					logger::warn("[Items] Leveled list {} is full (255 entries); {} not added.", rule.target, rule.item);
					return;
				}
				while (live_.contains(IdOf(kLoot, Codec::LootKey(rule)))) {
					++rule.n;
				}
				label = LabelOf(item->GetFormID());
			}
			Change(std::format("Added to loot: {}", label), {}, { { IdOf(kLoot, Codec::LootKey(rule)), Codec::LootText(rule) } });
			logger::info("[Items] {} added to {} (level {}, count {}).", rule.item, rule.target, rule.level, rule.count);
		});
	}

	void ItemForge::RemoveDistribution(const std::string& a_rule)
	{
		Core::QueueMainTask([this, a_rule] {
			std::string label;
			{
				std::scoped_lock lk(m_);
				const auto       text = Find(live_, a_rule);
				if (text.empty()) {
					return;
				}
				label = LabelOf(Resolve(Codec::LootOf(json::parse(text)).item));
			}
			Change(std::format("Removed from loot: {}", label), {}, { { a_rule, {} } });
			logger::info("[Items] {} removed.", a_rule);
		});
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
			a_out.inherited = it->inherited;
			a_out.rule = it->rule;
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
			r.krypton = madeRecipes_.contains(r.formID);
			out.push_back(std::move(r));
		}
		return out;
	}
}
