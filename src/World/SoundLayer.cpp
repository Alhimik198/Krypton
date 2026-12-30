#include "Runtime/SoundAttachEngine.h"
#include "Utils/FormUtils.h"
#include "World/WorldLayers.h"

#include <RE/B/BGSSoundCategory.h>
#include <RE/B/BGSSoundDescriptorForm.h>
#include <RE/B/BGSSoundOutput.h>
#include <RE/B/BGSStandardSoundDef.h>
#include <RE/E/ExtraRadius.h>
#include <RE/E/ExtraSound.h>
#include <RE/T/TESSound.h>

// Sound sources around the player (after X-Ray's audio layer).

namespace Krypton::World
{
	namespace
	{
		constexpr std::size_t kMaxSounds = 300;
		constexpr std::size_t kMaxFileKeys = 8;

		std::string NameOf(const RE::TESForm* a_form)
		{
			auto s = FormUtils::GetEditorID(a_form);
			return s.empty() ? FormUtils::GetDisplayName(a_form) : s;
		}

		SoundInfo InfoOf(const RE::BGSSoundDescriptorForm* a_sdf);
	}

	const RE::BGSSoundDescriptorForm* SoundDescriptorOf(const RE::TESForm* a_base)
	{
		if (!a_base) {
			return nullptr;
		}
		switch (a_base->GetFormType()) {
		case RE::FormType::Sound:
			return a_base->As<RE::TESSound>()->descriptor;
		case RE::FormType::Light:
			return a_base->As<RE::TESObjectLIGH>()->sound;
		case RE::FormType::Activator:
			return a_base->As<RE::TESObjectACTI>()->soundLoop;
		case RE::FormType::Door:
			return a_base->As<RE::TESObjectDOOR>()->loopSound;
		case RE::FormType::MovableStatic:
			return a_base->As<RE::BGSMovableStatic>()->soundLoop;
		case RE::FormType::Hazard:
			return a_base->As<RE::BGSHazard>()->data.sound;
		default:
			return nullptr;
		}
	}

	SoundInfo SoundOf(const RE::TESForm* a_base)
	{
		return InfoOf(SoundDescriptorOf(a_base));
	}

	namespace
	{
	SoundInfo InfoOf(const RE::BGSSoundDescriptorForm* sdf)
	{
		static std::mutex                               cacheLock;
		static std::unordered_map<RE::FormID, SoundInfo> cache;

		SoundInfo out;
		if (!sdf) {
			return out;
		}
		{
			std::scoped_lock lk(cacheLock);
			if (const auto it = cache.find(sdf->GetFormID()); it != cache.end()) {
				return it->second;
			}
		}
		out.valid = true;
		out.descriptor = sdf->GetFormID();
		out.descriptorName = NameOf(sdf);
		const auto* def = sdf->soundDescriptor ? skyrim_cast<RE::BGSStandardSoundDef*>(sdf->soundDescriptor) : nullptr;
		if (def && !def->outputModel && def->alternateSoundFormID != 0) {
			if (const auto* alt = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(def->alternateSoundFormID); alt && alt->soundDescriptor) {
				if (auto* altDef = skyrim_cast<RE::BGSStandardSoundDef*>(alt->soundDescriptor); altDef) {
					def = altDef;
				}
			}
		}
		if (def) {
			out.files = def->soundFiles.size();
			for (const auto& f : def->soundFiles) {
				if (out.fileKeys.size() < kMaxFileKeys) {
					out.fileKeys.push_back(SoundFiles::Key(f));
				}
			}
			out.looping = def->lengthCharacteristics.looping.any(RE::BGSStandardSoundDef::LengthCharacteristics::Looping::kLoop);
			out.staticDb = static_cast<float>(def->soundCharacteristics.staticAttenuation) * 0.01f;
			if (def->category) {
				out.category = NameOf(def->category);
			}
			if (const RE::BSISoundOutputModel* om = def->outputModel; om) {
				out.outputModel = NameOf(def->outputModel);
				out.attenuates = om->DoGetAttenuatesWithDistance();
				if (const auto* att = om->DoGetAttenuation(); att) {
					out.minRadius = att->GetMinDistance();
					out.maxRadius = att->GetMaxDistance();
				}
			}
		}
		std::scoped_lock lk(cacheLock);
		cache.emplace(out.descriptor, out);
		return out;
	}
	}

