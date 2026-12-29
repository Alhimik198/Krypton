#pragma once

#include "Runtime/EffectCommon.h"

namespace Krypton::Runtime
{
	struct TransformRule
	{
		std::string refSpec;
		RE::FormID  refFormID{ 0 };
		std::string displayName;
		bool        hasTransform{ false };
		float       posX{ 0.0f };
		float       posY{ 0.0f };
		float       posZ{ 0.0f };
		float       rotX{ 0.0f };  // Degrees
		float       rotY{ 0.0f };  // Degrees
		float       rotZ{ 0.0f };  // Degrees
		float       scale{ 1.0f };
		bool        staticLock{ false };
		bool        disableCollision{ false };
		bool        hasOriginal{ false };
		float       origPosX{ 0.0f };
		float       origPosY{ 0.0f };
		float       origPosZ{ 0.0f };
		float       origRotX{ 0.0f };
		float       origRotY{ 0.0f };
		float       origRotZ{ 0.0f };
		float       origScale{ 1.0f };
		bool        enabled{ true };

		bool HasAnyEffect() const { return hasTransform || staticLock || disableCollision; }
	};

	// Persistent per-reference transform (Position / Rotation / Scale), Havok static freeze, and collision toggle.
	class TransformOverrideEngine
	{
	public:
		static TransformOverrideEngine* GetSingleton();

		void                     Initialize();
		bool                     HasAnyRule() const { return hasAny_.load(std::memory_order_relaxed); }
		std::vector<RE::FormID>  GetCollisionDisabledRefIDs() const;

		static TransformRule CaptureFromRef(const RE::TESObjectREFR* a_ref);

		bool ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const;
		void ApplyPreLoad3D(RE::TESObjectREFR* a_ref);
		bool ApplyToRef(RE::TESObjectREFR* a_ref, bool a_isLiveDrag = false);
		bool ApplyToHandle(RE::ObjectRefHandle a_handle, bool a_isLiveDrag = false);

		static bool SnapToGround(RE::TESObjectREFR* a_ref, TransformRule& a_inOutRule);

		void RefreshAllLoaded();

		// A frozen object, or one without collision, whose physics body the game had not made yet when the rule was
		// applied: looked at again each frame until the rule holds. Main thread.
		bool HasHolds() const { return hasHolds_.load(std::memory_order_relaxed); }  // any thread
		void TickHolds();
		void ClearRuntimeState();

		void                         SetPreviewRule(RE::FormID a_refID, const TransformRule& a_rule);
		void                         ClearPreviewRule(RE::FormID a_refID);
		void                         ClearAllPreviews();
		std::optional<TransformRule> GetPreviewRule(RE::FormID a_refID) const;

		bool SaveRecord(const TransformRule& a_rule, std::string& a_outMessage);
		bool RemoveRecord(std::string_view a_refSpec, std::string& a_outMessage);
		// The position is in a loaded plugin now: the rule goes, the object stays where it is. Before a game is loaded.
		// A rule that also freezes the object or its collision stays, a plugin cannot carry that.
		bool HandOver(std::string_view a_refSpec);
		// Positions that projects living in their mod give (the plugin has them too, but a save that has moved the
		// reference wins over the plugin). Not listed and not written anywhere; a saved rule goes first.
		void SetModRules(std::vector<TransformRule> a_rules);

		// Preview or saved rule; those of mods are left out, for the panel the object simply stands there.
		std::optional<TransformRule> FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const;
		std::optional<TransformRule> FindPersistentRecord(std::string_view a_refSpec) const;
		std::vector<TransformRule>   GetAllRecords() const;
		std::size_t                  GetPersistentCount() const;

		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();

	private:
		TransformOverrideEngine() = default;

		struct BodyOrigState
		{
			std::uint32_t           nodeIndex{ 0 };
			RE::COL_LAYER           origLayer{ RE::COL_LAYER::kUnidentified };
			RE::hkpMotion::MotionType origMotion{ RE::hkpMotion::MotionType::kInvalid };
		};

		struct OrigPhysicsSnapshot
		{
			std::uintptr_t             rootPtr{ 0 };
			std::vector<BodyOrigState> bodies;
			bool                       hasDynamicBody{ false };
			bool                       hasAnyBody{ false };
			float                      loadedRefScale{ 1.0f };
		};

		struct VirginTransform
		{
			bool  valid{ false };
			float posX{ 0.0f };
			float posY{ 0.0f };
			float posZ{ 0.0f };
			float rotX{ 0.0f };
			float rotY{ 0.0f };
			float rotZ{ 0.0f };
			float scale{ 1.0f };
		};

		OrigPhysicsSnapshot EnsurePhysicsSnapshot(
			RE::TESObjectREFR*                  a_ref,
			RE::NiAVObject*                     a_root,
			const std::vector<RE::NiAVObject*>& a_nodes);

		void ApplyMotionState(
			RE::TESObjectREFR*                  a_ref,
			const std::vector<RE::NiAVObject*>& a_nodes,
			const OrigPhysicsSnapshot&          a_snap,
			bool                                a_wantFrozen);

		void ApplyCollisionState(
			RE::TESObjectREFR*                  a_ref,
			RE::NiAVObject*                     a_root,
			const std::vector<RE::NiAVObject*>& a_nodes,
			const OrigPhysicsSnapshot&          a_snap,
			bool                                a_wantNonCollidable,
			bool                                a_ruleDisablesCollision);

		void                         RecomputeFastPathLocked();
		std::optional<TransformRule> ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref, bool a_withMods = true) const;

		struct Hold
		{
			std::chrono::steady_clock::time_point until;           // given up
			std::chrono::steady_clock::time_point since{};         // the rule holds since then
			int                                   corrections{ 0 };
		};
		void StartHold(RE::FormID a_refID);

		mutable std::shared_mutex                             mutex_;
		std::unordered_map<RE::FormID, Hold>                  holds_;
		std::atomic<bool>                                     hasHolds_{ false };
		std::atomic<bool>                                     hasAny_{ false };
		std::unordered_map<RE::FormID, TransformRule>         previewByRef_;
		std::unordered_map<std::string, TransformRule>        byRefKey_;
		std::unordered_map<std::string, TransformRule>        modByRefKey_;
		std::unordered_map<RE::FormID, VirginTransform>       virginTransformByRef_;
		std::unordered_map<RE::FormID, OrigPhysicsSnapshot>   origPhysicsByRef_;
		std::unordered_map<RE::FormID, std::uintptr_t>        motionFrozenRootByRef_;
		std::unordered_map<RE::FormID, std::uintptr_t>        colDisabledRootByRef_;
		std::unordered_set<RE::FormID>                        appliedRefs_;
		std::unordered_set<RE::FormID>                        collisionDisabledRefs_;
		std::unordered_set<RE::FormID>                        dragSuppressedColRefs_;
		std::unordered_set<RE::FormID>                        inCommitRefs_;
	};
}
