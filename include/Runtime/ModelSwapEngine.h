#pragma once

namespace Krypton::Runtime
{
	// A saved asset-level override, as persisted in Krypton_Meshes.ini.
	struct MeshOverrideRecord
	{
		std::string spec;           // "0x00012345~Skyrim.esm"
		RE::FormID  formID{ 0 };    // Resolved at load time
		std::string originalModel;  // TESModel-relative path that was overridden
		std::string sourceMod;      // Mod folder the chosen asset came from
		std::string targetModel;    // TESModel-relative path actually loaded
		bool        byReference{ true };
	};

	// Our own model swapping engine: no Base Object Swapper and no Model Swapper
	// required at runtime.
	//
	// Technique (verified against donors\ModelSwapper\include\Hooks.h):
	//   hook TESObjectREFR::Load3D (vfunc 0x6A) and ShouldBackgroundClone (0x6D),
	//   set the base form's TESModel path for the duration of the call, let the
	//   engine build the scene graph from it, then put the original path back.
	// The base form is therefore never permanently modified and no form is cloned,
	// so two references of the same base can show different meshes.
	class ModelSwapEngine
	{
	public:
		static ModelSwapEngine* GetSingleton();

		void InstallHooks();
		bool AreHooksInstalled() const { return hooksInstalled_; }

		// --- Transient preview (lost on cancel / load / exit) ---
		void SetPreviewOverride(RE::FormID a_refID, std::string_view a_modelPath);
		void ClearPreviewOverride(RE::FormID a_refID);
		void ClearAllPreviews();
		std::optional<std::string> GetPreviewOverride(RE::FormID a_refID) const;

		// --- Persistent overrides (Krypton_Meshes.ini) ---
		void SavePersistentOverride(const MeshOverrideRecord& a_record);
		bool RemovePersistentOverride(RE::FormID a_formID, bool a_byReference);
		std::optional<MeshOverrideRecord> FindPersistentOverride(RE::FormID a_refID, RE::FormID a_baseID) const;

		// The layer brought by mods (Building/ProjectRules.h).
		void                            SetModRules(std::vector<MeshOverrideRecord> a_rules);
		std::vector<MeshOverrideRecord> GetModRules() const;

		void LoadPatchFile(bool a_again = false);  // again: after a write of our own, a damaged file before it still counts
		bool WritePatchFile(std::string& a_outMessage);

		static std::filesystem::path GetPatchFilePath();
		static std::filesystem::path GetBackupDir();

		// Rebuilds the 3D of a reference so a changed model takes effect,
		// restoring position / rotation / scale afterwards. Main thread only.
		static bool Refresh3D(RE::TESObjectREFR* a_ref, std::string& a_outMessage);
		static bool Refresh3D(
			RE::TESObjectREFR*                     a_ref,
			std::string&                           a_outMessage,
			std::function<void(bool, std::string)> a_onComplete);

		// Registers a newly created/extracted loose file under Data\meshes\<a_modelPath>
		// in the engine's startup BSResource loose-file B-tree and warms BSModelDB.
		static bool RegisterLooseAsset(std::string_view a_modelPath, std::string* a_outError = nullptr);

		std::unordered_set<std::string> GetActivePreviewPaths() const;
		// Every model a rule names: saved, of mods, on hold and previews. Lower-case, relative to meshes.
		std::unordered_set<std::string> UsedModelPaths() const;
		// False when Krypton_Meshes.ini is not there or could not be read: nobody knows then which copies are needed.
		bool                            RulesKnown() const { return rulesKnown_.load(); }
		// Rules whose model file is not there: the original model shows instead. Any thread.
		std::vector<std::string>        MissingModels() const;
		std::string                     GetLastLoadError(RE::FormID a_refID) const;
		void                            ClearLastLoadError(RE::FormID a_refID);

		std::size_t GetPersistentCount() const;
		std::size_t GetPreviewCount() const;
		std::size_t GetSwapCount() const { return swapCount_.load(); }
		std::uint64_t GetLoad3DCallCount() const { return load3DCalls_.load(); }
		std::uint64_t GetCloneCallCount() const { return cloneCalls_.load(); }

		// Another plugin loading later can overwrite the same vtable slots.
		// Call after every plugin has installed its hooks to check we are still there.
		void VerifyHooks();
		std::vector<MeshOverrideRecord> GetPersistentRecords() const;

	private:
		ModelSwapEngine() = default;

		// Looked up inside the Load3D hook; returns the model path to force.
		std::optional<std::string> ResolveOverride(RE::FormID a_refID, RE::FormID a_baseID) const;

		struct Load3DHook
		{
			static RE::NiAVObject* thunk(RE::TESObjectREFR* a_ref, bool a_backgroundLoading);
			static inline REL::Relocation<decltype(thunk)> orig;
		};

		struct ShouldBackgroundCloneHook
		{
			static bool thunk(RE::TESObjectREFR* a_ref);
			static inline REL::Relocation<decltype(thunk)> orig;
		};

		// Applies the model path for the duration of a scope and reverts it after.
		class ScopedModelSwap
		{
		public:
			ScopedModelSwap(RE::TESForm* a_base, std::string_view a_modelPath);
			~ScopedModelSwap();
			ScopedModelSwap(const ScopedModelSwap&) = delete;
			ScopedModelSwap& operator=(const ScopedModelSwap&) = delete;
			bool Applied() const { return applied_; }

		private:
			RE::TESModel*     model_{ nullptr };
			RE::BSFixedString previous_;
			bool              applied_{ false };
		};

		void RecomputeFastPathLocked();

		bool                       hooksInstalled_{ false };
		std::atomic<std::uint64_t> swapCount_{ 0 };
		std::atomic<std::uint64_t> load3DCalls_{ 0 };
		std::atomic<std::uint64_t> cloneCalls_{ 0 };
		std::uintptr_t             installedLoad3DThunk_{ 0 };
		// Lets the Load3D hook return without taking a lock while nothing is overridden.
		std::atomic<bool>          hasAnyOverride_{ false };
		std::atomic<bool>          rulesKnown_{ false };
		bool                       rulesBroken_{ false };  // there was a file, but not a readable one

		mutable std::shared_mutex                                mutex_;
		std::unordered_map<RE::FormID, std::string>              previewByRef_;
		std::unordered_map<RE::FormID, MeshOverrideRecord>       persistentByRef_;
		std::unordered_map<RE::FormID, MeshOverrideRecord>       persistentByBase_;
		std::unordered_map<RE::FormID, MeshOverrideRecord>       modByRef_, modByBase_;
		std::unordered_map<RE::FormID, std::string>              lastLoadErrors_;
	};
}
