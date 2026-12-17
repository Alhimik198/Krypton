#include "Building/EslWriter.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <zlib.h>

// Skyrim plugin format, the parts needed here:
//   record: type[4] dataSize u32, flags u32, formID u32, vc u32, version u16, unknown u16; then data
//   group:  "GRUP" size u32 (with header), label[4], groupType i32, vc u32, unknown u32
//   field:  type[4] size u16, data (an XXXX field before it carries a size above 0xFFFF)
// A form id's top byte indexes the file's master list; past its end it means the file itself.

namespace Krypton::Building::Esl
{
	namespace
	{
		using Bytes = std::vector<std::uint8_t>;

		constexpr std::uint32_t kCompressed = 0x00040000;
		constexpr std::uint32_t kLocalized = 0x00000080;
		constexpr std::uint16_t kFormVersion = 44;

		constexpr std::uint32_t Tag(const char (&a_s)[5])
		{
			return static_cast<std::uint32_t>(a_s[0]) | (static_cast<std::uint32_t>(a_s[1]) << 8) | (static_cast<std::uint32_t>(a_s[2]) << 16) |
			       (static_cast<std::uint32_t>(a_s[3]) << 24);
		}

		template <class T>
		T Get(const std::uint8_t* a_p)
		{
			T v;
			std::memcpy(&v, a_p, sizeof(T));
			return v;
		}

		template <class T>
		void Put(Bytes& a_b, T a_v)
		{
			const auto* p = reinterpret_cast<const std::uint8_t*>(&a_v);
			a_b.insert(a_b.end(), p, p + sizeof(T));
		}

		template <class T>
		void PutAt(Bytes& a_b, std::size_t a_at, T a_v)
		{
			std::memcpy(a_b.data() + a_at, &a_v, sizeof(T));
		}

		std::string Lower(std::string_view a_s) { return FormUtils::ToLower(a_s); }

		struct Header
		{
			std::uint32_t type{ 0 };
			std::uint32_t size{ 0 };   // record: data size; group: whole size
			std::uint32_t flagsOrLabel{ 0 };
			std::uint32_t formIDOrType{ 0 };
			bool          IsGroup() const { return type == Tag("GRUP"); }
		};

		// ---- source plugins ----

		class PluginFile
		{
		public:
			~PluginFile()
			{
				if (f_) {
					std::fclose(f_);
				}
			}

			bool Open(const std::filesystem::path& a_path, std::string a_name, std::string& a_err)
			{
				name_ = std::move(a_name);
				if (_wfopen_s(&f_, a_path.c_str(), L"rb") != 0 || !f_) {
					a_err = UI::TrF("Could not open {}.", name_);
					return false;
				}
				std::setvbuf(f_, nullptr, _IOFBF, 1 << 16);
				_fseeki64(f_, 0, SEEK_END);
				size_ = static_cast<std::uint64_t>(_ftelli64(f_));
				Header h;
				if (!ReadHeader(0, h) || h.type != Tag("TES4")) {
					a_err = UI::TrF("{} is not a plugin file.", name_);
					return false;
				}
				localized_ = (h.flagsOrLabel & kLocalized) != 0;
				Bytes data(h.size);
				if (!ReadAt(24, data.data(), data.size())) {
					a_err = UI::TrF("Could not read {}.", name_);
					return false;
				}
				ForEachField(data, [&](std::uint32_t a_type, const std::uint8_t* a_p, std::size_t a_n) {
					if (a_type == Tag("MAST") && a_n > 0) {
						masters_.emplace_back(reinterpret_cast<const char*>(a_p), strnlen(reinterpret_cast<const char*>(a_p), a_n));
					}
				});
				firstGroup_ = 24ull + h.size;
				return true;
			}

			const std::string&              Name() const { return name_; }
			const std::vector<std::string>& Masters() const { return masters_; }
			bool                            Localized() const { return localized_; }

			// The plugin a form id of this file points to.
			std::string FileOf(std::uint32_t a_fileFormID) const
			{
				const auto idx = a_fileFormID >> 24;
				return idx < masters_.size() ? masters_[idx] : name_;
			}

