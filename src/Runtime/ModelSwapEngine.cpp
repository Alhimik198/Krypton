#include "Runtime/ModelSwapEngine.h"
#include "Core/SaveGuard.h"
#include "Building/ProjectRules.h"
#include "Runtime/EffectCommon.h"
#include "Core/MainTask.h"
#include "Core/PerfMonitor.h"

#include "Assets/MeshVariantResolver.h"
#include "MO2/ModIndex.h"
#include "Runtime/EffectCommon.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/ObjectTransformManager.h"
#include "Runtime/Reference3DRefresher.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSModelDB.h>
#include <RE/B/BSResourceNiBinaryStream.h>
#include <RE/E/ErrorCodes.h>
#include <RE/S/Stream.h>

namespace Krypton::Runtime
{
	namespace
	{
		// Vtable slots of RE::TESObjectREFR, cross-checked against
		// donors\ModelSwapper\include\Hooks.h (CommonLibSSE-NG, SE + AE).
		constexpr std::size_t kLoad3DSlot = 0x6A;
		constexpr std::size_t kShouldBackgroundCloneSlot = 0x6D;

		// Load3D runs on streaming worker threads as well as the main thread. A model swap
		// rewrites the base form's TESModel path for the duration of one Load3D, and that
		// base is shared by every reference of it, so loads of the same base must not
		// overlap a swap. Bases are hashed onto stripes: a swap holds its stripe exclusive,
		// any other load while overrides exist holds it shared. Nested Load3D calls on the
		// same thread (a ref loading its children) re-enter a stripe they already hold
		// without locking it again, which a plain shared_mutex would deadlock on.
		constexpr std::size_t                   kBaseStripeCount = 256;
		std::array<std::shared_mutex, kBaseStripeCount> g_baseStripes;
		thread_local std::vector<std::uint32_t> t_heldStripes;
		std::atomic<bool>                       g_loggedNestedSwap{ false };

		// Bases that a swap may touch. Only ever grows; tiny (one entry per overridden base).
		std::shared_mutex              g_swapBasesMutex;
		std::unordered_set<RE::FormID> g_swapBases;
		std::atomic<bool>              g_anySwapBase{ false };

		void MarkSwapBase(RE::FormID a_baseID)
		{
			if (a_baseID == 0) {
				return;
			}
			{
				std::shared_lock lk(g_swapBasesMutex);
				if (g_swapBases.contains(a_baseID)) {
					return;
				}
			}
			std::unique_lock lk(g_swapBasesMutex);
			g_swapBases.insert(a_baseID);
			g_anySwapBase.store(true, std::memory_order_release);
		}

		bool IsSwapBase(RE::FormID a_baseID)
		{
			if (a_baseID == 0 || !g_anySwapBase.load(std::memory_order_acquire)) {
				return false;
			}
			std::shared_lock lk(g_swapBasesMutex);
			return g_swapBases.contains(a_baseID);
		}

		std::uint32_t BaseStripe(RE::FormID a_baseID) noexcept
		{
			return static_cast<std::uint32_t>((a_baseID * 2654435761u) >> 24) & (kBaseStripeCount - 1);
		}

		class BaseModelGuard
		{
		public:
			BaseModelGuard(RE::FormID a_baseID, bool a_exclusive)
			{
				if (a_baseID == 0) {
					return;
				}
				stripe_ = BaseStripe(a_baseID);
				if (std::ranges::find(t_heldStripes, stripe_) != t_heldStripes.end()) {
					if (a_exclusive && !g_loggedNestedSwap.exchange(true)) {
						logger::warn("[ModelSwapEngine] Nested Load3D swaps a base on a stripe this thread already holds; "
									 "running it without the exclusive lock (logged once).");
					}
					return;
				}
				if (a_exclusive) {
					g_baseStripes[stripe_].lock();
				} else {
					g_baseStripes[stripe_].lock_shared();
				}
				exclusive_ = a_exclusive;
				locked_ = true;
				t_heldStripes.push_back(stripe_);
			}

			~BaseModelGuard()
			{
				if (!locked_) {
					return;
				}
				if (const auto it = std::ranges::find(t_heldStripes, stripe_); it != t_heldStripes.end()) {
					t_heldStripes.erase(it);
				}
				if (exclusive_) {
					g_baseStripes[stripe_].unlock();
				} else {
					g_baseStripes[stripe_].unlock_shared();
				}
			}

			BaseModelGuard(const BaseModelGuard&) = delete;
			BaseModelGuard& operator=(const BaseModelGuard&) = delete;

		private:
			std::uint32_t stripe_{ 0 };
			bool          exclusive_{ false };
			bool          locked_{ false };
		};

		std::mutex            g_missingMutex;
		std::set<std::string> g_missing;  // targets of rules without a file

		void NoteModel(const std::string& a_target, bool a_there)
		{
			std::scoped_lock lk(g_missingMutex);
			if (a_there) {
				if (!g_missing.empty()) {
					g_missing.erase(a_target);
				}
			} else {
				g_missing.insert(a_target);
			}
		}

