#include "Runtime/ObjectTransformManager.h"

namespace Krypton::Runtime
{
	TransformSnapshot ObjectTransformManager::Capture(const RE::TESObjectREFR* a_ref)
	{
		TransformSnapshot snap;
		if (!a_ref) {
			return snap;
		}
		snap.pos = a_ref->GetPosition();
		snap.rot = a_ref->GetAngle();
		snap.refScale = a_ref->GetReferenceRuntimeData().refScale;
		snap.wasDisabled = a_ref->IsDisabled();
		snap.formFlags = a_ref->formFlags;
		return snap;
	}

	void ObjectTransformManager::Restore(RE::TESObjectREFR* a_ref, const TransformSnapshot& a_snap)
	{
		if (!a_ref) {
			return;
		}

		using SetPosFn = void(RE::TESObjectREFR*, const RE::NiPoint3&);
		using SetAngFn = void(RE::TESObjectREFR*, const RE::NiPoint3&);
		static REL::Relocation<SetPosFn> setPos{ RELOCATION_ID(19363, 19790) };
		static REL::Relocation<SetAngFn> setAng{ RELOCATION_ID(19359, 19786) };

		setPos(a_ref, a_snap.pos);
		setAng(a_ref, a_snap.rot);
		a_ref->GetReferenceRuntimeData().refScale = a_snap.refScale;
		a_ref->Update3DPosition(true);
	}
}
