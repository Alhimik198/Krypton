#pragma once

// World layers drawn over the scene while building: the navmesh (where NPCs can walk) and sound
// sources (sound markers and objects with a looping sound, with their hearing radius), plus the
// sounds being played right now. Gathered on the main thread a few times a second; the overlay
// reads copies. Ideas and readers come from X-Ray.

namespace Krypton::Building
{
	struct Box;
}

namespace Krypton::World
{
	struct NavTri
	{
		RE::NiPoint3  v[3];
		std::uint16_t flags{ 0 };  // BSNavmeshTriangle::TriangleFlag
		bool          border[3]{};  // edge with nothing beyond it
		bool          link[3]{};    // edge that continues into a neighbouring navmesh
		bool          door{ false };
		bool          obstacle{ false };
		float         dist{ 0.0f };
	};

	struct NavSnapshot
	{
		std::vector<NavTri> tris;  // farthest first
		std::size_t         meshes{ 0 };
		std::size_t         total{ 0 };  // triangles in the loaded navmeshes
	};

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
	};

	struct SoundSource
	{
		RE::FormID   refID{ 0 };
		RE::NiPoint3 pos{};
		std::string  label;   // the reference's object
		std::string  plugin;
		bool         marker{ false };  // a sound marker (SOUN) rather than an object with a sound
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

	struct LayerSettings
	{
		bool  navmesh{ false };
		bool  navBorders{ true };   // red edges where the navmesh ends
		bool  sounds{ false };
		bool  playing{ false };     // sounds being played (needs a hook on the game's sound object)
		float distance{ 3000.0f };
	};

	class WorldLayers
	{
	public:
		static WorldLayers* GetSingleton();

		LayerSettings Settings() const;
		void          SetSettings(const LayerSettings& a_s);  // any thread

		// Render thread, every frame: asks the main thread for fresh data when due.
		void RequestRefresh();

		std::shared_ptr<const NavSnapshot>              Navmesh() const;
		std::shared_ptr<const std::vector<SoundSource>> Sounds() const;
		std::vector<PlayingSound>                       Playing() const;

	private:
		WorldLayers() = default;
		void Collect(LayerSettings a_s);  // main thread

		mutable std::mutex                              lock_;
		LayerSettings                                   settings_;
		std::shared_ptr<const NavSnapshot>              nav_{ std::make_shared<NavSnapshot>() };
		std::shared_ptr<const std::vector<SoundSource>> sounds_{ std::make_shared<std::vector<SoundSource>>() };
		std::atomic<bool>                               pending_{ false };
		std::chrono::steady_clock::time_point           last_{};
	};

	// Main thread. Navmesh of the loaded cells around a_center.
	NavSnapshot CollectNavmesh(const RE::NiPoint3& a_center, float a_maxDist, std::size_t a_maxTris);
	// Main thread. True when the box sits on walkable navmesh (NPCs would walk through it).
	bool NavmeshUnder(const Building::Box& a_box);

	// Sound of a base object (sound marker, light, activator, door, moving static, hazard).
	SoundInfo SoundOf(const RE::TESForm* a_base);
	std::vector<SoundSource> CollectSounds(const RE::NiPoint3& a_center, float a_maxDist);

	// Sounds being played (PlayingSounds.cpp). Hooks are installed the first time it is turned on.
	namespace PlayingSounds
	{
		void                      SetEnabled(bool a_on);
		std::vector<PlayingSound> Snapshot();
		void                      Resolve();  // main thread: names and radii of new sounds
	}
}
