#include "Building/PlacementStore.h"
#include "History/EditHistory.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

// Data side of the placement store: the JSON file, the co-save record, add / remove / move with
// undo. Creating and syncing references lives in PlacementSpawner.cpp.

namespace Krypton::Building
{
	namespace
	{
		constexpr std::uint32_t kRecordType = 'PLAC';
		constexpr std::uint32_t kRecordVersion = 1;
		constexpr std::size_t   kRecentMax = 9;

		std::string NewId()
		{
			static std::atomic<std::uint32_t> counter{ 0 };
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			return std::format("p{:x}{:03x}", static_cast<std::uint64_t>(ms), counter.fetch_add(1) & 0xFFF);
		}

		nlohmann::json Vec(const RE::NiPoint3& a_v) { return nlohmann::json::array({ a_v.x, a_v.y, a_v.z }); }

		RE::NiPoint3 ReadVec(const nlohmann::json& a_j, const char* a_key)
		{
			RE::NiPoint3 v{};
			if (const auto it = a_j.find(a_key); it != a_j.end() && it->is_array() && it->size() == 3) {
				v = { (*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>() };
			}
			return v;
		}
	}

	PlacementStore* PlacementStore::GetSingleton()
	{
		static PlacementStore instance;
		return &instance;
	}

	std::filesystem::path PlacementStore::FilePath()
	{
		return Runtime::GetKryptonDataDir() / "Placements.json";
	}

	void PlacementStore::ResolveLocked(Placement& a_p) const
	{
		a_p.baseID = FormUtils::ResolveFormSpec(a_p.baseSpec);
		a_p.worldID = a_p.worldSpec.empty() ? 0 : FormUtils::ResolveFormSpec(a_p.worldSpec);
		a_p.cellID = a_p.cellSpec.empty() ? 0 : FormUtils::ResolveFormSpec(a_p.cellSpec);
	}

	void PlacementStore::Load()
	{
		std::vector<Placement> items;
		std::vector<std::string> recent;
		bool                     failed = false;
		const auto               path = FilePath();
		if (std::error_code ec; std::filesystem::exists(path, ec)) {
			try {
				std::ifstream in(path, std::ios::binary);
				const auto    j = nlohmann::json::parse(in);
				for (const auto& o : j.value("objects", nlohmann::json::array())) {
					Placement p;
					p.id = o.value("id", std::string{});
					p.baseSpec = o.value("base", std::string{});
					p.worldSpec = o.value("world", std::string{});
					p.cellSpec = o.value("cell", std::string{});
					p.pos = ReadVec(o, "pos");
					p.rotDeg = ReadVec(o, "rot");
					p.scale = o.value("scale", 1.0f);
					p.label = o.value("label", std::string{});
					if (p.id.empty() || p.baseSpec.empty() || (p.worldSpec.empty() == p.cellSpec.empty())) {
						logger::warn("[Placements] Skipped an entry without id, base or location: {}", o.dump());
						continue;
					}
					items.push_back(std::move(p));
				}
				for (const auto& r : j.value("recent", nlohmann::json::array())) {
					if (r.is_string()) {
						recent.push_back(r.get<std::string>());
					}
				}
			} catch (const std::exception& e) {
				logger::error("[Placements] Could not read {}: {}", FormUtils::PathToUtf8(path), e.what());
				failed = true;
			}
		}

		std::size_t unresolved = 0;
		std::scoped_lock lk(mutex_);
		loadFailed_ = failed;
		for (auto& p : items) {
			ResolveLocked(p);
			unresolved += (p.baseID == 0 || (p.worldID == 0 && p.cellID == 0)) ? 1 : 0;
		}
		items_ = std::move(items);
		recent_.clear();
		for (const auto& s : recent) {
			if (const auto id = FormUtils::ResolveFormSpec(s); id != 0) {
				recent_.push_back(id);
			}
		}
		logger::info("[Placements] Loaded {} placed object(s) ({} with a missing plugin).", items_.size(), unresolved);
	}

