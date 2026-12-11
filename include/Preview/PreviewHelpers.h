#pragma once

// Private helpers shared by PreviewSession.cpp and PreviewEffects.cpp.

#include "BOS/BOSRuleResolver.h"
#include "Runtime/EffectCommon.h"

namespace Krypton::Preview
{
	// Fills key / formID / displayName of an effect rule for its scope from the inspected object.
	template <typename RuleT>
	void PopulateRuleKeyForScope(RuleT& a_rec, const BOS::InspectionReport& a_report)
	{
		switch (a_rec.scope) {
		case Runtime::EffectScope::Reference:
			a_rec.key = Runtime::NormalizeSpecKey(a_report.refBosSpec);
			a_rec.formID = a_report.refFormID;
			a_rec.displayName = a_report.objectDisplayName;
			break;
		case Runtime::EffectScope::BaseForm:
			a_rec.key = Runtime::NormalizeSpecKey(a_report.currentBaseSpec);
			a_rec.formID = a_report.currentBaseID;
			a_rec.displayName = a_report.currentBaseEditorID.empty() ? a_report.currentBaseSpec : a_report.currentBaseEditorID;
			break;
		case Runtime::EffectScope::ModelPath:
			a_rec.key = Runtime::NormalizeModelKey(a_report.currentModelPath);
			a_rec.formID = 0;
			a_rec.displayName = a_report.currentModelPath;
			break;
		}
	}

	// An empty, enabled rule for "this object" (what a tab shows before anything is added).
	template <typename RuleT>
	RuleT MakeDefaultRuleForReport(const BOS::InspectionReport& a_report)
	{
		RuleT rec;
		rec.scope = Runtime::EffectScope::Reference;
		rec.enabled = true;
		PopulateRuleKeyForScope(rec, a_report);
		return rec;
	}
}
