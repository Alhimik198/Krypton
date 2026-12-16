#pragma once

#include "Diagnostics/AuditTypes.h"

// Check of the player's cell (interior) or the loaded exterior cells around the player: missing
// files, overlapping lights, NavMesh and load door problems, links to deleted references and
// stacked duplicates. The cell is read once into a CellScan; each check is a function over it (see
// CellChecks.h), so a new check is one function and one line in the list in CellAudit.cpp.

namespace Krypton::Diagnostics
{
	struct ScannedRef
	{
		RE::TESObjectREFR*  ref{ nullptr };
		RE::TESBoundObject* base{ nullptr };
		RE::FormID          id{ 0 };
		std::string         name;
		std::string         plugin;
		RE::NiPoint3        pos;
		bool                active{ true };  // not deleted, not disabled
	};

	struct CellScan
	{
		RE::TESObjectCELL*              cell{ nullptr };  // the player's cell
		std::vector<RE::TESObjectCELL*> cells;            // cell plus loaded neighbours (exterior)
		bool                            interior{ false };
		std::vector<std::string>        cellChain;        // plugins editing the cell record
		std::vector<ScannedRef>         refs;
		bool                            truncated{ false };

		std::vector<RE::NiPoint3> navCenters;  // centre of every live NavMesh triangle
		std::size_t               navMeshes{ 0 };
		std::size_t               navTris{ 0 };
		std::size_t               deletedTris{ 0 };
		std::size_t               overlappingTris{ 0 };
	};

	struct PluginStat
	{
		std::string plugin;
		std::size_t refs{ 0 };
		bool        editsCell{ false };
	};

	struct CellReport
	{
		bool        ran{ false };
		std::string time;
		std::string cellName;
		RE::FormID  cellID{ 0 };
		bool        interior{ false };
		std::size_t refs{ 0 };
		std::size_t lights{ 0 };
		std::size_t doors{ 0 };
		std::size_t navMeshes{ 0 };
		std::size_t navTris{ 0 };
		bool        truncated{ false };

		std::vector<Issue>       issues;   // critical first
		std::vector<PluginStat>  plugins;  // most references first
		std::vector<std::string> cellChain;
	};

	using CellCheck = void (*)(const CellScan&, CellReport&);

	class CellAudit
	{
	public:
		static CellAudit* GetSingleton();

		// Queues a check of the current cell on the main thread.
		void Request();
		bool Pending() const { return pending_.load(std::memory_order_acquire); }

		std::shared_ptr<const CellReport> Latest() const;

		// Writes the latest report as .json and .txt to Data\SKSE\Plugins\Krypton\Audits.
		bool Export(std::filesystem::path& a_outJson, std::filesystem::path& a_outTxt, std::string& a_outError) const;

	private:
		CellAudit() = default;
		static CellReport Run();  // main thread

		mutable std::mutex                 mutex_;
		std::shared_ptr<const CellReport>  latest_;
		std::atomic<bool>                  pending_{ false };
	};
}