			std::optional<std::uint32_t> ToFileID(const FormKey& a_key) const
			{
				const auto want = Lower(a_key.file);
				for (std::size_t i = 0; i < masters_.size(); ++i) {
					if (Lower(masters_[i]) == want) {
						return static_cast<std::uint32_t>(i << 24) | a_key.local;
					}
				}
				if (Lower(name_) == want) {
					return static_cast<std::uint32_t>(masters_.size() << 24) | a_key.local;
				}
				return std::nullopt;
			}

			// The CELL record (interior: under the CELL top group; exterior: inside the world's group).
			std::optional<Bytes> FindCell(std::uint32_t a_cellID, bool a_interior, std::uint32_t a_worldID)
			{
				return FindTop(a_interior ? Tag("CELL") : Tag("WRLD"), [&](const Header& a_g) {
					switch (a_g.formIDOrType) {
					case 1: return !a_interior && a_g.flagsOrLabel == a_worldID;
					case 2:
					case 3: return a_interior;
					case 4:
					case 5: return !a_interior;
					default: return false;
					}
				}, Tag("CELL"), a_cellID);
			}

			std::optional<Bytes> FindWorld(std::uint32_t a_worldID)
			{
				return FindTop(Tag("WRLD"), [](const Header&) { return false; }, Tag("WRLD"), a_worldID);
			}

		private:
			bool ReadAt(std::uint64_t a_at, void* a_dst, std::size_t a_n)
			{
				return a_at + a_n <= size_ && _fseeki64(f_, static_cast<long long>(a_at), SEEK_SET) == 0 && std::fread(a_dst, 1, a_n, f_) == a_n;
			}

			bool ReadHeader(std::uint64_t a_at, Header& a_h)
			{
				std::uint8_t b[24];
				if (!ReadAt(a_at, b, sizeof(b))) {
					return false;
				}
				a_h = { Get<std::uint32_t>(b), Get<std::uint32_t>(b + 4), Get<std::uint32_t>(b + 8), Get<std::uint32_t>(b + 12) };
				return true;
			}

			template <class Descend>
			std::optional<Bytes> FindTop(std::uint32_t a_topLabel, const Descend& a_descend, std::uint32_t a_recType, std::uint32_t a_formID)
			{
				std::uint64_t at = firstGroup_;
				Header        h;
				while (at < size_ && ReadHeader(at, h)) {
					if (!h.IsGroup() || h.size < 24) {
						return std::nullopt;  // top level holds groups only
					}
					if (h.flagsOrLabel == a_topLabel) {
						return Scan(at + 24, at + h.size, a_descend, a_recType, a_formID);
					}
					at += h.size;
				}
				return std::nullopt;
			}

			template <class Descend>
			std::optional<Bytes> Scan(std::uint64_t a_begin, std::uint64_t a_end, const Descend& a_descend, std::uint32_t a_recType,
				std::uint32_t a_formID)
			{
				std::uint64_t at = a_begin;
				Header        h;
				while (at + 24 <= a_end && ReadHeader(at, h)) {
					if (h.IsGroup()) {
						if (h.size < 24) {
							return std::nullopt;
						}
						if (a_descend(h)) {
							if (auto found = Scan(at + 24, at + h.size, a_descend, a_recType, a_formID); found) {
								return found;
							}
						}
						at += h.size;
						continue;
					}
					const std::uint64_t total = 24ull + h.size;
					if (h.type == a_recType && h.formIDOrType == a_formID) {
						Bytes rec(static_cast<std::size_t>(total));
						if (!ReadAt(at, rec.data(), rec.size())) {
							return std::nullopt;
						}
						return rec;
					}
					at += total;
				}
				return std::nullopt;
			}

		public:
			template <class Fn>
			static void ForEachField(const Bytes& a_data, const Fn& a_fn)
			{
				std::size_t   at = 0;
				std::uint32_t bigSize = 0;
				while (at + 6 <= a_data.size()) {
					const auto  type = Get<std::uint32_t>(a_data.data() + at);
					std::size_t n = Get<std::uint16_t>(a_data.data() + at + 4);
					at += 6;
					if (bigSize != 0) {
						n = bigSize;
						bigSize = 0;
					}
					if (at + n > a_data.size()) {
						return;
					}
					if (type == Tag("XXXX") && n == 4) {
						bigSize = Get<std::uint32_t>(a_data.data() + at);
					} else {
						a_fn(type, a_data.data() + at, n);
					}
					at += n;
				}
			}