		// The game shows a red "!" for a missing file and calls it a success, so ask before the swap.
		bool ModelExists(const std::string& a_target)
		{
			const auto     rel = Assets::MeshVariantResolver::NormalizeModelPath(a_target);
			constexpr auto isNif = [](std::string_view a_head) { return a_head == "Game" || a_head == "NetI"; };
			// Read, not only looked up: MO2 and the game both keep lists of files that may be gone by now.
			std::array<char, 4> head{};
			bool                listed = false;
			if (std::ifstream in(std::filesystem::path{ "Data" } / "meshes" / std::filesystem::path(rel), std::ios::binary); in) {
				listed = true;
				if (in.read(head.data(), head.size()) && isNif({ head.data(), head.size() })) {
					return true;
				}
			}
			head = {};
			RE::BSResourceNiBinaryStream in("meshes\\" + rel);  // or packed into an archive
			const bool                   known = in.good();
			if (known && in.read(head.data(), static_cast<std::uint32_t>(head.size())) && isNif({ head.data(), head.size() })) {
				return true;
			}
			logger::warn("[ModelSwapEngine] 'meshes\\{}' cannot be read (file opens: {}, known to the game: {}).", rel, listed, known);
			return false;
		}

		std::string_view TrimPipeField(std::string_view a_field)
		{
			while (!a_field.empty() && (a_field.front() == ' ' || a_field.front() == '\t')) {
				a_field.remove_prefix(1);
			}
			while (!a_field.empty() && (a_field.back() == ' ' || a_field.back() == '\t' || a_field.back() == '\r')) {
				a_field.remove_suffix(1);
			}
			return a_field;
		}
	}

	ModelSwapEngine* ModelSwapEngine::GetSingleton()
	{
		static ModelSwapEngine singleton;
		return &singleton;
	}

	// ---------------------------------------------------------------------
	// ScopedModelSwap
	// ---------------------------------------------------------------------

	ModelSwapEngine::ScopedModelSwap::ScopedModelSwap(RE::TESForm* a_base, std::string_view a_modelPath)
	{
		if (!a_base || a_modelPath.empty()) {
			return;
		}
		auto* model = a_base->As<RE::TESModel>();
		if (!model) {
			return;
		}
		const char* current = model->GetModel();
		previous_ = current ? current : "";

		if (FormUtils::IEquals(previous_.c_str() ? previous_.c_str() : "", a_modelPath)) {
			return;  // Nothing to do; avoids a pointless string churn per load.
		}

		const std::string target{ a_modelPath };
		model_ = model;
		model_->SetModel(target.c_str());
		applied_ = true;
	}

	ModelSwapEngine::ScopedModelSwap::~ScopedModelSwap()
	{
		if (model_ && applied_) {
			model_->SetModel(previous_.c_str() ? previous_.c_str() : "");
		}
	}

	// ---------------------------------------------------------------------
	// Hooks
	// ---------------------------------------------------------------------

