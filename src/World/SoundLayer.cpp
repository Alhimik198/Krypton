#include "Core/MainTask.h"
#include "Utils/FormUtils.h"
#include "World/WorldLayers.h"

#include <RE/B/BGSSoundCategory.h>
#include <RE/B/BGSSoundDescriptorForm.h>
#include <RE/B/BGSSoundOutput.h>
#include <RE/B/BGSStandardSoundDef.h>
#include <RE/T/TESSound.h>

// Sound sources around the player (after X-Ray's audio layer) and the layers' refresh cycle.

namespace Krypton::World
{
	namespace
	{
		constexpr auto        kRefresh = std::chrono::milliseconds(400);
		constexpr std::size_t kMaxNavTris = 6000;
		constexpr std::size_t kMaxSounds = 300;

		const RE::BGSSoundDescriptorForm* DescriptorOf(const RE::TESForm* a_base)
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

		std::string NameOf(const RE::TESForm* a_form)
		{
			auto s = FormUtils::GetEditorID(a_form);
			return s.empty() ? FormUtils::GetDisplayName(a_form) : s;
		}
	}

	SoundInfo SoundOf(const RE::TESForm* a_base)
	{
		static std::mutex                               cacheLock;
		static std::unordered_map<RE::FormID, SoundInfo> cache;

		SoundInfo   out;
		const auto* sdf = DescriptorOf(a_base);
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

	std::vector<SoundSource> CollectSounds(const RE::NiPoint3& a_center, float a_maxDist)
	{
		std::vector<SoundSource> out;
		auto*                    tes = RE::TES::GetSingleton();
		auto*                    player = RE::PlayerCharacter::GetSingleton();
		if (!tes || !player) {
			return out;
		}
		tes->ForEachReferenceInRange(player, a_maxDist, [&](RE::TESObjectREFR* a_ref) {
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted() || a_ref->IsActor()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			auto* base = a_ref->GetBaseObject();
			auto  info = SoundOf(base);
			if (!info.valid) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			SoundSource s;
			s.refID = a_ref->GetFormID();
			s.pos = a_ref->GetPosition();
			s.label = NameOf(base);
			s.plugin = a_ref->IsDynamicForm() ? std::string{} : FormUtils::GetPluginName(a_ref);
			s.marker = base->GetFormType() == RE::FormType::Sound;
			s.sound = std::move(info);
			s.dist = s.pos.GetDistance(a_center);
			out.push_back(std::move(s));
			return RE::BSContainer::ForEachResult::kContinue;
		});
		std::ranges::sort(out, {}, &SoundSource::dist);
		if (out.size() > kMaxSounds) {
			out.resize(kMaxSounds);
		}
		return out;
	}

	// ---- refresh ----

	WorldLayers* WorldLayers::GetSingleton()
	{
		static WorldLayers instance;
		return &instance;
	}

	LayerSettings WorldLayers::Settings() const
	{
		std::scoped_lock lk(lock_);
		return settings_;
	}

	void WorldLayers::SetSettings(const LayerSettings& a_s)
	{
		{
			std::scoped_lock lk(lock_);
			settings_ = a_s;
			if (!a_s.navmesh) {
				nav_ = std::make_shared<NavSnapshot>();
			}
			if (!a_s.sounds) {
				sounds_ = std::make_shared<std::vector<SoundSource>>();
			}
		}
		PlayingSounds::SetEnabled(a_s.playing);
		last_ = {};
	}

	void WorldLayers::RequestRefresh()
	{
		const auto s = Settings();
		if (!s.navmesh && !s.sounds && !s.playing) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		const auto every = (s.navmesh || s.sounds) ? kRefresh : std::chrono::milliseconds(100);
		if (now - last_ < every || pending_.exchange(true)) {
			return;
		}
		last_ = now;
		Core::QueueMainTask([this, s]() {
			Collect(s);
			pending_.store(false);
		});
	}

	void WorldLayers::Collect(LayerSettings a_s)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		const auto center = player->GetPosition();
		std::shared_ptr<const NavSnapshot>              nav;
		std::shared_ptr<const std::vector<SoundSource>> sounds;
		if (a_s.navmesh) {
			nav = std::make_shared<NavSnapshot>(CollectNavmesh(center, a_s.distance, kMaxNavTris));
		}
		if (a_s.sounds) {
			sounds = std::make_shared<std::vector<SoundSource>>(CollectSounds(center, a_s.distance));
		}
		if (a_s.playing) {
			PlayingSounds::Resolve();
		}
		std::scoped_lock lk(lock_);
		if (nav && settings_.navmesh) {
			nav_ = std::move(nav);
		}
		if (sounds && settings_.sounds) {
			sounds_ = std::move(sounds);
		}
	}

	std::shared_ptr<const NavSnapshot> WorldLayers::Navmesh() const
	{
		std::scoped_lock lk(lock_);
		return nav_;
	}

	std::shared_ptr<const std::vector<SoundSource>> WorldLayers::Sounds() const
	{
		std::scoped_lock lk(lock_);
		return sounds_;
	}

	std::vector<PlayingSound> WorldLayers::Playing() const
	{
		return Settings().playing ? PlayingSounds::Snapshot() : std::vector<PlayingSound>{};
	}
}
