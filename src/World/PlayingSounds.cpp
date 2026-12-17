#include "Utils/FormUtils.h"
#include "World/WorldLayers.h"

#include <RE/B/BGSSoundCategory.h>
#include <RE/B/BGSSoundDescriptorForm.h>
#include <RE/B/BGSSoundOutput.h>
#include <RE/B/BGSStandardSoundDef.h>
#include <RE/B/BSGameSound.h>
#include <RE/B/BSISoundCategory.h>
#include <RE/B/BSISoundOutputModel.h>
#include <RE/B/BSXAudio2GameSound.h>

// Sounds being played (ported from X-Ray's DynamicAudioTracker): three virtual functions of the
// game's sound object (set position, play, stop) are hooked the first time the layer is turned on;
// they only note the sound and its position. Names and hearing radii are looked up on the main
// thread. Music is skipped.

namespace Krypton::World::PlayingSounds
{
	namespace
	{
		constexpr std::size_t   kMaxEvents = 64;
		constexpr std::uint32_t kTypeMusic = 1u << 5;
		constexpr std::uint32_t kFlagPlaying = 1u << 5;
		constexpr std::uint32_t kFlagPositionSet = 1u << 20;

		using Clock = std::chrono::steady_clock;

		// Fields of BSGameSound read by offset (verified in X-Ray), guarded against bad pointers.
		struct SoundPod
		{
			RE::BSResource::ID             resource{};
			std::uint32_t                  type{ 0 };
			std::uint32_t                  flags{ 0 };
			std::uint32_t                  durationMs{ 0 };
			const RE::BSISoundCategory*    category{ nullptr };
			const RE::BSISoundOutputModel* output{ nullptr };
		};

