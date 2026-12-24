#pragma once

// Readers of the world used while building and by the Sounds view mode: whether an object stands on
// the navmesh, which objects make a sound (sound markers and objects with a looping sound, with
// their hearing radius), and the sounds being played right now. Ideas and readers come from X-Ray.

namespace Krypton::Building
{
	struct Box;
}

namespace Krypton::World
{
	struct SoundInfo
	{
		bool        valid{ false };
		RE::FormID  descriptor{ 0 };
		std::string descriptorName;
		std::string outputModel;
		std::string category;
		float       minRadius{ 0.0f };
		float       maxRadius{ 0.0f };
		bool        attenuates{ true };
		bool        looping{ false };
		float       staticDb{ 0.0f };
		std::size_t files{ 0 };
		std::vector<std::uint64_t> fileKeys;  // first few files, see SoundFiles::Find
	};

	struct SoundSource
	{
		RE::FormID   refID{ 0 };
		RE::FormID   baseID{ 0 };
		RE::FormType baseType{ RE::FormType::None };
		RE::NiPoint3 pos{};
		std::string  label;   // the reference's object
		std::string  plugin;
		std::string  file;    // first sound file, empty while unknown
		bool         marker{ false };     // a sound marker (SOUN) rather than an object with a sound
		bool         playing{ false };    // the game holds a playing sound for it
		bool         known{ false };      // the game tells whether it plays, and it can be silenced
		bool         muted{ false };      // silenced by a Krypton rule
		bool         ruled{ false };      // has a Krypton sound rule
		bool         ownRadius{ false };  // the radius is set on this copy
		SoundInfo    sound;
		float        dist{ 0.0f };
	};

	struct PlayingSound
	{
		RE::NiPoint3 pos{};
		float        minRadius{ 0.0f };
		float        maxRadius{ 0.0f };
		std::string  name;
		std::string  category;
		float        age{ 0.0f };   // seconds since it started
		float        life{ 2.5f };  // seconds it stays on screen
		bool         playing{ true };
	};

	// Main thread. True when the box sits on walkable navmesh (NPCs would walk through it).
	bool NavmeshUnder(const Building::Box& a_box);

	// The looping sound of a base object (sound marker, light, activator, door, moving static, hazard).
	const RE::BGSSoundDescriptorForm* SoundDescriptorOf(const RE::TESForm* a_base);
	SoundInfo                         SoundOf(const RE::TESForm* a_base);
	// Main thread. Nearest first.
	std::vector<SoundSource> CollectSounds(const RE::NiPoint3& a_center, float a_maxDist, const std::function<bool(RE::FormType)>& a_accept);

	// Sound descriptors keep only hashes of their files. The paths behind them come from an index of
	// all sound files, built on a worker thread the first time it is asked for.
	namespace SoundFiles
	{
		std::uint64_t Key(const RE::BSResource::ID& a_id);
		void          Prepare();                  // any thread, returns at once
		std::string   Find(std::uint64_t a_key);  // "sound\fx\...wav", or empty
	}

	// Sounds being played (PlayingSounds.cpp). Hooks are installed the first time it is turned on.
	namespace PlayingSounds
	{
		void                      SetEnabled(bool a_on);
		std::vector<PlayingSound> Snapshot();
		void                      Resolve();  // main thread: names and radii of new sounds
	}
}