	RE::NiAVObject* ModelSwapEngine::Load3DHook::thunk(RE::TESObjectREFR* a_ref, bool a_backgroundLoading)
	{
		auto* engine = ModelSwapEngine::GetSingleton();
		engine->load3DCalls_.fetch_add(1, std::memory_order_relaxed);
		// Krypton's own cost only: time spent inside the game's Load3D is excluded.
		Core::PerfMonitor::ScopedHook timer(Core::PerfMonitor::Hook::Load3D, a_ref ? a_ref->GetFormID() : 0);
		auto callOrig = [&]() {
			const auto t0 = Core::PerfMonitor::NowUs();
			auto*      res = orig(a_ref, a_backgroundLoading);
			timer.Exclude(Core::PerfMonitor::NowUs() - t0);
			return res;
		};

		if (!a_ref) {
			return callOrig();
		}

		// A deleted object that the save made visible again.
		if (const auto id = a_ref->GetFormID(); Core::SaveGuard::MustBeHidden(id) && !a_ref->IsDisabled()) {
			Core::QueueMainTask([id]() { Core::SaveGuard::Rehide(id); });
		}

		// Apply persistent/preview Pos/Rot/Scale BEFORE Load3D builds 3D & Havok bodies
		// (matching BaseObjectSwapper) so static furniture & scaled objects never build at stale transforms.
		TransformOverrideEngine::GetSingleton()->ApplyPreLoad3D(a_ref);

		auto queueObjectEffectsIfNeeded = [a_ref](RE::NiAVObject* a_node) {
			if (!a_node) {
				return;
			}
			const bool needTrans = TransformOverrideEngine::GetSingleton()->ShouldApplyToRef(a_ref);
			const bool needMat = MaterialOverrideEngine::GetSingleton()->ShouldApplyToRef(a_ref);
			const bool needLight = EnbLightEngine::GetSingleton()->ShouldAttachToRef(a_ref);
			const bool needVfx = VfxAttachEngine::GetSingleton()->ShouldAttachToRef(a_ref);
			const bool needShader = EffectShaderEngine::GetSingleton()->ShouldApplyToRef(a_ref);
			const bool needSound = SoundAttachEngine::GetSingleton()->ShouldApplyToRef(a_ref);
			if (!needTrans && !needMat && !needLight && !needVfx && !needShader && !needSound) {
				return;
			}
			const auto handle = a_ref->GetHandle();
			Core::QueueMainTask([handle, needTrans, needMat, needLight, needVfx, needShader, needSound]() {
				if (needTrans) {
					TransformOverrideEngine::GetSingleton()->ApplyToHandle(handle);
				}
				if (needMat) {
					MaterialOverrideEngine::GetSingleton()->ApplyToHandle(handle);
				}
				if (needLight) {
					EnbLightEngine::GetSingleton()->ApplyToHandle(handle);
				}
				if (needVfx) {
					VfxAttachEngine::GetSingleton()->ApplyToHandle(handle);
				}
				if (needShader) {
					EffectShaderEngine::GetSingleton()->ApplyToHandle(handle);
				}
				if (needSound) {
					SoundAttachEngine::GetSingleton()->ApplyToHandle(handle);
				}
			});
		};

		if (!engine->hasAnyOverride_.load(std::memory_order_relaxed)) {
			auto* res = callOrig();
			queueObjectEffectsIfNeeded(res);
			return res;
		}

		auto*            base = a_ref->GetBaseObject();
		const RE::FormID baseID = base ? base->GetFormID() : 0;

		std::optional<std::string> override;
		try {
			override = engine->ResolveOverride(a_ref->GetFormID(), baseID);
		} catch (...) {
			override.reset();
		}

		if (override && !override->empty()) {
			const bool there = ModelExists(*override);
			NoteModel(*override, there);
			if (!there) {
				const auto err = std::format("The file 'meshes\\{}' is missing; the original model is shown", *override);
				logger::error("[ModelSwapEngine] Load3D Ref={}: {}.", FormUtils::FormatHexFormID(a_ref->GetFormID()), err);
				{
					std::unique_lock errLock(engine->mutex_);
					engine->lastLoadErrors_[a_ref->GetFormID()] = err;
				}
				override.reset();
			}
		}

		if (!override || override->empty()) {
			// A swap rewrites the base form's TESModel path for the duration of a Load3D,
			// and that base is shared by every reference of it. For bases that can be
			// swapped, hold the base's stripe shared so this load never reads a path
			// another thread has swapped in. Other bases take no lock at all.
			BaseModelGuard guard(IsSwapBase(baseID) ? baseID : 0, false);
			auto*          res = callOrig();
			queueObjectEffectsIfNeeded(res);
			return res;
		}

		RE::NiAVObject* result = nullptr;
		bool            applied = false;
		MarkSwapBase(baseID);  // covers refs whose base could not be looked up at registration
		{
			BaseModelGuard  guard(baseID, true);
			ScopedModelSwap swap(base, *override);
			applied = swap.Applied();
			if (applied) {
				engine->swapCount_.fetch_add(1);
			}
			result = callOrig();
		}

		// Safe fallback (C): if the engine failed to produce 3D for the overridden path,
		// ScopedModelSwap's destructor has already restored TESModel to the original path,
		// so immediately re-invoke Load3D once rather than leaving the object invisible.
		if (result == nullptr && applied) {
			const std::string err = std::format(
				"Failed to load override NIF '{}' (BSModelDB/Load3D returned null); restored original model",
				*override);
			{
				std::unique_lock errLock(engine->mutex_);
				engine->lastLoadErrors_[a_ref->GetFormID()] = err;
			}
			logger::error("[ModelSwapEngine] Load3D Ref={}: {} — running fallback orig Load3D...",
				FormUtils::FormatHexFormID(a_ref->GetFormID()), err);

			{
				BaseModelGuard guard(baseID, false);  // baseID is a swap base by now
				result = callOrig();
			}
			logger::info("[ModelSwapEngine] Fallback Load3D Ref={} -> node={}{}",
				FormUtils::FormatHexFormID(a_ref->GetFormID()),
				result != nullptr,
				result ? std::format(", attached={}", result->parent != nullptr) : "");
			queueObjectEffectsIfNeeded(result);
			return result;
		}

		if (const char* name = result && applied ? result->name.c_str() : nullptr; name && FormUtils::ToLower(name).contains("marker_error")) {
			NoteModel(*override, false);
			logger::error("[ModelSwapEngine] Load3D Ref={}: the game shows its error marker instead of '{}'.", FormUtils::FormatHexFormID(a_ref->GetFormID()), *override);
		}

		if (result != nullptr) {
			engine->ClearLastLoadError(a_ref->GetFormID());
		}

		logger::info("[ModelSwapEngine] Load3D Ref={} override='{}' applied={} -> node={}{}",
			FormUtils::FormatHexFormID(a_ref->GetFormID()),
			*override,
			applied,
			result != nullptr,
			result ? std::format(", attached={}", result->parent != nullptr) : "");

		queueObjectEffectsIfNeeded(result);
		return result;
	}

	bool ModelSwapEngine::ShouldBackgroundCloneHook::thunk(RE::TESObjectREFR* a_ref)
	{
		// Pass straight through, the way donors\ModelSwapper does. Forcing false
		// here changed how the engine loads references that we override, which is
		// a behaviour change we have no reason to make.
		ModelSwapEngine::GetSingleton()->cloneCalls_.fetch_add(1, std::memory_order_relaxed);
		return orig(a_ref);
	}

	void ModelSwapEngine::InstallHooks()
	{
		if (hooksInstalled_) {
			return;
		}
		try {
			REL::Relocation<std::uintptr_t> vtbl{ RE::TESObjectREFR::VTABLE[0] };
			Load3DHook::orig = vtbl.write_vfunc(kLoad3DSlot, Load3DHook::thunk);
			ShouldBackgroundCloneHook::orig = vtbl.write_vfunc(kShouldBackgroundCloneSlot, ShouldBackgroundCloneHook::thunk);
			installedLoad3DThunk_ = reinterpret_cast<std::uintptr_t>(&Load3DHook::thunk);
			hooksInstalled_ = true;
			logger::info("[ModelSwapEngine] Installed TESObjectREFR::Load3D (vfunc 0x{:X}) and "
						 "ShouldBackgroundClone (vfunc 0x{:X}) hooks.",
				kLoad3DSlot, kShouldBackgroundCloneSlot);
		} catch (const std::exception& e) {
			logger::error("[ModelSwapEngine] Failed to install model hooks: {}", e.what());
		} catch (...) {
			logger::error("[ModelSwapEngine] Failed to install model hooks (unknown exception).");
		}
	}

