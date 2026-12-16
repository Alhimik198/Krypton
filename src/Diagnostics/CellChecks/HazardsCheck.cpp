#include "Diagnostics/CellChecks.h"
#include "Utils/FormUtils.h"

namespace Krypton::Diagnostics::CellChecks
{
	using UI::Tr;
	using UI::TrF;
	using UI::TrN;

	namespace
	{
		constexpr float kStackedDistance = 4.0f;  // same base object closer than this: a duplicate

		void DeletedLinks(const CellScan& a_scan, CellReport& a_report, std::size_t& a_added)
		{
			auto add = [&](const ScannedRef& a_ref, const char* a_link, RE::FormID a_dead) {
				if (a_added++ < kMaxIssuesPerCheck) {
					a_report.issues.push_back(MakeIssue(a_ref, Severity::Warning, TrN("Deleted link"), {},
						TrF("Its {} points to a deleted reference {}.", a_link, FormUtils::FormatHexFormID(a_dead))));
				}
			};
			for (const auto& r : a_scan.refs) {
				if (const auto* ep = r.ref->extraList.GetByType<RE::ExtraEnableStateParent>(); ep) {
					if (const auto parent = ep->parent.get(); parent && parent->IsDeleted()) {
						add(r, Tr("enable parent"), parent->GetFormID());
					}
				}
				if (const auto* links = r.ref->extraList.GetByType<RE::ExtraLinkedRef>(); links) {
					for (const auto& l : links->linkedRefs) {
						if (l.refr && l.refr->IsDeleted()) {
							add(r, Tr("linked ref"), l.refr->GetFormID());
						}
					}
				}
			}
		}

		void StackedDuplicates(const CellScan& a_scan, CellReport& a_report, std::size_t& a_added)
		{
			std::unordered_map<RE::FormID, std::vector<const ScannedRef*>> byBase;
			for (const auto& r : a_scan.refs) {
				if (r.active && r.base && !r.ref->As<RE::Actor>()) {
					byBase[r.base->GetFormID()].push_back(&r);
				}
			}
			for (const auto& [base, list] : byBase) {
				for (std::size_t a = 0; a < list.size(); ++a) {
					for (std::size_t b = a + 1; b < list.size(); ++b) {
						if (list[a]->pos.GetDistance(list[b]->pos) >= kStackedDistance) {
							continue;
						}
						if (a_added++ >= kMaxIssuesPerCheck) {
							return;
						}
						a_report.issues.push_back(MakeIssue(*list[b], Severity::Warning, TrN("Duplicate"), {},
							TrF("Sits inside an identical copy {} of the same object ({} and {}).", FormUtils::FormatHexFormID(list[a]->id),
								list[a]->plugin, list[b]->plugin)));
					}
				}
			}
		}
	}

	void Hazards(const CellScan& a_scan, CellReport& a_report)
	{
		std::size_t added = 0;
		DeletedLinks(a_scan, a_report, added);
		StackedDuplicates(a_scan, a_report, added);
	}
}
