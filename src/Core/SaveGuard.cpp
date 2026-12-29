#include "Core/SaveGuard.h"
#include "Core/MainTask.h"
#include "Utils/FormUtils.h"

namespace Krypton::Core
{
	namespace
	{
		std::mutex                                       g_mutex;
		std::unordered_map<RE::FormID, std::uint32_t>    g_tracked;

		std::shared_mutex              g_delMutex;
		std::unordered_set<RE::FormID> g_deleted;
		std::unordered_set<RE::FormID> g_kept;
		std::atomic<bool>              g_anyDeleted{ false };
		std::atomic<bool>              g_anyHidden{ false };

		void CountLocked()
		{
			g_anyDeleted.store(!g_deleted.empty(), std::memory_order_release);
			g_anyHidden.store(!g_deleted.empty() || !g_kept.empty(), std::memory_order_release);
		}

		bool HideNow(RE::FormID a_refID)
		{
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
			if (!ref || ref->IsDeleted() || ref->IsDisabled()) {
				return false;
			}
			ref->Disable();
			SaveGuard::Track(a_refID, SaveGuard::kFormFlagsBits);
			return true;
		}
	}

	void SaveGuard::MarkDeleted(RE::FormID a_refID)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lk(g_delMutex);
		g_deleted.insert(a_refID);
		CountLocked();
	}

	void SaveGuard::UnmarkDeleted(RE::FormID a_refID)
	{
		std::unique_lock lk(g_delMutex);
		g_deleted.erase(a_refID);
		g_kept.erase(a_refID);
		CountLocked();
	}

	void SaveGuard::SetKeptHidden(std::vector<RE::FormID> a_refIDs)
	{
		std::unique_lock lk(g_delMutex);
		g_kept = { a_refIDs.begin(), a_refIDs.end() };
		g_kept.erase(0);
		CountLocked();
	}

	bool SaveGuard::MustBeHidden(RE::FormID a_refID)
	{
		if (!g_anyHidden.load(std::memory_order_acquire)) {
			return false;
		}
		std::shared_lock lk(g_delMutex);
		return g_deleted.contains(a_refID) || g_kept.contains(a_refID);
	}

	void SaveGuard::Rehide(RE::FormID a_refID)
	{
		if (MustBeHidden(a_refID) && HideNow(a_refID)) {
			logger::info("[SaveGuard] {:08X} was visible though it is deleted: hidden.", a_refID);
		}
	}

	bool SaveGuard::IsDeletedThisSession(RE::FormID a_refID)
	{
		if (!g_anyDeleted.load(std::memory_order_acquire)) {
			return false;
		}
		std::shared_lock lk(g_delMutex);
		return g_deleted.contains(a_refID);
	}

	void SaveGuard::ReapplyDeletes()
	{
		std::unordered_set<RE::FormID> ids;
		{
			std::shared_lock lk(g_delMutex);
			ids = g_kept;
			ids.insert(g_deleted.begin(), g_deleted.end());
		}
		std::size_t n = 0;
		for (const auto id : ids) {
			n += HideNow(id) ? 1 : 0;
		}
		if (n > 0) {
			logger::info("[SaveGuard] {} of {} deleted reference(s) were visible in this save: hidden.", n, ids.size());
		}
	}

	void SaveGuard::Track(RE::FormID a_refID, std::uint32_t a_changeFlags)
	{
		// Created (0xFF) references only exist in the save: dropping their change data would lose them.
		if (a_refID == 0 || a_changeFlags == 0 || (a_refID >> 24) == 0xFF) {
			return;
		}
		std::scoped_lock lk(g_mutex);
		g_tracked[a_refID] |= a_changeFlags;
	}

	void SaveGuard::Untrack(RE::FormID a_refID, std::uint32_t a_changeFlags)
	{
		std::scoped_lock lk(g_mutex);
		if (const auto it = g_tracked.find(a_refID); it != g_tracked.end()) {
			it->second &= ~a_changeFlags;
			if (it->second == 0) {
				g_tracked.erase(it);
			}
		}
	}

	std::size_t SaveGuard::GetTrackedCount()
	{
		std::scoped_lock lk(g_mutex);
		return g_tracked.size();
	}

	void SaveGuard::OnBeforeSave()
	{
		std::vector<std::pair<RE::FormID, std::uint32_t>> items;
		{
			std::scoped_lock lk(g_mutex);
			items.assign(g_tracked.begin(), g_tracked.end());
		}
		if (items.empty()) {
			return;
		}

		std::size_t removed = 0;
		for (const auto& [id, bits] : items) {
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); ref && !ref->IsDeleted()) {
				ref->RemoveChange(bits);
				++removed;
			}
		}
		logger::info("[SaveGuard] Save requested: removed Krypton change data from {} reference(s).", removed);

		// The save is serialized synchronously inside the hooked save call; this task runs after it.
		QueueMainTask([items = std::move(items)]() {
			for (const auto& [id, bits] : items) {
				if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); ref && !ref->IsDeleted()) {
					ref->AddChange(bits);
				}
			}
		});
	}
}
