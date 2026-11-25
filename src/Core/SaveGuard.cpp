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
		std::atomic<bool>              g_anyDeleted{ false };
	}

	void SaveGuard::MarkDeleted(RE::FormID a_refID)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lk(g_delMutex);
		g_deleted.insert(a_refID);
		g_anyDeleted.store(true, std::memory_order_release);
	}

	void SaveGuard::UnmarkDeleted(RE::FormID a_refID)
	{
		std::unique_lock lk(g_delMutex);
		g_deleted.erase(a_refID);
		g_anyDeleted.store(!g_deleted.empty(), std::memory_order_release);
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
		std::vector<RE::FormID> ids;
		{
			std::shared_lock lk(g_delMutex);
			ids.assign(g_deleted.begin(), g_deleted.end());
		}
		std::size_t n = 0;
		for (const auto id : ids) {
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); ref && !ref->IsDeleted() && !ref->IsDisabled()) {
				ref->Disable();
				Track(id, kFormFlagsBits);
				++n;
			}
		}
		if (n > 0) {
			logger::info("[SaveGuard] Re-hid {} reference(s) deleted with Krypton this session.", n);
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
