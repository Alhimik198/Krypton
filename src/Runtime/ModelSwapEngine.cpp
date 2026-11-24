#include "Runtime/ModelSwapEngine.h"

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

		// Load3D runs on worker threads during cell streaming, and nested loads
		// happen for a single reference, so the lock has to be recursive.
		std::recursive_mutex g_swapMutex;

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

		if (!a_ref) {
			return orig(a_ref, a_backgroundLoading);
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
			SKSE::GetTaskInterface()->AddTask([handle, needTrans, needMat, needLight, needVfx, needShader, needSound]() {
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

		std::optional<std::string> override;
		if (engine->hasAnyOverride_.load(std::memory_order_relaxed)) {
			try {
				override = engine->ResolveOverride(a_ref->GetFormID(),
					a_ref->GetBaseObject() ? a_ref->GetBaseObject()->GetFormID() : 0);
			} catch (...) {
				override.reset();
			}
		}

		if (!override || override->empty()) {
			auto* res = orig(a_ref, a_backgroundLoading);
			queueObjectEffectsIfNeeded(res);
			return res;
		}

		std::scoped_lock lock(g_swapMutex);
		RE::NiAVObject*  result = nullptr;
		bool             applied = false;
		{
			ScopedModelSwap swap(a_ref->GetBaseObject(), *override);
			applied = swap.Applied();
			if (applied) {
				engine->swapCount_.fetch_add(1);
			}
			result = orig(a_ref, a_backgroundLoading);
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

			result = orig(a_ref, a_backgroundLoading);
			logger::info("[ModelSwapEngine] Fallback Load3D Ref={} -> node={}{}",
				FormUtils::FormatHexFormID(a_ref->GetFormID()),
				result != nullptr,
				result ? std::format(", attached={}", result->parent != nullptr) : "");
			queueObjectEffectsIfNeeded(result);
			return result;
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
		hasAnyOverride_.store(!previewByRef_.empty() || !persistentByRef_.empty() || !persistentByBase_.empty());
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
		if (a_baseID != 0) {
			if (const auto it = persistentByBase_.find(a_baseID); it != persistentByBase_.end()) {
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
		std::unique_lock lock(mutex_);
		if (a_record.byReference) {
			persistentByRef_[a_record.formID] = a_record;
		} else {
			persistentByBase_[a_record.formID] = a_record;
		}
		RecomputeFastPathLocked();
	}

	bool ModelSwapEngine::RemovePersistentOverride(RE::FormID a_formID, bool a_byReference)
	{
		std::unique_lock lock(mutex_);
		const bool removed = (a_byReference ? persistentByRef_.erase(a_formID) : persistentByBase_.erase(a_formID)) > 0;
		RecomputeFastPathLocked();
		return removed;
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
		if (REL::Module::IsSE()) {
			using OpenFileFn = RE::BSResource::ErrorCode (*)(const char*, RE::BSTSmartPointer<RE::BSResource::Stream>&, bool, RE::BSResource::Location*);
			using RegisterLooseFn = bool (*)(const char*, RE::BSTSmartPointer<RE::BSResource::Stream>&);

			REL::Relocation<OpenFileFn>      openFile{ REL::ID(68484) };
			REL::Relocation<RegisterLooseFn> registerLoose{ REL::ID(68490) };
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
		return std::filesystem::path{ "Data" } / "SKSE" / "Plugins" / "Krypton" / "Krypton_Meshes.ini";
	}

	std::filesystem::path ModelSwapEngine::GetBackupDir()
	{
		return GetKryptonBackupDir();
	}

	void ModelSwapEngine::LoadPatchFile()
	{
		{
			std::unique_lock lock(mutex_);
			persistentByRef_.clear();
			persistentByBase_.clear();
			RecomputeFastPathLocked();
		}

		const auto      path = GetPatchFilePath();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			logger::info("[ModelSwapEngine] No mesh patch file yet ('{}').", FormUtils::PathToUtf8(path));
			return;
		}

		std::ifstream file(path);
		if (!file) {
			logger::error("[ModelSwapEngine] Cannot open '{}'.", FormUtils::PathToUtf8(path));
			return;
		}

		std::size_t loaded{ 0 };
		std::size_t failed{ 0 };
		bool        byReference{ true };
		std::string line;

		while (std::getline(file, line)) {
			auto trimmed = FormUtils::Trim(line);
			if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#') {
				continue;
			}
			if (trimmed.front() == '[') {
				byReference = FormUtils::ToLower(trimmed).find("reference") != std::string::npos;
				continue;
			}

			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) {
				continue;
			}

			MeshOverrideRecord rec;
			rec.byReference = byReference;
			rec.spec = FormUtils::Trim(std::string_view(trimmed).substr(0, eq));
			rec.formID = FormUtils::ResolveFormSpec(rec.spec);
			if (rec.formID == 0) {
				logger::warn("[ModelSwapEngine] Patch entry skipped, form not found: '{}'", rec.spec);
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
					logger::warn("[ModelSwapEngine] Patch entry '{}' cannot be re-materialized from '{}' ({}); skipped.",
						rec.spec, rec.sourceMod, error.empty() ? "source not found" : error);
					++failed;
					continue;
				}
				needRegister = true;
			}
			if (needRegister) {
				std::string regErr;
				RegisterLooseAsset(rec.targetModel, &regErr);
			}

			SavePersistentOverride(rec);
			++loaded;
		}

		logger::info("[ModelSwapEngine] Loaded mesh patch '{}': {} override(s) active, {} skipped.",
			FormUtils::PathToUtf8(path), loaded, failed);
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

		out << "\n[References]\n";
		for (const auto& rec : byRef) {
			out << rec.spec << " = " << rec.originalModel << " | " << sanitizePipeSource(rec.sourceMod) << " | " << rec.targetModel << "\n";
		}
		out << "\n[Forms]\n";
		for (const auto& rec : byBase) {
			out << rec.spec << " = " << rec.originalModel << " | " << sanitizePipeSource(rec.sourceMod) << " | " << rec.targetModel << "\n";
		}

		if (!WriteTextAtomicWithBackup(path, GetBackupDir(), "Krypton_Meshes", out.str(), a_outMessage)) {
			return false;
		}

		a_outMessage = std::format("Saved {} reference + {} form mesh override(s) to {}",
			byRef.size(), byBase.size(), FormUtils::PathToUtf8(path));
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