	void PlacementStore::SaveFile() const
	{
		nlohmann::json j;
		j["version"] = 1;
		auto& objs = j["objects"] = nlohmann::json::array();
		auto& recent = j["recent"] = nlohmann::json::array();
		{
			std::scoped_lock lk(mutex_);
			for (const auto& p : items_) {
				nlohmann::json o{ { "id", p.id }, { "base", p.baseSpec }, { "pos", Vec(p.pos) }, { "rot", Vec(p.rotDeg) }, { "scale", p.scale } };
				if (p.IsInterior()) {
					o["cell"] = p.cellSpec;
				} else {
					o["world"] = p.worldSpec;
				}
				if (!p.label.empty()) {
					o["label"] = p.label;
				}
				objs.push_back(std::move(o));
			}
			for (const auto id : recent_) {
				if (const auto spec = FormUtils::FormatBosFormSpec(RE::TESForm::LookupByID(id)); !spec.empty()) {
					recent.push_back(spec);
				}
			}
		}
		const auto path = FilePath();
		try {
			std::filesystem::create_directories(path.parent_path());
			auto tmp = path;
			tmp += ".tmp";
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				out << j.dump(1, '\t');
			}
			std::filesystem::rename(tmp, path);
		} catch (const std::exception& e) {
			logger::error("[Placements] Could not write {}: {}", FormUtils::PathToUtf8(path), e.what());
		}
	}

	// ---- co-save ----

