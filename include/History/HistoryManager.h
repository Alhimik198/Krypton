#pragma once

#include "BOS/BOSRuleResolver.h"

namespace Krypton::History
{
	enum class HistoryEventType
	{
		BOSRuntimeSwap,
		UserPreview,
		UserSaved,
		UserRollback,
		UserUndo,
		UserRedo
	};

	const char* HistoryEventTypeToString(HistoryEventType a_type);

	struct HistoryEntry
	{
		std::string      timestamp;
		HistoryEventType type{ HistoryEventType::UserPreview };
		RE::FormID       fromBaseID{ 0 };
		RE::FormID       toBaseID{ 0 };
		std::string      description;
	};

	class HistoryManager
	{
	public:
		static HistoryManager* GetSingleton();

		void EnsureSeededFromReport(const BOS::InspectionReport& a_report);
		void RecordPreview(RE::FormID a_refID, RE::FormID a_fromBaseID, RE::FormID a_toBaseID, std::string_view a_desc);
		void RecordSaved(RE::FormID a_refID, RE::FormID a_fromBaseID, RE::FormID a_toBaseID, std::string_view a_desc);
		void RecordRollback(RE::FormID a_refID, RE::FormID a_fromBaseID, RE::FormID a_toBaseID, std::string_view a_desc);

		// Appears in the history list but never enters the undo/redo stacks, which
		// are keyed on Base FormIDs and cannot describe an asset-level change.
		void RecordNote(RE::FormID a_refID, HistoryEventType a_type, std::string_view a_desc);

		bool CanUndo(RE::FormID a_refID) const;
		bool CanRedo(RE::FormID a_refID) const;
		std::optional<RE::FormID> PopUndo(RE::FormID a_refID, RE::FormID a_currentBaseID);
		std::optional<RE::FormID> PopRedo(RE::FormID a_refID, RE::FormID a_currentBaseID);

		std::vector<HistoryEntry> GetHistory(RE::FormID a_refID) const;
		void ClearAll();

	private:
		HistoryManager() = default;

		struct RefHistory
		{
			bool                      seeded{ false };
			std::vector<HistoryEntry> entries;
			std::vector<RE::FormID>   undoStack;
			std::vector<RE::FormID>   redoStack;
		};

		mutable std::mutex                      mutex_;
		std::unordered_map<RE::FormID, RefHistory> histories_;
	};
}
