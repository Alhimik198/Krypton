#include "BOS/BOSConfigParser.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

namespace Krypton::BOS
{
	BOSConfigParser* BOSConfigParser::GetSingleton()
	{
		static BOSConfigParser instance;
		return &instance;
	}

	std::string BOSConfigParser::StripWeightSuffix(std::string_view a_token)
	{
		std::string s = FormUtils::Trim(a_token);
		if (!s.empty() && s.back() == ')') {
			const auto open = s.rfind('(');
			if (open != std::string::npos) {
				const auto inner = s.substr(open + 1, s.size() - open - 2);
				const bool numeric = !inner.empty() && std::all_of(inner.begin(), inner.end(), [](unsigned char c) {
					return std::isdigit(c) != 0 || c == '.';
				});
				if (numeric) {
					s = FormUtils::Trim(s.substr(0, open));
				}
			}
		}
		return s;
	}

	void BOSConfigParser::LoadAll(const std::filesystem::path& a_dataDir)
	{
		std::unique_lock lock(mutex_);

		loadedInis_.clear();
		rules_.clear();
		refRules_.clear();
		formRules_.clear();
		transformRules_.clear();
		targetIndex_.clear();

		std::error_code ec;
		if (!std::filesystem::exists(a_dataDir, ec) || !std::filesystem::is_directory(a_dataDir, ec)) {
			logger::warn("[BOSConfigParser] Data directory not found: {}", FormUtils::PathToUtf8(a_dataDir));
			return;
		}

		std::vector<std::filesystem::path> iniPaths;
		try {
			std::filesystem::directory_iterator it(a_dataDir, std::filesystem::directory_options::skip_permission_denied, ec);
			for (std::filesystem::directory_iterator end; !ec && it != end; it.increment(ec)) {
				try {
					std::error_code entryEc;
					if (!it->is_regular_file(entryEc)) {
						continue;
					}
					const auto& p = it->path();
					if (FormUtils::EndsWithIgnoreCase(FormUtils::PathToUtf8(p.filename()), "_SWAP.ini")) {
						iniPaths.push_back(p);
					}
				} catch (const std::exception& e) {
					logger::warn("[BOSConfigParser] Skipped problematic directory entry: {}", e.what());
				}
			}
		} catch (const std::exception& e) {
			logger::error("[BOSConfigParser] LoadAll directory scan exception: {}", e.what());
		}

		// Krypton's own file is read where it is written: Data may still show an older copy (Core/DataPlace.h).
		const auto own = Runtime::GetBosFilePath();
		std::erase_if(iniPaths, [&](const auto& p) { return FormUtils::IEquals(FormUtils::PathToUtf8(p.filename()), FormUtils::PathToUtf8(own.filename())); });
		if (std::error_code ownEc; std::filesystem::exists(own, ownEc)) {
			iniPaths.push_back(own);
		}

		std::sort(iniPaths.begin(), iniPaths.end(), [](const auto& a, const auto& b) {
			return FormUtils::ToLower(FormUtils::PathToUtf8(a.filename())) <
			       FormUtils::ToLower(FormUtils::PathToUtf8(b.filename()));
		});

		for (const auto& path : iniPaths) {
			loadedInis_.push_back(FormUtils::PathToUtf8(path.filename()));
			ParseFile(path);
		}

		if (!ownAtStart_) {
			ownAtStart_.emplace();
			const auto ownName = FormUtils::PathToUtf8(own.filename());
			for (const auto& r : rules_) {
				if (r.sectionType != BOSRule::SectionType::Transforms && FormUtils::IEquals(r.sourceIni, ownName)) {
					ownAtStart_->insert(r.sourceFormID);
				}
			}
		}

		std::size_t refCount = 0;
		std::size_t formCount = 0;
		std::size_t condCount = 0;
		std::size_t transCount = 0;
		for (const auto& r : rules_) {
			switch (r.sectionType) {
			case BOSRule::SectionType::References:
				++refCount;
				break;
			case BOSRule::SectionType::Forms:
				++formCount;
				break;
			case BOSRule::SectionType::FormsConditional:
				++condCount;
				break;
			case BOSRule::SectionType::Transforms:
				++transCount;
				break;
			}
		}

		logger::info("[BOSConfigParser] Scanned {} *_SWAP.ini files -> {} total rules (References={}, Forms={}, Forms|Cond={}, Transforms={})",
			loadedInis_.size(), rules_.size(), refCount, formCount, condCount, transCount);
	}