	std::vector<SoundSource> CollectSounds(const RE::NiPoint3& a_center, float a_maxDist, const std::function<bool(RE::FormType)>& a_accept)
	{
		std::vector<SoundSource> out;
		auto*                    tes = RE::TES::GetSingleton();
		auto*                    player = RE::PlayerCharacter::GetSingleton();
		if (!tes || !player) {
			return out;
		}
		// The nearest ones first; names and radii are looked up only for those that are kept.
		std::vector<std::pair<float, RE::TESObjectREFR*>> nearest;
		const auto* engine = Runtime::SoundAttachEngine::GetSingleton();
		tes->ForEachReferenceInRange(player, a_maxDist, [&](RE::TESObjectREFR* a_ref) {
			if (a_ref && !a_ref->IsDisabled() && !a_ref->IsDeleted() && !a_ref->IsActor()) {
				if (const auto* base = a_ref->GetBaseObject(); base && a_accept(base->GetFormType()) && (SoundDescriptorOf(base) || engine->AddedTo(a_ref).descriptor != 0)) {
					nearest.emplace_back(a_ref->GetPosition().GetDistance(a_center), a_ref);
				}
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		const auto count = std::min(nearest.size(), kMaxSounds);
		std::ranges::partial_sort(nearest, nearest.begin() + static_cast<std::ptrdiff_t>(count), {}, &std::pair<float, RE::TESObjectREFR*>::first);
		nearest.resize(count);
		out.reserve(count);
		for (const auto& [dist, ref] : nearest) {
			auto*       base = ref->GetBaseObject();
			SoundSource s;
			s.sound = SoundOf(base);
			s.refID = ref->GetFormID();
			s.baseID = base->GetFormID();
			s.baseType = base->GetFormType();
			s.pos = ref->GetPosition();
			s.label = NameOf(base);
			s.plugin = ref->IsDynamicForm() ? std::string{} : FormUtils::GetPluginName(ref);
			s.marker = base->GetFormType() == RE::FormType::Sound;
			if (!s.sound.fileKeys.empty()) {
				s.file = SoundFiles::Find(s.sound.fileKeys.front());
			}
			if (const auto* er = ref->extraList.GetByType<RE::ExtraRadius>(); er && er->radius > 1.0f) {
				s.sound.maxRadius = er->radius;
				s.sound.minRadius = std::min(s.sound.minRadius, er->radius);
				s.ownRadius = true;
			}
			if (const auto* es = ref->extraList.GetByType<RE::ExtraSound>(); es) {
				s.playing = es->handle.IsPlaying();
			}
			s.known = Runtime::SoundAttachEngine::CanMute(base);
			s.muted = engine->IsMuted(s.refID);
			s.ruled = engine->ShouldApplyToRef(ref);
			s.playing = s.playing && !s.muted;
			// Without a sound of its own, or with that one silenced, the object is heard through its rule.
			if (!s.sound.valid || s.muted) {
				if (const auto added = engine->AddedTo(ref); added.descriptor != 0) {
					if (auto info = InfoOf(RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(added.descriptor)); info.valid) {
						s.sound = std::move(info);
						s.file = s.sound.fileKeys.empty() ? std::string{} : SoundFiles::Find(s.sound.fileKeys.front());
						s.playing = added.playing;
						s.known = true;
						s.muted = false;
						s.ownRadius = false;
					}
				}
			}
			s.dist = dist;
			out.push_back(std::move(s));
		}
		return out;
	}
}