	void ModelSwapEngine::VerifyHooks()
	{
		if (!hooksInstalled_) {
			return;
		}
		try {
			const auto* vtable = reinterpret_cast<std::uintptr_t*>(RE::TESObjectREFR::VTABLE[0].address());
			const auto  current = vtable[kLoad3DSlot];
			if (current == installedLoad3DThunk_) {
				logger::info("[ModelSwapEngine] vfunc 0x{:X} still ours — model swapping is live.", kLoad3DSlot);
				return;
			}
			logger::warn("[ModelSwapEngine] vfunc 0x{:X} was replaced by another plugin "
						 "(ours=0x{:X}, now=0x{:X}) — reinstalling on top of it.",
				kLoad3DSlot, installedLoad3DThunk_, current);

			REL::Relocation<std::uintptr_t> vtbl{ RE::TESObjectREFR::VTABLE[0] };
			Load3DHook::orig = vtbl.write_vfunc(kLoad3DSlot, Load3DHook::thunk);
			installedLoad3DThunk_ = reinterpret_cast<std::uintptr_t>(&Load3DHook::thunk);
		} catch (const std::exception& e) {
			logger::error("[ModelSwapEngine] VerifyHooks failed: {}", e.what());
		} catch (...) {
			logger::error("[ModelSwapEngine] VerifyHooks failed (unknown).");
		}
	}

	// ---------------------------------------------------------------------
	// Override store
	// ---------------------------------------------------------------------