	void BOSConfigParser::ParseFile(const std::filesystem::path& a_path)
	{
		const std::string fileName = FormUtils::PathToUtf8(a_path.filename());
		const std::string fullPathStr = FormUtils::PathToUtf8(a_path);
		try {
			std::ifstream ifs(a_path);
			if (!ifs.is_open()) {
				logger::warn("[BOSConfigParser] Could not open {}", fullPathStr);
				return;
			}

		BOSRule::SectionType     curType = BOSRule::SectionType::Forms;
		bool                     inValidSection = false;
		std::string              curRawSection;
		std::vector<std::string> curPosConds;
		std::vector<std::string> curNegConds;

		std::string line;
		int         lineNum = 0;
		while (std::getline(ifs, line)) {
			++lineNum;
			const std::string trimmed = FormUtils::Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#') {
				continue;
			}

			if (trimmed.front() == '[' && trimmed.back() == ']') {
				curRawSection = trimmed.substr(1, trimmed.size() - 2);
				curPosConds.clear();
				curNegConds.clear();

				std::string secName = curRawSection;
				std::string condPart;
				if (const auto pipe = curRawSection.find('|'); pipe != std::string::npos) {
					secName = FormUtils::Trim(curRawSection.substr(0, pipe));
					condPart = FormUtils::Trim(curRawSection.substr(pipe + 1));
				}

				if (FormUtils::IEquals(secName, "References")) {
					curType = BOSRule::SectionType::References;
					inValidSection = true;
				} else if (FormUtils::IEquals(secName, "Forms")) {
					if (!condPart.empty()) {
						curType = BOSRule::SectionType::FormsConditional;
						for (const auto& rawCond : FormUtils::Split(condPart, ",")) {
							std::string c = FormUtils::Trim(rawCond);
							if (c.empty()) {
								continue;
							}
							if (c.front() == '-') {
								c = FormUtils::Trim(c.substr(1));
								if (!c.empty()) {
									curNegConds.push_back(std::move(c));
								}
							} else {
								curPosConds.push_back(std::move(c));
							}
						}
					} else {
						curType = BOSRule::SectionType::Forms;
					}
					inValidSection = true;
				} else if (FormUtils::IEquals(secName, "Transforms") || FormUtils::IEquals(secName, "Properties")) {
					curType = BOSRule::SectionType::Transforms;
					if (!condPart.empty()) {
						for (const auto& rawCond : FormUtils::Split(condPart, ",")) {
							std::string c = FormUtils::Trim(rawCond);
							if (c.empty()) {
								continue;
							}
							if (c.front() == '-') {
								c = FormUtils::Trim(c.substr(1));
								if (!c.empty()) {
									curNegConds.push_back(std::move(c));
								}
							} else {
								curPosConds.push_back(std::move(c));
							}
						}
					}
					inValidSection = true;
				} else {
					inValidSection = false;
				}
				continue;
			}

			if (!inValidSection) {
				continue;
			}

			const auto pipePos = trimmed.find('|');
			if (pipePos == std::string::npos) {
				continue;
			}

			auto tokens = FormUtils::Split(trimmed, "|");
			if (tokens.size() < 2) {
				continue;
			}

			const std::string lhsSpec = FormUtils::Trim(tokens[0]);
			if (lhsSpec.empty()) {
				continue;
			}

			if (curType == BOSRule::SectionType::Transforms) {
				for (const auto& singleSrc : FormUtils::Split(lhsSpec, ",")) {
					const auto srcClean = FormUtils::Trim(singleSrc);
					if (srcClean.empty()) {
						continue;
					}
					const auto srcID = FormUtils::ResolveFormSpec(srcClean);
					if (srcID == 0) {
						continue;
					}
					BOSRule r;
					r.sectionType = BOSRule::SectionType::Transforms;
					r.sourceIni = fileName;
					r.fullPath = fullPathStr;
					r.lineNumber = lineNum;
					r.rawSection = curRawSection;
					r.rawLine = trimmed;
					r.posConditions = curPosConds;
					r.negConditions = curNegConds;
					r.sourceFormID = srcID;
					r.sourceSpec = srcClean;
					r.propertiesSpec = FormUtils::Trim(tokens[1]);
					r.chanceSpec = tokens.size() > 2 ? FormUtils::Trim(tokens[2]) : std::string{};

					const std::size_t idx = rules_.size();
					rules_.push_back(std::move(r));
					transformRules_[srcID].push_back(idx);
				}
				continue;
			}

			const std::string rhsSpec = FormUtils::Trim(tokens[1]);
			const std::string propsSpec = tokens.size() > 2 ? FormUtils::Trim(tokens[2]) : std::string{};
			const std::string chanceSpec = tokens.size() > 3 ? FormUtils::Trim(tokens[3]) : std::string{};

			std::vector<RE::FormID>  resolvedTargets;
			std::vector<std::string> rawTargets;
			for (const auto& tRaw : FormUtils::Split(rhsSpec, ",")) {
				const auto tClean = StripWeightSuffix(tRaw);
				if (tClean.empty()) {
					continue;
				}
				const auto tID = FormUtils::ResolveFormSpec(tClean);
				if (tID != 0) {
					resolvedTargets.push_back(tID);
					rawTargets.push_back(tClean);
				}
			}

			if (resolvedTargets.empty()) {
				continue;
			}
			// Base Object Swapper refuses "X|X" with nothing after it.
			const bool refusesSelf = rhsSpec.find(',') == std::string::npos && (propsSpec.empty() || FormUtils::IEquals(propsSpec, "NONE"));

			for (const auto& singleSrc : FormUtils::Split(lhsSpec, ",")) {
				const auto srcClean = FormUtils::Trim(singleSrc);
				if (srcClean.empty()) {
					continue;
				}
				const auto srcID = FormUtils::ResolveFormSpec(srcClean);
				if (srcID == 0 || (refusesSelf && srcID == resolvedTargets.front())) {
					continue;
				}

				BOSRule r;
				r.sectionType = curType;
				r.sourceIni = fileName;
				r.fullPath = fullPathStr;
				r.lineNumber = lineNum;
				r.rawSection = curRawSection;
				r.rawLine = trimmed;
				r.posConditions = curPosConds;
				r.negConditions = curNegConds;
				r.sourceFormID = srcID;
				r.sourceSpec = srcClean;
				r.targetFormIDs = resolvedTargets;
				r.targetSpecs = rawTargets;
				r.propertiesSpec = propsSpec;
				r.chanceSpec = chanceSpec;

				const std::size_t idx = rules_.size();
				rules_.push_back(std::move(r));

				if (curType == BOSRule::SectionType::References) {
					refRules_[srcID].push_back(idx);
				} else {
					formRules_[srcID].push_back(idx);
				}
				for (const auto tID : resolvedTargets) {
					targetIndex_[tID].push_back(idx);
				}
			}
		}
		} catch (const std::exception& e) {
			logger::error("[BOSConfigParser] Exception parsing {}: {}", fileName, e.what());
		} catch (...) {
			logger::error("[BOSConfigParser] Unknown exception parsing {}", fileName);
		}
	}

	std::vector<BOSRule> BOSConfigParser::GetReferenceRules(RE::FormID a_refFormID) const
	{
		std::shared_lock lock(mutex_);
		std::vector<BOSRule> out;
		if (const auto it = refRules_.find(a_refFormID); it != refRules_.end()) {
			out.reserve(it->second.size());
			for (const auto idx : it->second) {
				out.push_back(rules_[idx]);
			}
		}
		return out;
	}

	bool BOSConfigParser::HadOwnAtStart(RE::FormID a_formID) const
	{
		std::shared_lock lock(mutex_);
		return ownAtStart_ && ownAtStart_->contains(a_formID);
	}

	std::vector<BOSRule> BOSConfigParser::GetFormRules(RE::FormID a_baseFormID) const
	{
		std::shared_lock lock(mutex_);
		std::vector<BOSRule> out;
		if (const auto it = formRules_.find(a_baseFormID); it != formRules_.end()) {
			out.reserve(it->second.size());
			for (const auto idx : it->second) {
				out.push_back(rules_[idx]);
			}
		}
		return out;
	}

	std::vector<BOSRule> BOSConfigParser::GetTransformRules(RE::FormID a_formID) const
	{
		std::shared_lock lock(mutex_);
		std::vector<BOSRule> out;
		if (const auto it = transformRules_.find(a_formID); it != transformRules_.end()) {
			out.reserve(it->second.size());
			for (const auto idx : it->second) {
				out.push_back(rules_[idx]);
			}
		}
		return out;
	}

	std::vector<BOSRule> BOSConfigParser::GetRulesTargeting(RE::FormID a_targetFormID) const
	{
		std::shared_lock lock(mutex_);
		std::vector<BOSRule> out;
		if (const auto it = targetIndex_.find(a_targetFormID); it != targetIndex_.end()) {
			out.reserve(it->second.size());
			for (const auto idx : it->second) {
				out.push_back(rules_[idx]);
			}
		}
		return out;
	}

	std::size_t BOSConfigParser::GetIniCount() const
	{
		std::shared_lock lock(mutex_);
		return loadedInis_.size();
	}

	std::size_t BOSConfigParser::GetRuleCount() const
	{
		std::shared_lock lock(mutex_);
		return rules_.size();
	}

	std::vector<std::string> BOSConfigParser::GetLoadedIniNames() const
	{
		std::shared_lock lock(mutex_);
		return loadedInis_;
	}
}
