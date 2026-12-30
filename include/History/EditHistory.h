#pragma once

namespace Krypton::History
{
	// One undoable edit. Both actions run on the game's main thread and return a status line.
	// An edit without a redo action (e.g. a delete) is dropped once undone.
	struct EditStep
	{
		std::string                  label;
		std::function<std::string()> undo;
		std::function<std::string()> redo;
		// Consecutive steps with the same non-empty key pushed within kMergeWindow fold into one
		// (typing a value, nudging a slider): the first step's undo, the latest step's redo.
		std::string                           mergeKey;
		std::chrono::steady_clock::time_point at{};
		// Model copies the actions bring back, lower-case, relative to meshes: no clean-up may take them.
		std::vector<std::string> models;
	};

	// Session-wide undo/redo journal of Krypton edits (saved rules, gizmo moves, deletes),
	// independent of which object is selected. Plain container: the caller runs the actions.
	class EditHistory
	{
	public:
		static EditHistory* GetSingleton();

		// Ignored while an undo/redo action is running, so replays never record themselves.
		void Push(EditStep a_step);

		bool        CanUndo() const;
		bool        CanRedo() const;
		std::string UndoLabel() const;
		std::string RedoLabel() const;

		std::unordered_set<std::string> UsedModels() const;

		std::optional<EditStep> PopUndo();
		std::optional<EditStep> PopRedo();
		void                    PushRedo(EditStep a_step);
		void                    PushUndoKeepRedo(EditStep a_step);

		// RAII marker for "an undo/redo action is running on this thread".
		class ReplayScope
		{
		public:
			ReplayScope();
			~ReplayScope();
			ReplayScope(const ReplayScope&) = delete;
			ReplayScope& operator=(const ReplayScope&) = delete;
		};
		static bool IsReplaying();

		void Clear();

	private:
		EditHistory() = default;

		static constexpr std::size_t               kMaxSteps = 200;
		static constexpr std::chrono::milliseconds kMergeWindow{ 800 };

		mutable std::mutex    mutex_;
		std::deque<EditStep>  undo_;
		std::vector<EditStep> redo_;
	};
}