	void ModelSwapEngine::RecomputeFastPathLocked()
	{
		// Register the bases that can be swapped before the fast path turns on, so loads of
		// those bases start taking their stripe before the first swap can happen.
		for (const auto& [baseID, rec] : persistentByBase_) {
			MarkSwapBase(baseID);
		}
		for (const auto& [baseID, rec] : modByBase_) {
			MarkSwapBase(baseID);
		}
		auto markRefBase = [](RE::FormID a_refID) {
			if (const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID); ref) {
				if (const auto* base = ref->GetBaseObject(); base) {
					MarkSwapBase(base->GetFormID());
				}
			}
		};
		for (const auto& [refID, path] : previewByRef_) {
			markRefBase(refID);
		}
		for (const auto& [refID, rec] : persistentByRef_) {
			markRefBase(refID);
		}
		for (const auto& [refID, rec] : modByRef_) {
			markRefBase(refID);
		}
		hasAnyOverride_.store(!previewByRef_.empty() || !persistentByRef_.empty() || !persistentByBase_.empty() || !modByRef_.empty() || !modByBase_.empty());
	}

	std::optional<std::string> ModelSwapEngine::ResolveOverride(RE::FormID a_refID, RE::FormID a_baseID) const
	{
		// Hot path: cell streaming calls Load3D for every reference.
		if (!hasAnyOverride_.load(std::memory_order_relaxed)) {
			return std::nullopt;
		}

		std::shared_lock lock(mutex_);

		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		if (const auto it = persistentByRef_.find(a_refID); it != persistentByRef_.end()) {
			return it->second.targetModel;
		}
		if (const auto it = modByRef_.find(a_refID); it != modByRef_.end()) {
			return it->second.targetModel;
		}
		if (a_baseID != 0) {
			if (const auto it = persistentByBase_.find(a_baseID); it != persistentByBase_.end()) {
				return it->second.targetModel;
			}
			if (const auto it = modByBase_.find(a_baseID); it != modByBase_.end()) {
				return it->second.targetModel;
			}
		}
		return std::nullopt;
	}

	void ModelSwapEngine::SetPreviewOverride(RE::FormID a_refID, std::string_view a_modelPath)
	{
		std::unique_lock lock(mutex_);
		if (a_modelPath.empty()) {
			previewByRef_.erase(a_refID);
		} else {
			previewByRef_[a_refID] = std::string{ a_modelPath };
		}
		RecomputeFastPathLocked();
	}

	void ModelSwapEngine::ClearPreviewOverride(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void ModelSwapEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<std::string> ModelSwapEngine::GetPreviewOverride(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	void ModelSwapEngine::SavePersistentOverride(const MeshOverrideRecord& a_record)
	{
		{
			std::unique_lock lock(mutex_);
			if (a_record.byReference) {
				persistentByRef_[a_record.formID] = a_record;
			} else {
				persistentByBase_[a_record.formID] = a_record;
			}
			RecomputeFastPathLocked();
		}
		Building::ProjectRules::Changed("model", static_cast<int>(a_record.byReference ? EffectScope::Reference : EffectScope::BaseForm), a_record.spec, false);
	}

	bool ModelSwapEngine::RemovePersistentOverride(RE::FormID a_formID, bool a_byReference)
	{
		std::string spec;
		{
			std::unique_lock lock(mutex_);
			auto&            map = a_byReference ? persistentByRef_ : persistentByBase_;
			const auto       it = map.find(a_formID);
			if (it == map.end()) {
				return false;
			}
			spec = it->second.spec;
			map.erase(it);
			RecomputeFastPathLocked();
		}
		Building::ProjectRules::Changed("model", static_cast<int>(a_byReference ? EffectScope::Reference : EffectScope::BaseForm), spec, true);
		return true;
	}

	std::optional<MeshOverrideRecord> ModelSwapEngine::FindPersistentOverride(RE::FormID a_refID, RE::FormID a_baseID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = persistentByRef_.find(a_refID); it != persistentByRef_.end()) {
			return it->second;
		}
		if (a_baseID != 0) {
			if (const auto it = persistentByBase_.find(a_baseID); it != persistentByBase_.end()) {
				return it->second;
			}
		}
		return std::nullopt;
	}

	std::size_t ModelSwapEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return persistentByRef_.size() + persistentByBase_.size();
	}

	std::size_t ModelSwapEngine::GetPreviewCount() const
	{
		std::shared_lock lock(mutex_);
		return previewByRef_.size();
	}

	std::vector<MeshOverrideRecord> ModelSwapEngine::GetPersistentRecords() const
	{
		std::shared_lock lock(mutex_);
		std::vector<MeshOverrideRecord> out;
		out.reserve(persistentByRef_.size() + persistentByBase_.size());
		for (const auto& [id, rec] : persistentByRef_) {
			out.push_back(rec);
		}
		for (const auto& [id, rec] : persistentByBase_) {
			out.push_back(rec);
		}
		std::ranges::sort(out, [](const MeshOverrideRecord& a, const MeshOverrideRecord& b) {
			return a.spec < b.spec;
		});
		return out;
	}

	std::unordered_set<std::string> ModelSwapEngine::GetActivePreviewPaths() const
	{
		std::unordered_set<std::string> out;
		std::shared_lock                lock(mutex_);
		for (const auto& [refID, path] : previewByRef_) {
			const auto lower = FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(path));
			if (lower.starts_with("krypton\\_preview\\")) {
				out.insert(lower);
			}
		}
		return out;
	}

	std::string ModelSwapEngine::GetLastLoadError(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = lastLoadErrors_.find(a_refID); it != lastLoadErrors_.end()) {
			return it->second;
		}
		return {};
	}

	void ModelSwapEngine::ClearLastLoadError(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		lastLoadErrors_.erase(a_refID);
	}

	bool ModelSwapEngine::RegisterLooseAsset(std::string_view a_modelPath, std::string* a_outError)
	{
		const std::string relModel = Assets::MeshVariantResolver::NormalizeModelPath(a_modelPath);
		if (relModel.empty()) {
			if (a_outError) {
				*a_outError = "Model path is empty";
			}
			return false;
		}

		const std::string     fullRel = std::format("meshes\\{}", relModel);
		const auto            diskPath = std::filesystem::path{ "Data" } / std::filesystem::path(fullRel);
		std::error_code       ec;
		if (!std::filesystem::is_regular_file(diskPath, ec) || std::filesystem::file_size(diskPath, ec) == 0) {
			const std::string err = std::format("File not found or empty on VFS disk: '{}'", FormUtils::PathToUtf8(diskPath));
			logger::warn("[ModelSwapEngine] RegisterLooseAsset: {}", err);
			if (a_outError) {
				*a_outError = err;
			}
			return false;
		}

		bool                      registeredInTree = false;
		RE::BSResource::ErrorCode openErr = RE::BSResource::ErrorCode::kNone;
		{
			// BSResource OpenFile / RegisterLoose. AE 1.6.1170 IDs found by binary comparison
			// (SE 68483..68490 map 1:1 to AE 69838..69845), see docs/AE_1_6_1170_AND_DMENU_REPORT.md.
			using OpenFileFn = RE::BSResource::ErrorCode (*)(const char*, RE::BSTSmartPointer<RE::BSResource::Stream>&, bool, RE::BSResource::Location*);
			using RegisterLooseFn = bool (*)(const char*, RE::BSTSmartPointer<RE::BSResource::Stream>&);

			REL::Relocation<OpenFileFn>      openFile{ RELOCATION_ID(68484, 69839) };
			REL::Relocation<RegisterLooseFn> registerLoose{ RELOCATION_ID(68490, 69845) };
			if (openFile.address() != 0 && registerLoose.address() != 0) {
				RE::BSTSmartPointer<RE::BSResource::Stream> stream;
				openErr = openFile(fullRel.c_str(), stream, false, nullptr);
				if (openErr == RE::BSResource::ErrorCode::kNone && stream) {
					registeredInTree = registerLoose(fullRel.c_str(), stream);
				}
			}
		}

		RE::NiPointer<RE::NiNode>       modelNode;
		RE::BSModelDB::DBTraits::ArgsType args{};
		const auto                        demandErr = RE::BSModelDB::Demand(relModel.c_str(), modelNode, args);
		const bool                        ok = (demandErr == RE::BSResource::ErrorCode::kNone && modelNode != nullptr);

		logger::info("[ModelSwapEngine] RegisterLooseAsset('{}'): openErr={}, treeReg={}, DemandErr={}, node={}",
			fullRel,
			static_cast<int>(openErr),
			registeredInTree,
			static_cast<int>(demandErr),
			modelNode != nullptr);

		if (!ok && a_outError) {
			*a_outError = std::format("BSModelDB::Demand failed for '{}' (openErr={}, DemandErr={})",
				relModel, static_cast<int>(openErr), static_cast<int>(demandErr));
		}
		return ok;
	}

	// ---------------------------------------------------------------------
	// Persistence
	// ---------------------------------------------------------------------

	std::filesystem::path ModelSwapEngine::GetPatchFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Meshes.ini";
	}

	std::filesystem::path ModelSwapEngine::GetBackupDir()
	{
		return GetKryptonBackupDir();
	}

	namespace
	{
		// Patch lines whose form or source mesh is missing this session (plugin or mod disabled).
		// They are written back unchanged, so a temporarily missing mod never costs the user an edit.
		std::mutex               g_heldMeshMutex;
		std::vector<std::string> g_heldRefLines;
		std::vector<std::string> g_heldFormLines;

		void HoldMeshLine(bool a_byReference, std::string a_line)
		{
			std::scoped_lock lk(g_heldMeshMutex);
			(a_byReference ? g_heldRefLines : g_heldFormLines).push_back(std::move(a_line));
		}
	}

	void ModelSwapEngine::SetModRules(std::vector<MeshOverrideRecord> a_rules)
	{
		std::unique_lock lock(mutex_);
		modByRef_.clear();
		modByBase_.clear();
		for (auto& r : a_rules) {
			const auto id = r.formID;
			(r.byReference ? modByRef_ : modByBase_)[id] = std::move(r);
		}
		RecomputeFastPathLocked();
	}

	std::vector<MeshOverrideRecord> ModelSwapEngine::GetModRules() const
	{
		std::shared_lock                lock(mutex_);
		std::vector<MeshOverrideRecord> out;
		for (const auto* m : { &modByRef_, &modByBase_ }) {
			for (const auto& [id, r] : *m) {
				out.push_back(r);
			}
		}
		return out;
	}

	std::unordered_set<std::string> ModelSwapEngine::UsedModelPaths() const
	{
		std::unordered_set<std::string> out;
		const auto                      add = [&](std::string_view a_path) { out.insert(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(a_path))); };
		{
			std::shared_lock lock(mutex_);
			for (const auto* m : { &persistentByRef_, &persistentByBase_, &modByRef_, &modByBase_ }) {
				for (const auto& [id, r] : *m) {
					add(r.targetModel);
				}
			}
			for (const auto& [id, path] : previewByRef_) {
				add(path);
			}
		}
		std::scoped_lock lk(g_heldMeshMutex);
		for (const auto* lines : { &g_heldRefLines, &g_heldFormLines }) {
			for (const auto& line : *lines) {
				if (const auto bar = line.rfind('|'); bar != std::string::npos) {
					add(TrimPipeField(std::string_view(line).substr(bar + 1)));
				}
			}
		}
		return out;
	}

	std::vector<std::string> ModelSwapEngine::MissingModels() const
	{
		std::vector<std::string> out;
		{
			std::scoped_lock lk(g_missingMutex);
			out.assign(g_missing.begin(), g_missing.end());
		}
		if (!out.empty()) {
			const auto used = UsedModelPaths();  // its rule may be gone by now
			std::erase_if(out, [&](const std::string& t) { return !used.contains(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(t))); });
		}
		return out;
	}

	namespace
	{
		// "0x012345~Plugin.esp", as WritePatchFile writes it.
		bool IsFormSpec(std::string_view a_spec)
		{
			const auto tilde = a_spec.find('~');
			auto       id = a_spec.substr(0, tilde);
			if (tilde == std::string_view::npos || tilde + 1 >= a_spec.size()) {
				return false;
			}
			if (id.starts_with("0x") || id.starts_with("0X")) {
				id.remove_prefix(2);
			}
			while (!id.empty() && id.back() == ' ') {
				id.remove_suffix(1);
			}
			return !id.empty() && id.size() <= 8 && std::ranges::all_of(id, [](unsigned char c) { return std::isxdigit(c) != 0; });
		}
	}

	void ModelSwapEngine::LoadPatchFile(bool a_again)
	{
		{
			std::scoped_lock lk(g_missingMutex);
			g_missing.clear();
		}
		const Building::ProjectRules::Quiet quiet;  // read, not made
		{
			std::scoped_lock lk(g_heldMeshMutex);
			g_heldRefLines.clear();
			g_heldFormLines.clear();
		}
		{
			std::unique_lock lock(mutex_);
			persistentByRef_.clear();
			persistentByBase_.clear();
			RecomputeFastPathLocked();
		}

		rulesKnown_.store(false);
		const bool wasBroken = a_again && rulesBroken_;
		rulesBroken_ = false;
		const auto      path = GetPatchFilePath();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			rulesBroken_ = wasBroken;
			logger::info("[ModelSwapEngine] No mesh patch file yet ('{}').", FormUtils::PathToUtf8(path));
			return;
		}

		std::ifstream file(path);
		if (!file) {
			logger::error("[ModelSwapEngine] Cannot open '{}'.", FormUtils::PathToUtf8(path));
			rulesBroken_ = true;
			return;
		}

		std::size_t loaded{ 0 };
		std::size_t failed{ 0 };
		bool        byReference{ true };
		bool        refSection{ false }, formSection{ false };  // every file has both
		std::size_t damaged{ 0 };
		const auto  bad = [&](std::string_view a_line) {
			logger::error("[ModelSwapEngine] A line of the mesh patch cannot be read: '{}'", a_line);
			++damaged;
		};
		std::string line;

		while (std::getline(file, line)) {
			auto trimmed = FormUtils::Trim(line);
			if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#') {
				continue;
			}
			if (trimmed.front() == '[') {
				const auto section = FormUtils::ToLower(trimmed);
				if (section == "[references]") {
					byReference = refSection = true;
				} else if (section == "[forms]") {
					byReference = false;
					formSection = true;
				} else {
					bad(trimmed);
				}
				continue;
			}

			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) {
				bad(trimmed);
				continue;
			}

			MeshOverrideRecord rec;
			rec.byReference = byReference;
			rec.spec = FormUtils::Trim(std::string_view(trimmed).substr(0, eq));
			// Cut off or overwritten with something else: not a rule that waits for its plugin.
			if (!IsFormSpec(rec.spec) || !FormUtils::ToLower(trimmed).ends_with(".nif") || std::ranges::count(trimmed, '|') < 2) {
				bad(trimmed);
				continue;
			}
			rec.formID = FormUtils::ResolveFormSpec(rec.spec);
			if (rec.formID == 0) {
				logger::warn("[ModelSwapEngine] Patch entry kept on hold, form not found (plugin not loaded?): '{}'", rec.spec);
				HoldMeshLine(byReference, std::string{ trimmed });
				++failed;
				continue;
			}

			// value: originalModel | sourceMod | targetModel
			// Reconstruct sourceMod if legacy/custom lines placed '|' inside sourceMod (e.g. bsa:Archive.bsa|Mod).
			const auto fields = FormUtils::Split(std::string_view(trimmed).substr(eq + 1), "|");
			if (fields.size() < 2) {
				++failed;
				continue;
			}
			rec.originalModel = std::string{ TrimPipeField(fields.front()) };
			if (fields.size() >= 3) {
				rec.targetModel = std::string{ TrimPipeField(fields.back()) };
				std::string joinedSource;
				for (std::size_t fi = 1; fi + 1 < fields.size(); ++fi) {
					if (!joinedSource.empty()) {
						joinedSource.push_back('|');
					}
					joinedSource += TrimPipeField(fields[fi]);
				}
				// Upgrade legacy "bsa:<archive>|<mod>" to '@' delimiter in memory.
				if (FormUtils::ToLower(joinedSource).starts_with("bsa:")) {
					if (const auto bar = joinedSource.find('|', 4); bar != std::string::npos) {
						joinedSource[bar] = '@';
					}
				}
				rec.sourceMod = std::move(joinedSource);
			} else {
				rec.sourceMod = std::string{ TrimPipeField(fields[1]) };
				rec.targetModel = rec.originalModel;
			}

			if (rec.targetModel.empty() ||
				FormUtils::IEquals(
					Assets::MeshVariantResolver::NormalizeModelPath(rec.targetModel),
					Assets::MeshVariantResolver::NormalizeModelPath(rec.originalModel))) {
				logger::info("[ModelSwapEngine] Skipping no-op patch entry '{}': target matches original '{}'.",
					rec.spec, rec.originalModel);
				++failed;
				continue;
			}

			// Re-materialize if missing (e.g. overwrite cleaned) or migrated from BSA / v1.3.
			bool              needRegister = false;
			const auto        virtualTarget = std::filesystem::path{ "Data" } / "meshes" / std::filesystem::path(rec.targetModel);
			if (!std::filesystem::exists(virtualTarget, ec) && !rec.sourceMod.empty()) {
				Assets::MeshVariant variant;
				std::string         wantBsaName;
				std::string         wantModName = rec.sourceMod;
				if (FormUtils::ToLower(rec.sourceMod).starts_with("bsa:")) {
					const auto rest = std::string_view(rec.sourceMod).substr(4);
					auto       sep = rest.find('@');
					if (sep == std::string_view::npos) {
						sep = rest.find('|');
					}
					if (sep != std::string_view::npos) {
						wantBsaName = std::string(rest.substr(0, sep));
						wantModName = std::string(rest.substr(sep + 1));
					} else {
						wantBsaName = std::string(rest);
					}
				}
				variant.modName = wantModName;
				variant.originalModel = rec.originalModel;
				variant.modelPath = rec.targetModel;

				const auto* index = MO2::ModIndex::GetSingleton();
				if (index->IsReady()) {
					const auto providers = index->FindProviders(std::format("meshes\\{}", rec.originalModel));
					for (const auto& provider : providers) {
						const bool bsaMatch = !wantBsaName.empty() && provider.isFromBsa &&
											  FormUtils::IEquals(provider.bsaName, wantBsaName);
						const bool looseMatch = wantBsaName.empty() && !provider.isFromBsa &&
												FormUtils::IEquals(provider.modName, wantModName);
						if (bsaMatch || looseMatch) {
							variant.realPath = provider.realPath;
							variant.fileSize = provider.fileSize;
							variant.isFromBsa = provider.isFromBsa;
							variant.bsaName = provider.bsaName;
							variant.bsaRank = provider.bsaRank;
							variant.bsaLocation = provider.bsaLocation;
							break;
						}
					}
				}
				std::string error;
				const bool  hasSrc = variant.isFromBsa ? !variant.bsaLocation.archivePath.empty() : !variant.realPath.empty();
				if (!hasSrc || !Assets::MeshVariantResolver::GetSingleton()->Materialize(variant, false, error)) {
					logger::warn("[ModelSwapEngine] Patch entry '{}' cannot be re-materialized from '{}' ({}); kept on hold.",
						rec.spec, rec.sourceMod, error.empty() ? "source not found" : error);
					HoldMeshLine(byReference, std::string{ trimmed });
					NoteModel(rec.targetModel, false);
					++failed;
					continue;
				}
				logger::info("[ModelSwapEngine] '{}' was missing and is made again from '{}'.", rec.targetModel, rec.sourceMod);
				needRegister = true;
			}
			if (needRegister) {
				std::string regErr;
				RegisterLooseAsset(rec.targetModel, &regErr);
			}

			SavePersistentOverride(rec);
			++loaded;
		}

		rulesBroken_ = wasBroken || !refSection || !formSection || damaged > 0 || file.bad();
		rulesKnown_.store(!rulesBroken_);
		if (rulesBroken_) {
			logger::error("[ModelSwapEngine] '{}' is empty or damaged. No model copy is deleted in this session; the Backups tab has earlier versions.", FormUtils::PathToUtf8(path));
		}
		logger::info("[ModelSwapEngine] Loaded mesh patch '{}': {} override(s) active, {} skipped, {} unreadable.",
			FormUtils::PathToUtf8(path), loaded, failed, damaged);
	}

	bool ModelSwapEngine::WritePatchFile(std::string& a_outMessage)
	{
		const auto path = GetPatchFilePath();

		std::vector<MeshOverrideRecord> byRef;
		std::vector<MeshOverrideRecord> byBase;
		{
			std::shared_lock lock(mutex_);
			for (const auto& [id, rec] : persistentByRef_) {
				byRef.push_back(rec);
			}
			for (const auto& [id, rec] : persistentByBase_) {
				byBase.push_back(rec);
			}
		}
		const auto bySpec = [](const MeshOverrideRecord& a, const MeshOverrideRecord& b) { return a.spec < b.spec; };
		std::ranges::sort(byRef, bySpec);
		std::ranges::sort(byBase, bySpec);

		std::ostringstream out;
		out << "; Krypton — asset (NIF) overrides\n"
			<< "; Generated " << FormUtils::FormatDateTimeNow() << "\n"
			<< "; Format:  <FormID>~<Plugin> = <OriginalModel> | <SourceMod> | <LoadedModel>\n"
			<< "; Applied by Krypton.dll itself (TESObjectREFR::Load3D hook) —\n"
			<< "; neither Base Object Swapper nor Model Swapper is required.\n";

		auto sanitizePipeSource = [](std::string src) {
			if (FormUtils::ToLower(src).starts_with("bsa:")) {
				if (const auto bar = src.find('|', 4); bar != std::string::npos) {
					src[bar] = '@';
				}
			}
			std::ranges::replace(src, '|', '_');
			return src;
		};

		std::vector<std::string> heldRef;
		std::vector<std::string> heldForm;
		{
			std::scoped_lock lk(g_heldMeshMutex);
			heldRef = g_heldRefLines;
			heldForm = g_heldFormLines;
		}
		// A held line loses to a live override of the same form (the user re-did the swap meanwhile).
		const auto dropSuperseded = [](std::vector<std::string>& a_held, const std::vector<MeshOverrideRecord>& a_live) {
			std::erase_if(a_held, [&](const std::string& a_line) {
				const auto spec = FormUtils::ToLower(FormUtils::Trim(std::string_view(a_line).substr(0, a_line.find('='))));
				return std::ranges::any_of(a_live, [&](const MeshOverrideRecord& r) { return FormUtils::ToLower(r.spec) == spec; });
			});
		};
		dropSuperseded(heldRef, byRef);
		dropSuperseded(heldForm, byBase);

		out << "\n[References]\n";
		for (const auto& rec : byRef) {
			out << rec.spec << " = " << rec.originalModel << " | " << sanitizePipeSource(rec.sourceMod) << " | " << rec.targetModel << "\n";
		}
		for (const auto& held : heldRef) {
			out << held << "\n";
		}
		out << "\n[Forms]\n";
		for (const auto& rec : byBase) {
			out << rec.spec << " = " << rec.originalModel << " | " << sanitizePipeSource(rec.sourceMod) << " | " << rec.targetModel << "\n";
		}
		for (const auto& held : heldForm) {
			out << held << "\n";
		}

		if (!WriteTextAtomicWithBackup(path, GetBackupDir(), "Krypton_Meshes", out.str(), a_outMessage)) {
			return false;
		}

		if (!rulesBroken_) {
			rulesKnown_.store(true);  // the first rules of all
		}
		a_outMessage = std::format("Swapped models saved: {}", byRef.size() + byBase.size());
		logger::info("[ModelSwapEngine] {}", a_outMessage);
		return true;
	}

	// ---------------------------------------------------------------------
	// 3D refresh
	// ---------------------------------------------------------------------

	bool ModelSwapEngine::Refresh3D(RE::TESObjectREFR* a_ref, std::string& a_outMessage)
	{
		return Refresh3D(a_ref, a_outMessage, nullptr);
	}

	bool ModelSwapEngine::Refresh3D(
		RE::TESObjectREFR*                     a_ref,
		std::string&                           a_outMessage,
		std::function<void(bool, std::string)> a_onComplete)
	{
		if (!a_ref) {
			a_outMessage = "Reference is gone.";
			return false;
		}

		// Rebuilding 3D is engine work with real failure modes, so it lives in one
		// place for both axes — see Runtime/Reference3DRefresher.
		Reference3DRefresher::GetSingleton()->Request(a_ref->GetHandle(), "mesh swap",
			[cb = std::move(a_onComplete)](bool a_ok, const std::string& a_msg) {
				if (!a_ok) {
					logger::warn("[ModelSwapEngine] 3D refresh reported: {}", a_msg);
				}
				if (cb) {
					cb(a_ok, a_msg);
				}
			});

		a_outMessage = "3D rebuild queued.";
		return true;
	}
}