	void PlacementStore::OnSave(SKSE::SerializationInterface* a_intfc)
	{
		std::vector<std::pair<std::string, RE::FormID>> rows;
		{
			std::scoped_lock lk(mutex_);
			rows.assign(refOf_.begin(), refOf_.end());
		}
		if (!a_intfc->OpenRecord(kRecordType, kRecordVersion)) {
			return;
		}
		const auto count = static_cast<std::uint32_t>(rows.size());
		a_intfc->WriteRecordData(count);
		for (const auto& [id, ref] : rows) {
			const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(id.size(), 0xFFFF));
			a_intfc->WriteRecordData(len);
			a_intfc->WriteRecordData(id.data(), len);
			a_intfc->WriteRecordData(ref);
		}
	}

	void PlacementStore::OnLoad(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::uint32_t)
	{
		if (a_version != kRecordVersion) {
			return;
		}
		std::uint32_t count = 0;
		a_intfc->ReadRecordData(count);
		std::unordered_map<std::string, RE::FormID> map;
		for (std::uint32_t i = 0; i < count; ++i) {
			std::uint16_t len = 0;
			a_intfc->ReadRecordData(len);
			std::string id(len, '\0');
			a_intfc->ReadRecordData(id.data(), len);
			RE::FormID ref = 0;
			a_intfc->ReadRecordData(ref);
			RE::FormID resolved = 0;
			if (a_intfc->ResolveFormID(ref, resolved) && resolved != 0) {
				map[id] = resolved;
			}
		}
		std::scoped_lock lk(mutex_);
		refOf_ = std::move(map);
		logger::info("[Placements] Co-save: {} placed reference(s) known.", refOf_.size());
	}

	void PlacementStore::OnRevert()
	{
		std::scoped_lock lk(mutex_);
		refOf_.clear();
		suspended_.store(false);
	}

	// ---- queries ----

	std::optional<std::string> PlacementStore::FindByRef(RE::FormID a_refID) const
	{
		if (a_refID == 0) {
			return std::nullopt;
		}
		std::scoped_lock lk(mutex_);
		for (const auto& [id, ref] : refOf_) {
			if (ref == a_refID) {
				return id;
			}
		}
		return std::nullopt;
	}

	std::optional<Placement> PlacementStore::Get(const std::string& a_id) const
	{
		std::scoped_lock lk(mutex_);
		for (const auto& p : items_) {
			if (p.id == a_id) {
				return p;
			}
		}
		return std::nullopt;
	}

	std::vector<PlacedRow> PlacementStore::Rows() const
	{
		std::scoped_lock       lk(mutex_);
		std::vector<PlacedRow> out;
		out.reserve(items_.size());
		for (const auto& p : items_) {
			const auto it = refOf_.find(p.id);
			out.push_back({ p, it != refOf_.end() ? it->second : 0 });
		}
		return out;
	}

	std::size_t PlacementStore::Count() const
	{
		std::scoped_lock lk(mutex_);
		return items_.size();
	}

	std::vector<RE::FormID> PlacementStore::Recent() const
	{
		std::scoped_lock lk(mutex_);
		return recent_;
	}

	void PlacementStore::PushRecent(RE::FormID a_base)
	{
		std::scoped_lock lk(mutex_);
		std::erase(recent_, a_base);
		recent_.insert(recent_.begin(), a_base);
		if (recent_.size() > kRecentMax) {
			recent_.resize(kRecentMax);
		}
	}

	// ---- edits ----

	std::string PlacementStore::Add(Placement a_p, bool a_recordUndo)
	{
		if (a_p.id.empty()) {
			a_p.id = NewId();
		}
		{
			std::scoped_lock lk(mutex_);
			ResolveLocked(a_p);
			std::erase_if(items_, [&](const Placement& p) { return p.id == a_p.id; });
			items_.push_back(a_p);
		}
		PushRecent(a_p.baseID);
		suspended_.store(false);
		SaveFile();
		if (auto* cell = FindLoadedCell(a_p); cell) {
			SyncOne(a_p, cell);
		}
		if (a_recordUndo) {
			History::EditStep step;
			step.label = std::format("Placed object: {}", a_p.label);
			step.undo = [id = a_p.id, label = a_p.label]() {
				GetSingleton()->Remove(id, false);
				return std::format("Removed placed object: {}", label);
			};
			step.redo = [p = a_p]() {
				GetSingleton()->Add(p, false);
				return std::format("Placed object: {}", p.label);
			};
			History::EditHistory::GetSingleton()->Push(std::move(step));
		}
		logger::info("[Placements] Placed {} '{}' at ({:.0f}, {:.0f}, {:.0f}).", a_p.id, a_p.label, a_p.pos.x, a_p.pos.y, a_p.pos.z);
		return a_p.id;
	}

	bool PlacementStore::Remove(const std::string& a_id, bool a_recordUndo)
	{
		std::optional<Placement> removed;
		RE::FormID               ref = 0;
		{
			std::scoped_lock lk(mutex_);
			for (auto it = items_.begin(); it != items_.end(); ++it) {
				if (it->id == a_id) {
					removed = *it;
					items_.erase(it);
					break;
				}
			}
			if (const auto it = refOf_.find(a_id); it != refOf_.end()) {
				ref = it->second;
				refOf_.erase(it);
			}
		}
		if (!removed) {
			return false;
		}
		DestroyRef(ref);
		SaveFile();
		if (a_recordUndo) {
			History::EditStep step;
			step.label = std::format("Removed placed object: {}", removed->label);
			step.undo = [p = *removed]() {
				GetSingleton()->Add(p, false);
				return std::format("Placed object: {}", p.label);
			};
			step.redo = [id = removed->id, label = removed->label]() {
				GetSingleton()->Remove(id, false);
				return std::format("Removed placed object: {}", label);
			};
			History::EditHistory::GetSingleton()->Push(std::move(step));
		}
		return true;
	}

	bool PlacementStore::SetTransform(const std::string& a_id, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotDeg, float a_scale,
		bool a_recordUndo)
	{
		std::optional<Placement> before;
		Placement                after;
		{
			std::scoped_lock lk(mutex_);
			for (auto& p : items_) {
				if (p.id == a_id) {
					before = p;
					p.pos = a_pos;
					p.rotDeg = a_rotDeg;
					p.scale = a_scale;
					after = p;
					break;
				}
			}
		}
		if (!before) {
			return false;
		}
		SaveFile();
		if (auto* cell = FindLoadedCell(after); cell) {
			SyncOne(after, cell);
		}
		if (a_recordUndo) {
			History::EditStep step;
			step.label = std::format("Moved placed object: {}", after.label);
			step.undo = [b = *before]() {
				GetSingleton()->SetTransform(b.id, b.pos, b.rotDeg, b.scale, false);
				return std::format("Moved placed object: {}", b.label);
			};
			step.redo = [a = after]() {
				GetSingleton()->SetTransform(a.id, a.pos, a.rotDeg, a.scale, false);
				return std::format("Moved placed object: {}", a.label);
			};
			History::EditHistory::GetSingleton()->Push(std::move(step));
		}
		return true;
	}
}