		private:
			std::FILE*               f_{ nullptr };
			std::uint64_t            size_{ 0 };
			std::uint64_t            firstGroup_{ 0 };
			std::string              name_;
			std::vector<std::string> masters_;
			bool                     localized_{ false };
		};

		// ---- the new plugin ----

		void PutField(Bytes& a_b, std::uint32_t a_type, const std::uint8_t* a_p, std::size_t a_n)
		{
			if (a_n > 0xFFFF) {
				Put(a_b, Tag("XXXX"));
				Put<std::uint16_t>(a_b, 4);
				Put(a_b, static_cast<std::uint32_t>(a_n));
				Put(a_b, a_type);
				Put<std::uint16_t>(a_b, 0);
			} else {
				Put(a_b, a_type);
				Put(a_b, static_cast<std::uint16_t>(a_n));
			}
			a_b.insert(a_b.end(), a_p, a_p + a_n);
		}

		void PutString(Bytes& a_b, std::uint32_t a_type, std::string_view a_s)
		{
			Bytes z(a_s.begin(), a_s.end());
			z.push_back(0);
			PutField(a_b, a_type, z.data(), z.size());
		}

		void PutRecord(Bytes& a_out, std::uint32_t a_type, std::uint32_t a_flags, std::uint32_t a_formID, const Bytes& a_data,
			std::uint16_t a_version = kFormVersion)
		{
			Put(a_out, a_type);
			Put(a_out, static_cast<std::uint32_t>(a_data.size()));
			Put(a_out, a_flags);
			Put(a_out, a_formID);
			Put<std::uint32_t>(a_out, 0);
			Put(a_out, a_version);
			Put<std::uint16_t>(a_out, 0);
			a_out.insert(a_out.end(), a_data.begin(), a_data.end());
		}

		class GroupScope
		{
		public:
			GroupScope(Bytes& a_b, std::uint32_t a_label, std::int32_t a_type, std::size_t& a_count) :
				b_(a_b), at_(a_b.size())
			{
				Put(b_, Tag("GRUP"));
				Put<std::uint32_t>(b_, 0);
				Put(b_, a_label);
				Put(b_, a_type);
				Put<std::uint32_t>(b_, 0);
				Put<std::uint32_t>(b_, 0);
				++a_count;
			}
			~GroupScope() { PutAt(b_, at_ + 4, static_cast<std::uint32_t>(b_.size() - at_)); }

		private:
			Bytes&      b_;
			std::size_t at_;
		};

		// Which fields of a copied CELL / WRLD hold form ids.
		enum class IdField
		{
			None,
			First,       // one form id at the start
			All,         // an array of form ids
			LargeRefs    // WRLD RNAM: grid (4), count (4), then {ref id, grid} x count
		};

		IdField FieldKind(std::uint32_t a_rec, std::uint32_t a_field)
		{
			if (a_rec == Tag("CELL")) {
				for (const auto t : { Tag("LTMP"), Tag("XLCN"), Tag("XCWT"), Tag("XOWN"), Tag("XILL"), Tag("XCCM"), Tag("XCAS"), Tag("XEZN"),
						 Tag("XCMO"), Tag("XCIM") }) {
					if (a_field == t) {
						return IdField::First;
					}
				}
				return a_field == Tag("XCLR") ? IdField::All : IdField::None;
			}
			for (const auto t : { Tag("LTMP"), Tag("XEZN"), Tag("XLCN"), Tag("WNAM"), Tag("CNAM"), Tag("NAM2"), Tag("NAM3"), Tag("ZNAM") }) {
				if (a_field == t) {
					return IdField::First;
				}
			}
			return a_field == Tag("RNAM") ? IdField::LargeRefs : IdField::None;
		}

		// Plugin name -> its index in the new master list.
		using MapFn = std::function<std::uint32_t(const std::string& a_file, std::uint32_t a_local)>;

