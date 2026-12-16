#pragma once

#include "UI/Localization.h"

// Shared result types of the diagnostics (object file check, cell check). Every finding is one
// Issue, whatever produced it, so the UI, the export and new checks all handle a single shape.

namespace Krypton::Diagnostics
{
	enum class Severity : std::uint8_t
	{
		Info,
		Warning,
		Critical
	};

	struct Issue
	{
		Severity    severity{ Severity::Warning };
		const char* category{ "" };  // English, TrN() marked; translate with Tr() when shown
		RE::FormID  ref{ 0 };        // reference the issue is about; 0 = about the cell (refName holds its name)
		std::string refName;
		std::string plugin;          // plugin of the reference
		std::string path;            // asset path or part name, when there is one
		std::string detail;          // already translated
	};

	// English, TrN() marked.
	const char* SeverityName(Severity a_severity);
}