		bool ReadPod(const RE::BSGameSound* a_s, SoundPod& a_out) noexcept
		{
			if (!a_s) {
				return false;
			}
			__try {
				const auto* raw = reinterpret_cast<const std::byte*>(a_s);
				std::memcpy(&a_out.resource, raw + 0x40, sizeof(a_out.resource));
				std::memcpy(&a_out.type, raw + 0x50, sizeof(a_out.type));
				std::memcpy(&a_out.flags, raw + 0x5C, sizeof(a_out.flags));
				std::memcpy(&a_out.durationMs, raw + 0x60, sizeof(a_out.durationMs));
				std::memcpy(&a_out.category, raw + 0xB0, sizeof(a_out.category));
				std::memcpy(&a_out.output, raw + 0xB8, sizeof(a_out.output));
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		bool ValidPos(const RE::NiPoint3& a_p) noexcept
		{
			return std::isfinite(a_p.x) && std::isfinite(a_p.y) && std::isfinite(a_p.z) && std::fabs(a_p.x) + std::fabs(a_p.y) + std::fabs(a_p.z) > 1.0f;
		}

		bool EmitterPos(const RE::BSGameSound* a_s, RE::NiPoint3& a_out) noexcept
		{
			__try {
				using Fn = void (*)(const RE::BSGameSound*, RE::NiPoint3&);
				const auto* vtbl = *reinterpret_cast<const std::uintptr_t* const*>(a_s);
				if (!vtbl || vtbl[0x10] == 0) {
					return false;
				}
				reinterpret_cast<Fn>(vtbl[0x10])(a_s, a_out);
				return ValidPos(a_out);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		struct Radii
		{
			bool  ok{ false };
			bool  attenuates{ true };
			float minR{ 0.0f };
			float maxR{ 0.0f };
			const RE::BGSSoundOutput* form{ nullptr };
		};

		Radii ReadRadii(const RE::BSISoundOutputModel* a_om) noexcept
		{
			Radii r;
			if (!a_om) {
				return r;
			}
			__try {
				r.attenuates = a_om->DoGetAttenuatesWithDistance();
				if (const auto* att = a_om->DoGetAttenuation(); att) {
					r.minR = att->GetMinDistance();
					r.maxR = att->GetMaxDistance();
				}
				r.form = skyrim_cast<const RE::BGSSoundOutput*>(a_om);
				r.ok = true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				r.ok = false;
			}
			return r;
		}

		const RE::BGSSoundCategory* CategoryForm(const RE::BSISoundCategory* a_c) noexcept
		{
			if (!a_c) {
				return nullptr;
			}
			__try {
				return skyrim_cast<const RE::BGSSoundCategory*>(a_c);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return nullptr;
			}
		}

		std::uint64_t ResourceKey(const RE::BSResource::ID& a_id) { return (static_cast<std::uint64_t>(a_id.dir) << 32) | a_id.file; }

		struct Event
		{
			std::uintptr_t                 key{ 0 };
			SoundPod                       pod;
			RE::NiPoint3                   pos{};
			bool                           playing{ true };
			float                          life{ 2.5f };
			Clock::time_point              started{};
		};

		struct State
		{
			std::atomic<bool>                                   enabled{ false };
			std::once_flag                                      hooked;
			std::mutex                                          lock;
			std::vector<Event>                                  events;
			std::unordered_map<std::uintptr_t, std::pair<RE::NiPoint3, Clock::time_point>> positions;
			std::vector<PlayingSound>                           snapshot;  // guarded by lock
			std::unordered_map<std::uint64_t, std::string>      names;     // sound file -> descriptor name (main thread)
			bool                                                namesBuilt{ false };
		};

		State& S()
		{
			static State s;
			return s;
		}

		void Note(RE::BSGameSound* a_s, const RE::NiPoint3* a_pos)
		{
			SoundPod pod;
			if (!ReadPod(a_s, pod) || (pod.type & kTypeMusic) != 0) {
				return;
			}
			const auto key = reinterpret_cast<std::uintptr_t>(a_s);
			const auto now = Clock::now();
			auto&      s = S();
			std::scoped_lock lk(s.lock);
			RE::NiPoint3 pos{};
			bool         got = false;
			if (a_pos) {
				if (s.positions.size() > 128) {
					s.positions.clear();
				}
				s.positions[key] = { *a_pos, now };
				pos = *a_pos;
				got = true;
			} else if (const auto it = s.positions.find(key); it != s.positions.end() && now - it->second.second < std::chrono::seconds(2)) {
				pos = it->second.first;
				got = true;
			}
			if (!got && (pod.flags & kFlagPositionSet) != 0) {
				got = EmitterPos(a_s, pos);
			}
			if (!got) {
				return;
			}
			for (auto& e : s.events) {
				if (e.key == key) {
					e.pos = pos;
					if (!a_pos) {  // played again
						e.started = now;
						e.playing = true;
					}
					return;
				}
			}
			if (a_pos && (pod.flags & kFlagPlaying) == 0) {
				return;  // only a position update of a sound that is not playing
			}
			Event e;
			e.key = key;
			e.pod = pod;
			e.pos = pos;
			e.started = now;
			e.life = std::clamp(static_cast<float>(pod.durationMs) * 0.001f + 1.2f, 2.2f, 5.5f);
			if (s.events.size() >= kMaxEvents) {
				s.events.erase(s.events.begin());
			}
			s.events.push_back(e);
		}

		struct SetPositionHook
		{
			static void thunk(RE::BSGameSound* a_s, const RE::NiPoint3& a_pos)
			{
				func(a_s, a_pos);
				if (S().enabled.load(std::memory_order_relaxed) && ValidPos(a_pos)) {
					Note(a_s, &a_pos);
				}
			}
			inline static REL::Relocation<decltype(thunk)> func;
			static constexpr std::size_t                   idx{ 0x0F };
		};

		struct PlayHook
		{
			static void thunk(RE::BSGameSound* a_s)
			{
				func(a_s);
				if (S().enabled.load(std::memory_order_relaxed)) {
					Note(a_s, nullptr);
				}
			}
			inline static REL::Relocation<decltype(thunk)> func;
			static constexpr std::size_t                   idx{ 0x15 };
		};

		struct StopHook
		{
			static void thunk(RE::BSGameSound* a_s)
			{
				func(a_s);
				if (!S().enabled.load(std::memory_order_relaxed)) {
					return;
				}
				auto&            s = S();
				const auto       key = reinterpret_cast<std::uintptr_t>(a_s);
				std::scoped_lock lk(s.lock);
				s.positions.erase(key);
				for (auto& e : s.events) {
					if (e.key == key && e.playing) {
						e.playing = false;
						const float age = std::chrono::duration<float>(Clock::now() - e.started).count();
						e.life = std::min(e.life, age + 0.9f);
					}
				}
			}
			inline static REL::Relocation<decltype(thunk)> func;
			static constexpr std::size_t                   idx{ 0x17 };
		};

		void BuildNames()
		{
			auto& s = S();
			if (s.namesBuilt) {
				return;
			}
			s.namesBuilt = true;
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			for (const auto* sdf : dh->GetFormArray<RE::BGSSoundDescriptorForm>()) {
				const auto* def = sdf && sdf->soundDescriptor ? skyrim_cast<RE::BGSStandardSoundDef*>(sdf->soundDescriptor) : nullptr;
				if (!def) {
					continue;
				}
				const auto name = FormUtils::GetEditorID(sdf);
				for (const auto& f : def->soundFiles) {
					s.names.try_emplace(ResourceKey(f), name.empty() ? std::format("{:08X}", sdf->GetFormID()) : name);
				}
			}
			logger::info("[Sounds] {} sound files known by name.", s.names.size());
		}
	}

	void SetEnabled(bool a_on)
	{
		auto& s = S();
		if (a_on) {
			std::call_once(s.hooked, []() {
				REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSXAudio2GameSound[0] };
				SetPositionHook::func = vtbl.write_vfunc(SetPositionHook::idx, SetPositionHook::thunk);
				PlayHook::func = vtbl.write_vfunc(PlayHook::idx, PlayHook::thunk);
				StopHook::func = vtbl.write_vfunc(StopHook::idx, StopHook::thunk);
				logger::info("[Sounds] Watching played sounds (BSXAudio2GameSound 0x0F, 0x15, 0x17).");
			});
		}
		s.enabled.store(a_on);
		if (!a_on) {
			std::scoped_lock lk(s.lock);
			s.events.clear();
			s.positions.clear();
			s.snapshot.clear();
		}
	}

	void Resolve()
	{
		auto& s = S();
		if (!s.enabled.load()) {
			return;
		}
		BuildNames();
		const auto         now = Clock::now();
		std::vector<Event> events;
		{
			std::scoped_lock lk(s.lock);
			std::erase_if(s.events, [&](const Event& e) {
				const float age = std::chrono::duration<float>(now - e.started).count();
				return age > (e.playing ? std::max(e.life, 6.0f) : e.life);
			});
			std::erase_if(s.positions, [&](const auto& kv) { return now - kv.second.second > std::chrono::seconds(4); });
			events = s.events;
		}
		std::vector<PlayingSound> out;
		for (const auto& e : events) {
			const auto r = ReadRadii(e.pod.output);
			if (r.ok && !r.attenuates && r.maxR <= 1.0f) {
				continue;  // heard everywhere (interface, music-like)
			}
			PlayingSound p;
			p.pos = e.pos;
			p.minRadius = r.minR;
			p.maxRadius = r.maxR > 1.0f ? r.maxR : 380.0f;
			p.playing = e.playing;
			p.age = std::chrono::duration<float>(now - e.started).count();
			p.life = e.playing ? std::max(e.life, 4.0f) : e.life;
			if (const auto* cat = CategoryForm(e.pod.category); cat) {
				p.category = FormUtils::GetEditorID(cat);
			}
			if (const auto it = s.names.find(ResourceKey(e.pod.resource)); it != s.names.end()) {
				p.name = it->second;
			} else if (r.form) {
				p.name = FormUtils::GetEditorID(r.form);
			}
			if (p.name.empty()) {
				p.name = p.category.empty() ? std::format("{:08X}", e.pod.resource.file) : p.category;
			}
			out.push_back(std::move(p));
		}
		std::scoped_lock lk(s.lock);
		s.snapshot = std::move(out);
	}

	std::vector<PlayingSound> Snapshot()
	{
		auto&            s = S();
		std::scoped_lock lk(s.lock);
		return s.snapshot;
	}
}