		// Copies a record from a_src with its form ids rewritten by a_map; decompresses it and, for a
		// localized source, puts a_name in FULL (the source only holds a string-table id there).
		std::optional<Bytes> CopyRecord(const Bytes& a_rec, const PluginFile& a_src, const MapFn& a_map, const std::string& a_name, std::string& a_err)
		{
			if (a_rec.size() < 24) {
				return std::nullopt;
			}
			const auto type = Get<std::uint32_t>(a_rec.data());
			auto       flags = Get<std::uint32_t>(a_rec.data() + 8);
			const auto formID = Get<std::uint32_t>(a_rec.data() + 12);
			const auto version = Get<std::uint16_t>(a_rec.data() + 20);
			Bytes      data(a_rec.begin() + 24, a_rec.end());
			if (flags & kCompressed) {
				if (data.size() < 4) {
					return std::nullopt;
				}
				uLongf raw = Get<std::uint32_t>(data.data());
				Bytes  out(raw);
				if (uncompress(out.data(), &raw, data.data() + 4, static_cast<uLong>(data.size() - 4)) != Z_OK) {
					a_err = UI::TrF("A compressed record in {} could not be read.", a_src.Name());
					return std::nullopt;
				}
				out.resize(raw);
				data = std::move(out);
				flags &= ~kCompressed;
			}
			const auto remap = [&](std::uint32_t a_id) {
				return a_id == 0 ? 0u : a_map(a_src.FileOf(a_id), a_id & 0x00FFFFFF);
			};
			Bytes body;
			bool  hadName = false;
			PluginFile::ForEachField(data, [&](std::uint32_t a_field, const std::uint8_t* a_p, std::size_t a_n) {
				if (a_field == Tag("FULL") && a_src.Localized()) {
					if (!a_name.empty()) {
						PutString(body, a_field, a_name);
					}
					hadName = true;
					return;
				}
				Bytes field(a_p, a_p + a_n);
				switch (FieldKind(type, a_field)) {
				case IdField::First:
					if (a_n >= 4) {
						PutAt(field, 0, remap(Get<std::uint32_t>(a_p)));
					}
					break;
				case IdField::All:
					for (std::size_t i = 0; i + 4 <= a_n; i += 4) {
						PutAt(field, i, remap(Get<std::uint32_t>(a_p + i)));
					}
					break;
				case IdField::LargeRefs:
					for (std::size_t i = 8; i + 8 <= a_n; i += 8) {
						PutAt(field, i, remap(Get<std::uint32_t>(a_p + i)));
					}
					break;
				default:
					break;
				}
				PutField(body, a_field, field.data(), field.size());
			});
			(void)hadName;
			Bytes out;
			PutRecord(out, type, flags, remap(formID), body, version);
			return out;
		}

		std::int32_t BlockOf(std::int32_t a_cell, int a_shift) { return a_cell >> a_shift; }  // floor for negatives

