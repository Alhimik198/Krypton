#pragma once

// Favourite base objects for build mode, kept in named groups (in the user's order) in
// Data\SKSE\Plugins\Krypton\BuildFavorites.json. Objects whose plugin is missing stay in the file.
// Any thread.

namespace Krypton::Building
{
	struct FavoriteGroup
	{
		std::string             name;
		std::vector<RE::FormID> items;  // loaded objects, in order
	};

	class Favorites
	{
	public:
		static Favorites* GetSingleton();

		void Load();  // kDataLoaded

		std::vector<FavoriteGroup> Groups() const;
		std::optional<std::string> GroupOf(RE::FormID a_base) const;
		std::size_t                Count() const;

		// Adds to a group (made if missing); an object already in another group moves there.
		void Add(RE::FormID a_base, const std::string& a_group);
		void Remove(RE::FormID a_base);
		void SetOrder(const std::string& a_group, const std::vector<RE::FormID>& a_items);  // same items, new order

		bool AddGroup(const std::string& a_name);
		bool RenameGroup(const std::string& a_from, const std::string& a_to);
		void RemoveGroup(const std::string& a_name);  // its objects go to the first remaining group
		void MoveGroup(const std::string& a_name, int a_delta);

		// The group the Build section shows; Shift+C in build mode adds there.
		void        SetCurrentGroup(std::string a_name);
		std::string CurrentGroup() const;  // a valid group name, or kDefaultGroup

		static constexpr const char* kDefaultGroup = "Favorites";

	private:
		Favorites() = default;

		struct Group
		{
			std::string              name;
			std::vector<std::string> specs;  // "0x123~Plugin.esp", loaded or not
		};

		void                  SaveLocked() const;
		std::vector<Group>::iterator FindLocked(const std::string& a_name);

		mutable std::mutex lock_;
		std::vector<Group> groups_;
		std::string        current_;
	};
}
