#include "History/EditHistory.h"

namespace Krypton::History
{
	namespace
	{
		thread_local int t_replayDepth = 0;
	}

	EditHistory* EditHistory::GetSingleton()
	{
		static EditHistory singleton;
		return &singleton;
	}

	EditHistory::ReplayScope::ReplayScope() { ++t_replayDepth; }
	EditHistory::ReplayScope::~ReplayScope() { --t_replayDepth; }

	bool EditHistory::IsReplaying()
	{
		return t_replayDepth > 0;
	}

	void EditHistory::Push(EditStep a_step)
	{
		if (IsReplaying() || !a_step.undo) {
			return;
		}
		const auto       now = std::chrono::steady_clock::now();
		std::scoped_lock lk(mutex_);
		redo_.clear();
		if (!a_step.mergeKey.empty() && !undo_.empty()) {
			auto& top = undo_.back();
			if (top.mergeKey == a_step.mergeKey && now - top.at < kMergeWindow) {
				top.redo = std::move(a_step.redo);
				top.label = std::move(a_step.label);
				top.at = now;
				return;
			}
		}
		a_step.at = now;
		undo_.push_back(std::move(a_step));
		while (undo_.size() > kMaxSteps) {
			undo_.pop_front();
		}
	}

	void EditHistory::PushUndoKeepRedo(EditStep a_step)
	{
		a_step.mergeKey.clear();  // a redone step never folds into the next edit
		std::scoped_lock lk(mutex_);
		undo_.push_back(std::move(a_step));
		while (undo_.size() > kMaxSteps) {
			undo_.pop_front();
		}
	}

	void EditHistory::PushRedo(EditStep a_step)
	{
		if (!a_step.redo) {
			return;
		}
		std::scoped_lock lk(mutex_);
		redo_.push_back(std::move(a_step));
	}

	bool EditHistory::CanUndo() const
	{
		std::scoped_lock lk(mutex_);
		return !undo_.empty();
	}

	bool EditHistory::CanRedo() const
	{
		std::scoped_lock lk(mutex_);
		return !redo_.empty();
	}

	std::string EditHistory::UndoLabel() const
	{
		std::scoped_lock lk(mutex_);
		return undo_.empty() ? std::string{} : undo_.back().label;
	}

	std::string EditHistory::RedoLabel() const
	{
		std::scoped_lock lk(mutex_);
		return redo_.empty() ? std::string{} : redo_.back().label;
	}

	std::unordered_set<std::string> EditHistory::UsedModels() const
	{
		std::unordered_set<std::string> out;
		std::scoped_lock                lk(mutex_);
		for (const auto& s : undo_) {
			out.insert(s.models.begin(), s.models.end());
		}
		for (const auto& s : redo_) {
			out.insert(s.models.begin(), s.models.end());
		}
		return out;
	}

	std::optional<EditStep> EditHistory::PopUndo()
	{
		std::scoped_lock lk(mutex_);
		if (undo_.empty()) {
			return std::nullopt;
		}
		auto step = std::move(undo_.back());
		undo_.pop_back();
		return step;
	}

	std::optional<EditStep> EditHistory::PopRedo()
	{
		std::scoped_lock lk(mutex_);
		if (redo_.empty()) {
			return std::nullopt;
		}
		auto step = std::move(redo_.back());
		redo_.pop_back();
		return step;
	}

	void EditHistory::Clear()
	{
		std::scoped_lock lk(mutex_);
		undo_.clear();
		redo_.clear();
	}
}
