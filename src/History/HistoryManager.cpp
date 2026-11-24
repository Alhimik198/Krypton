#include "History/HistoryManager.h"
#include "Utils/FormUtils.h"

namespace Krypton::History
{
	const char* HistoryEventTypeToString(HistoryEventType a_type)
	{
		switch (a_type) {
		case HistoryEventType::BOSRuntimeSwap:
			return "BOS Runtime";
		case HistoryEventType::UserPreview:
			return "User Preview";
		case HistoryEventType::UserSaved:
			return "User Saved";
		case HistoryEventType::UserRollback:
			return "User Rollback";
		case HistoryEventType::UserUndo:
			return "User Undo";
		case HistoryEventType::UserRedo:
			return "User Redo";
		default:
			return "Event";
		}
	}

	HistoryManager* HistoryManager::GetSingleton()
	{
		static HistoryManager instance;
		return &instance;
	}

	void HistoryManager::EnsureSeededFromReport(const BOS::InspectionReport& a_report)
	{
		std::scoped_lock lock(mutex_);
		auto&            rh = histories_[a_report.refFormID];
		if (rh.seeded) {
			return;
		}
		rh.seeded = true;

		const auto now = FormUtils::FormatTimestampNow();
		rh.entries.push_back(HistoryEntry{
			.timestamp = now,
			.type = HistoryEventType::BOSRuntimeSwap,
			.fromBaseID = a_report.originalBaseID,
			.toBaseID = a_report.originalBaseID,
			.description = std::format("Original -> {} ({})", a_report.originalBaseEditorID.empty() ? a_report.originalBaseSpec : a_report.originalBaseEditorID, a_report.originalBasePlugin)
		});

		if (a_report.isBosSwapped && a_report.appliedHistory.size() > 1) {
			const auto& post = a_report.appliedHistory[1];
			rh.entries.push_back(HistoryEntry{
				.timestamp = now,
				.type = HistoryEventType::BOSRuntimeSwap,
				.fromBaseID = a_report.originalBaseID,
				.toBaseID = post.formID,
				.description = std::format("BOS [{}] -> {} ({})", post.sourceIni, post.displayName, post.pluginName)
			});
		}
	}

	void HistoryManager::RecordPreview(RE::FormID a_refID, RE::FormID a_fromBaseID, RE::FormID a_toBaseID, std::string_view a_desc)
	{
		std::scoped_lock lock(mutex_);
		auto&            rh = histories_[a_refID];
		if (a_fromBaseID != 0 && a_fromBaseID != a_toBaseID) {
			rh.undoStack.push_back(a_fromBaseID);
			rh.redoStack.clear();
		}
		rh.entries.push_back(HistoryEntry{
			.timestamp = FormUtils::FormatTimestampNow(),
			.type = HistoryEventType::UserPreview,
			.fromBaseID = a_fromBaseID,
			.toBaseID = a_toBaseID,
			.description = std::string(a_desc)
		});
	}

	void HistoryManager::RecordSaved(RE::FormID a_refID, RE::FormID a_fromBaseID, RE::FormID a_toBaseID, std::string_view a_desc)
	{
		std::scoped_lock lock(mutex_);
		auto&            rh = histories_[a_refID];
		rh.entries.push_back(HistoryEntry{
			.timestamp = FormUtils::FormatTimestampNow(),
			.type = HistoryEventType::UserSaved,
			.fromBaseID = a_fromBaseID,
			.toBaseID = a_toBaseID,
			.description = std::string(a_desc)
		});
	}

	void HistoryManager::RecordRollback(RE::FormID a_refID, RE::FormID a_fromBaseID, RE::FormID a_toBaseID, std::string_view a_desc)
	{
		std::scoped_lock lock(mutex_);
		auto&            rh = histories_[a_refID];
		if (a_fromBaseID != 0 && a_fromBaseID != a_toBaseID) {
			rh.undoStack.push_back(a_fromBaseID);
			rh.redoStack.clear();
		}
		rh.entries.push_back(HistoryEntry{
			.timestamp = FormUtils::FormatTimestampNow(),
			.type = HistoryEventType::UserRollback,
			.fromBaseID = a_fromBaseID,
			.toBaseID = a_toBaseID,
			.description = std::string(a_desc)
		});
	}

	void HistoryManager::RecordNote(RE::FormID a_refID, HistoryEventType a_type, std::string_view a_desc)
	{
		std::scoped_lock lock(mutex_);
		auto& hist = histories_[a_refID];
		hist.entries.push_back(HistoryEntry{
			FormUtils::FormatTimestampNow(),
			a_type,
			0,
			0,
			std::string{ a_desc } });
	}

	bool HistoryManager::CanUndo(RE::FormID a_refID) const
	{
		std::scoped_lock lock(mutex_);
		if (const auto it = histories_.find(a_refID); it != histories_.end()) {
			return !it->second.undoStack.empty();
		}
		return false;
	}

	bool HistoryManager::CanRedo(RE::FormID a_refID) const
	{
		std::scoped_lock lock(mutex_);
		if (const auto it = histories_.find(a_refID); it != histories_.end()) {
			return !it->second.redoStack.empty();
		}
		return false;
	}

	std::optional<RE::FormID> HistoryManager::PopUndo(RE::FormID a_refID, RE::FormID a_currentBaseID)
	{
		std::scoped_lock lock(mutex_);
		const auto       it = histories_.find(a_refID);
		if (it == histories_.end() || it->second.undoStack.empty()) {
			return std::nullopt;
		}
		const auto target = it->second.undoStack.back();
		it->second.undoStack.pop_back();
		if (a_currentBaseID != 0) {
			it->second.redoStack.push_back(a_currentBaseID);
		}
		it->second.entries.push_back(HistoryEntry{
			.timestamp = FormUtils::FormatTimestampNow(),
			.type = HistoryEventType::UserUndo,
			.fromBaseID = a_currentBaseID,
			.toBaseID = target,
			.description = std::format("Undo -> {}", FormUtils::FormatHexFormID(target))
		});
		return target;
	}

	std::optional<RE::FormID> HistoryManager::PopRedo(RE::FormID a_refID, RE::FormID a_currentBaseID)
	{
		std::scoped_lock lock(mutex_);
		const auto       it = histories_.find(a_refID);
		if (it == histories_.end() || it->second.redoStack.empty()) {
			return std::nullopt;
		}
		const auto target = it->second.redoStack.back();
		it->second.redoStack.pop_back();
		if (a_currentBaseID != 0) {
			it->second.undoStack.push_back(a_currentBaseID);
		}
		it->second.entries.push_back(HistoryEntry{
			.timestamp = FormUtils::FormatTimestampNow(),
			.type = HistoryEventType::UserRedo,
			.fromBaseID = a_currentBaseID,
			.toBaseID = target,
			.description = std::format("Redo -> {}", FormUtils::FormatHexFormID(target))
		});
		return target;
	}

	std::vector<HistoryEntry> HistoryManager::GetHistory(RE::FormID a_refID) const
	{
		std::scoped_lock lock(mutex_);
		if (const auto it = histories_.find(a_refID); it != histories_.end()) {
			return it->second.entries;
		}
		return {};
	}

	void HistoryManager::ClearAll()
	{
		std::scoped_lock lock(mutex_);
		histories_.clear();
	}
}