		std::uint32_t GridLabel(std::int32_t a_x, std::int32_t a_y)
		{
			return static_cast<std::uint32_t>(static_cast<std::uint16_t>(a_y)) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(a_x)) << 16);
		}
	}

	std::string Write(const Job& a_job)
	{
		std::string err;

		// Open every source plugin once.
		std::map<std::string, std::unique_ptr<PluginFile>> files;
		const auto open = [&](const std::string& a_name) -> PluginFile* {
			auto& slot = files[Lower(a_name)];
			if (!slot) {
				slot = std::make_unique<PluginFile>();
				if (!slot->Open(a_job.dataDir / a_name, a_name, err)) {
					return nullptr;
				}
			}
			return slot.get();
		};

		// Raw source records.
		struct Copied
		{
			const PluginFile* src{ nullptr };
			Bytes             rec;
		};
		std::vector<Copied> cellRecs(a_job.cells.size());
		std::vector<Copied> worldRecs(a_job.worlds.size());
		for (std::size_t i = 0; i < a_job.worlds.size(); ++i) {
			const auto& w = a_job.worlds[i];
			auto*       src = open(w.source);
			if (!src) {
				return err;
			}
			const auto id = src->ToFileID(w.world);
			auto       rec = id ? src->FindWorld(*id) : std::nullopt;
			if (!rec) {
				return UI::TrF("The worldspace {:X}~{} was not found in {}.", w.world.local, w.world.file, w.source);
			}
			worldRecs[i] = { src, std::move(*rec) };
		}
		for (std::size_t i = 0; i < a_job.cells.size(); ++i) {
			const auto& c = a_job.cells[i];
			auto*       src = open(c.source);
			if (!src) {
				return err;
			}
			const auto id = src->ToFileID(c.cell);
			const auto world = c.interior ? std::optional<std::uint32_t>{ 0 } : src->ToFileID(c.world);
			auto       rec = (id && world) ? src->FindCell(*id, c.interior, *world) : std::nullopt;
			if (!rec) {
				return UI::TrF("The cell {:X}~{} was not found in {}.", c.cell.local, c.cell.file, c.source);
			}
			cellRecs[i] = { src, std::move(*rec) };
		}

		// Masters: every plugin a written form id points to, in load order.
		const auto               self = Lower(a_job.fileName);
		std::vector<std::string> masters;
		{
			std::set<std::string> seen;
			std::vector<std::string> names;
			const auto            note = [&](const std::string& a_file, std::uint32_t) {
                if (const auto l = Lower(a_file); l != self && seen.insert(l).second) {
                    names.push_back(a_file);
                }
                return 0u;
			};
			std::string ignored;
			for (std::size_t i = 0; i < a_job.worlds.size(); ++i) {
				CopyRecord(worldRecs[i].rec, *worldRecs[i].src, note, a_job.worlds[i].name, ignored);
			}
			for (std::size_t i = 0; i < a_job.cells.size(); ++i) {
				CopyRecord(cellRecs[i].rec, *cellRecs[i].src, note, a_job.cells[i].name, ignored);
				for (const auto& r : a_job.cells[i].refs) {
					note(r.base.file, 0);
				}
			}
			const auto order = [&](const std::string& a_name) {
				const auto l = Lower(a_name);
				for (std::size_t i = 0; i < a_job.loadOrder.size(); ++i) {
					if (Lower(a_job.loadOrder[i]) == l) {
						return i;
					}
				}
				return a_job.loadOrder.size();
			};
			std::ranges::stable_sort(names, {}, order);
			masters = std::move(names);
		}
		if (masters.size() > 254) {
			return UI::TrN("Too many master plugins.");
		}
		const auto selfIndex = static_cast<std::uint32_t>(masters.size());
		const MapFn map = [&](const std::string& a_file, std::uint32_t a_local) {
			const auto l = Lower(a_file);
			for (std::size_t i = 0; i < masters.size(); ++i) {
				if (Lower(masters[i]) == l) {
					return static_cast<std::uint32_t>(i << 24) | a_local;
				}
			}
			return (selfIndex << 24) | a_local;
		};

		// Body: CELL top group (interiors), then WRLD (exteriors).
		Bytes       body;
		std::size_t records = 0;
		std::size_t groups = 0;
		const auto  writeCell = [&](std::size_t a_i) -> bool {
            const auto& c = a_job.cells[a_i];
            auto        rec = CopyRecord(cellRecs[a_i].rec, *cellRecs[a_i].src, map, c.name, err);
            if (!rec) {
                return false;
            }
            body.insert(body.end(), rec->begin(), rec->end());
            ++records;
            const auto cellID = map(c.cell.file, c.cell.local);
            GroupScope children(body, cellID, 6, groups);
            GroupScope temporary(body, cellID, 9, groups);
            for (const auto& r : c.refs) {
                Bytes data;
                Put(data, map(r.base.file, r.base.local));
                Bytes d;
                PutField(d, Tag("NAME"), data.data(), data.size());
                if (std::abs(r.scale - 1.0f) > 1e-4f) {
                    PutField(d, Tag("XSCL"), reinterpret_cast<const std::uint8_t*>(&r.scale), 4);
                }
                const float pose[6]{ r.pos.x, r.pos.y, r.pos.z, r.rotRad.x, r.rotRad.y, r.rotRad.z };
                PutField(d, Tag("DATA"), reinterpret_cast<const std::uint8_t*>(pose), sizeof(pose));
                PutRecord(body, Tag("REFR"), 0, (selfIndex << 24) | r.id, d);
                ++records;
            }
            return true;
		};

		std::vector<std::size_t> interiors, exteriors;
		for (std::size_t i = 0; i < a_job.cells.size(); ++i) {
			(a_job.cells[i].interior ? interiors : exteriors).push_back(i);
		}
		if (!interiors.empty()) {
			// Interior cells are filed by the last digits of their object id.
			std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::size_t>> blocks;
			for (const auto i : interiors) {
				const auto local = a_job.cells[i].cell.local;
				blocks[{ local % 10, (local / 10) % 10 }].push_back(i);
			}
			GroupScope top(body, Tag("CELL"), 0, groups);
			std::optional<GroupScope> block;
			std::uint32_t             blockNo = ~0u;
			for (const auto& [key, list] : blocks) {
				if (key.first != blockNo) {
					block.reset();
					block.emplace(body, key.first, 2, groups);
					blockNo = key.first;
				}
				GroupScope sub(body, key.second, 3, groups);
				for (const auto i : list) {
					if (!writeCell(i)) {
						return err;
					}
				}
			}
		}
		if (!a_job.worlds.empty()) {
			GroupScope top(body, Tag("WRLD"), 0, groups);
			for (std::size_t w = 0; w < a_job.worlds.size(); ++w) {
				const auto& world = a_job.worlds[w];
				auto        rec = CopyRecord(worldRecs[w].rec, *worldRecs[w].src, map, world.name, err);
				if (!rec) {
					return err;
				}
				body.insert(body.end(), rec->begin(), rec->end());
				++records;
				GroupScope children(body, map(world.world.file, world.world.local), 1, groups);
				// Exterior cells: blocks of 32 x 32 cells, sub-blocks of 8 x 8.
				std::map<std::tuple<std::int32_t, std::int32_t, std::int32_t, std::int32_t>, std::vector<std::size_t>> blocks;
				for (const auto i : exteriors) {
					const auto& c = a_job.cells[i];
					if (Lower(c.world.file) == Lower(world.world.file) && c.world.local == world.world.local) {
						blocks[{ BlockOf(c.x, 5), BlockOf(c.y, 5), BlockOf(c.x, 3), BlockOf(c.y, 3) }].push_back(i);
					}
				}
				std::optional<GroupScope>                  block;
				std::optional<std::pair<int, int>>         blockKey;
				for (const auto& [key, list] : blocks) {
					const auto [bx, by, sx, sy] = key;
					if (!blockKey || *blockKey != std::pair<int, int>{ bx, by }) {
						block.reset();
						block.emplace(body, GridLabel(bx, by), 4, groups);
						blockKey = std::pair<int, int>{ bx, by };
					}
					GroupScope sub(body, GridLabel(sx, sy), 5, groups);
					for (const auto i : list) {
						if (!writeCell(i)) {
							return err;
						}
					}
				}
			}
		}

		// Header.
		Bytes hdr;
		{
			Bytes hedr;
			Put(hedr, 1.7f);
			Put(hedr, static_cast<std::uint32_t>(records + groups));
			Put(hedr, a_job.nextID);
			PutField(hdr, Tag("HEDR"), hedr.data(), hedr.size());
			PutString(hdr, Tag("CNAM"), "Krypton");
			PutString(hdr, Tag("SNAM"), "Objects placed in the game with Krypton.");
			for (const auto& m : masters) {
				PutString(hdr, Tag("MAST"), m);
				const std::uint64_t zero = 0;
				PutField(hdr, Tag("DATA"), reinterpret_cast<const std::uint8_t*>(&zero), 8);
			}
		}
		Bytes file;
		PutRecord(file, Tag("TES4"), 0x1 | 0x200, 0, hdr);  // master + light
		file.insert(file.end(), body.begin(), body.end());

		try {
			std::filesystem::create_directories(a_job.outPath.parent_path());
			auto tmp = a_job.outPath;
			tmp += ".tmp";
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
				if (!out) {
					return UI::TrN("Could not write the plugin file.");
				}
			}
			std::filesystem::rename(tmp, a_job.outPath);
		} catch (const std::exception& e) {
			logger::error("[ESL] Could not write {}: {}", FormUtils::PathToUtf8(a_job.outPath), e.what());
			return UI::TrN("Could not write the plugin file. See Krypton.log.");
		}
		logger::info("[ESL] Wrote {}: {} reference(s) in {} cell(s), {} master(s), {} bytes.", FormUtils::PathToUtf8(a_job.outPath),
			[&] {
				std::size_t n = 0;
				for (const auto& c : a_job.cells) {
					n += c.refs.size();
				}
				return n;
			}(),
			a_job.cells.size(), masters.size(), file.size());
		return {};
	}
}
