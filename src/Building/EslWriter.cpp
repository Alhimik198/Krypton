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
		constexpr std::uint32_t kLight = 0x00000200;
		constexpr std::string_view kAuthor = "Krypton";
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

		// Records that stand in a cell: objects, actors, hazards, projectiles.
		constexpr std::uint32_t kPlaced = 0;  // "any of them" where a record type is asked for

		bool IsPlaced(std::uint32_t a_type)
		{
			for (const auto t : { Tag("REFR"), Tag("ACHR"), Tag("PHZD"), Tag("PGRE"), Tag("PMIS"), Tag("PARW"), Tag("PBAR"), Tag("PBEA"), Tag("PCON"),
					 Tag("PFLA") }) {
				if (a_type == t) {
					return true;
				}
			}
			return false;
		}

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
					} else if (a_type == Tag("CNAM")) {
						author_.assign(reinterpret_cast<const char*>(a_p), strnlen(reinterpret_cast<const char*>(a_p), a_n));
					}
				});
				firstGroup_ = 24ull + h.size;
				return true;
			}

			const std::string&              Name() const { return name_; }
			const std::vector<std::string>& Masters() const { return masters_; }
			const std::string&              Author() const { return author_; }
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

			// A placed object (REFR, ACHR, PHZD ...) inside its cell's children; a_persistent gets whether it sits in the persistent group.
			// Exterior: a_x / a_y pick the grid blocks to look in (not used for the persistent cell).
			std::optional<Bytes> FindRef(std::uint32_t a_refID, std::uint32_t a_cellID, bool a_interior, std::uint32_t a_worldID, bool a_persistentCell,
				std::int32_t a_x, std::int32_t a_y, bool& a_persistent)
			{
				const auto grid = [](std::int32_t a_cx, std::int32_t a_cy, int a_shift) {
					return static_cast<std::uint32_t>(static_cast<std::uint16_t>(a_cy >> a_shift)) |
					       (static_cast<std::uint32_t>(static_cast<std::uint16_t>(a_cx >> a_shift)) << 16);
				};
				foundIn_ = 0;
				foundCell_ = 0;
				auto rec = FindTop(a_interior ? Tag("CELL") : Tag("WRLD"), [&](const Header& a_g) {
					switch (a_g.formIDOrType) {
					case 1: return !a_interior && a_g.flagsOrLabel == a_worldID;
					case 2:
					case 3: return a_interior;
					case 4: return !a_interior && !a_persistentCell && a_g.flagsOrLabel == grid(a_x, a_y, 5);
					case 5: return !a_interior && !a_persistentCell && a_g.flagsOrLabel == grid(a_x, a_y, 3);
					case 6:
					case 8:
					case 9:
					case 10: return a_g.flagsOrLabel == a_cellID;
					default: return false;
					}
				}, kPlaced, a_refID);
				if (!rec && !a_interior) {
					// Not where the game has it now (another cell or block in this plugin): look through
					// the whole worldspace.
					foundIn_ = 0;
					rec = FindTop(Tag("WRLD"), [&](const Header& a_g) {
						return a_g.formIDOrType != 1 || a_g.flagsOrLabel == a_worldID;
					}, kPlaced, a_refID);
					logger::info("[ESL] {:08X} in {}: not under cell {:08X} ({}, {}){}; search of the whole world {}.", a_refID, name_, a_cellID,
						a_x, a_y, a_persistentCell ? " (persistent)" : "", rec ? "found it" : "did not find it either");
				}
				a_persistent = foundIn_ == 8;
				return rec;
			}

			// File id of the cell the last FindRef() found its reference in.
			std::uint32_t FoundCell() const { return foundCell_; }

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
								if (foundIn_ == 0) {
									foundIn_ = static_cast<std::int32_t>(h.formIDOrType);  // the innermost group
									foundCell_ = h.flagsOrLabel;
								}
								return found;
							}
						}
						at += h.size;
						continue;
					}
					const std::uint64_t total = 24ull + h.size;
					if ((a_recType == kPlaced ? IsPlaced(h.type) : h.type == a_recType) && h.formIDOrType == a_formID) {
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
			std::string              author_;
			std::vector<std::string> masters_;
			bool                     localized_{ false };
			std::uint32_t            foundCell_{ 0 };  // its label: the cell's id for a reference
			std::int32_t             foundIn_{ 0 };  // type of the group the last found record sat in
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
			First,      // one form id at the start
			All,        // an array of form ids
			Second,     // one form id after 4 bytes (REFR XLOC key)
			Topic,      // REFR PDTO: type (4), then a form id when the type is 0
			Scripts     // VMAD: object properties hold form ids
		};

		IdField FieldKind(std::uint32_t a_rec, std::uint32_t a_field)
		{
			if (IsPlaced(a_rec)) {
				if (a_rec == Tag("ACHR") && (a_field == Tag("XMRC") || a_field == Tag("TNAM"))) {
					return IdField::First;  // merchant container, patrol topic (TNAM is no form id on a map marker)
				}
				for (const auto t : { Tag("NAME"), Tag("XLRM"), Tag("LNAM"), Tag("INAM"), Tag("XEMI"), Tag("XTEL"), Tag("XTNM"), Tag("XMBR"),
						 Tag("XCZR"), Tag("XCZC"), Tag("XSPC"), Tag("XAPR"), Tag("XLIB"), Tag("XLCN"), Tag("XEZN"), Tag("XNDP"), Tag("XLRL"),
						 Tag("XESP"), Tag("XOWN"), Tag("XPWR"), Tag("XATR"), Tag("XHOR"), Tag("XLTW") }) {
					if (a_field == t) {
						return IdField::First;
					}
				}
				for (const auto t : { Tag("XPOD"), Tag("XORD"), Tag("XLRT"), Tag("XLKR") }) {
					if (a_field == t) {
						return IdField::All;
					}
				}
				if (a_field == Tag("XLOC")) {
					return IdField::Second;
				}
				if (a_field == Tag("PDTO")) {
					return IdField::Topic;
				}
				return a_field == Tag("VMAD") ? IdField::Scripts : IdField::None;
			}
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
			return IdField::None;
		}

		// Plugin name -> its index in the new master list.
		using MapFn = std::function<std::uint32_t(const std::string& a_file, std::uint32_t a_local)>;

		// Rewrites the form ids of a reference's script properties (VMAD, no fragments on references).
		// False when the layout is not understood (the record is then not written).
		bool RemapScripts(Bytes& a_v, const std::function<std::uint32_t(std::uint32_t)>& a_remap)
		{
			std::size_t at = 0;
			const auto  need = [&](std::size_t a_n) { return at + a_n <= a_v.size(); };
			const auto  u16 = [&]() { const auto v = Get<std::uint16_t>(a_v.data() + at); at += 2; return v; };
			const auto  u32 = [&]() { const auto v = Get<std::uint32_t>(a_v.data() + at); at += 4; return v; };
			const auto  skipStr = [&]() {
				if (!need(2)) {
					return false;
				}
				const auto n = u16();
				if (!need(n)) {
					return false;
				}
				at += n;
				return true;
			};
			if (!need(6)) {
				return false;
			}
			const auto version = static_cast<std::int16_t>(u16());
			const auto objFormat = static_cast<std::int16_t>(u16());
			const auto object = [&]() {
				if (!need(8)) {
					return false;
				}
				const std::size_t idAt = at + (objFormat == 1 ? 0 : 4);
				PutAt(a_v, idAt, a_remap(Get<std::uint32_t>(a_v.data() + idAt)));
				at += 8;
				return true;
			};
			const auto scripts = u16();
			for (std::uint16_t s = 0; s < scripts; ++s) {
				if (!skipStr()) {
					return false;
				}
				if (version >= 4) {
					if (!need(1)) {
						return false;
					}
					++at;
				}
				if (!need(2)) {
					return false;
				}
				const auto props = u16();
				for (std::uint16_t p = 0; p < props; ++p) {
					if (!skipStr() || !need(version >= 4 ? 2 : 1)) {
						return false;
					}
					const auto type = a_v[at];
					at += version >= 4 ? 2 : 1;
					const auto count = [&]() -> std::optional<std::uint32_t> {
						if (!need(4)) {
							return std::nullopt;
						}
						return u32();
					};
					bool ok = true;
					switch (type) {
					case 1: ok = object(); break;
					case 2: ok = skipStr(); break;
					case 3:
					case 4: ok = need(4); at += 4; break;
					case 5: ok = need(1); at += 1; break;
					case 11:
						if (const auto n = count(); n) {
							for (std::uint32_t i = 0; ok && i < *n; ++i) {
								ok = object();
							}
						} else {
							ok = false;
						}
						break;
					case 12:
						if (const auto n = count(); n) {
							for (std::uint32_t i = 0; ok && i < *n; ++i) {
								ok = skipStr();
							}
						} else {
							ok = false;
						}
						break;
					case 13:
					case 14:
					case 15:
						if (const auto n = count(); n) {
							const std::size_t sz = static_cast<std::size_t>(*n) * (type == 15 ? 1 : 4);
							ok = need(sz);
							at += sz;
						} else {
							ok = false;
						}
						break;
					default: ok = false; break;
					}
					if (!ok) {
						return false;
					}
				}
			}
			return true;
		}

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
			bool  failed = false;
			PluginFile::ForEachField(data, [&](std::uint32_t a_field, const std::uint8_t* a_p, std::size_t a_n) {
				// Belong to the source file only: positions and sizes of its cells inside that file, its large references.
				if (type == Tag("WRLD") && (a_field == Tag("OFST") || a_field == Tag("CLSZ") || a_field == Tag("RNAM"))) {
					return;
				}
				if (a_field == Tag("FULL") && a_src.Localized()) {
					if (!a_name.empty()) {
						PutString(body, a_field, a_name);
					}
					hadName = true;
					return;
				}
				Bytes field(a_p, a_p + a_n);
				switch (FieldKind(type, a_field)) {
				case IdField::Second:
					if (a_n >= 8) {
						PutAt(field, 4, remap(Get<std::uint32_t>(a_p + 4)));
					}
					break;
				case IdField::Topic:
					if (a_n >= 8 && Get<std::uint32_t>(a_p) == 0) {
						PutAt(field, 4, remap(Get<std::uint32_t>(a_p + 4)));
					}
					break;
				case IdField::Scripts:
					if (!RemapScripts(field, remap)) {
						a_err = UI::TrF("The scripts of a reference in {} could not be read.", a_src.Name());
						failed = true;
					}
					break;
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
				default:
					break;
				}
				PutField(body, a_field, field.data(), field.size());
			});
			(void)hadName;
			if (failed) {
				return std::nullopt;
			}
			Bytes out;
			PutRecord(out, type, flags, remap(formID), body, version);
			return out;
		}

		// Grid position of an exterior CELL record.
		std::optional<std::pair<std::int32_t, std::int32_t>> GridOf(const Bytes& a_rec, const PluginFile& a_src)
		{
			std::string                                          ignored;
			std::optional<std::pair<std::int32_t, std::int32_t>> out;
			const auto rec = CopyRecord(a_rec, a_src, [](const std::string&, std::uint32_t a_id) { return a_id; }, "", ignored);  // decompressed
			if (rec) {
				PluginFile::ForEachField(Bytes(rec->begin() + 24, rec->end()), [&](std::uint32_t a_type, const std::uint8_t* a_p, std::size_t a_n) {
					if (a_type == Tag("XCLC") && a_n >= 8) {
						out = { Get<std::int32_t>(a_p), Get<std::int32_t>(a_p + 4) };
					}
				});
			}
			return out;
		}

		std::int32_t BlockOf(std::int32_t a_cell, int a_shift) { return a_cell >> a_shift; }  // floor for negatives

		std::uint32_t GridLabel(std::int32_t a_x, std::int32_t a_y)
		{
			return static_cast<std::uint32_t>(static_cast<std::uint16_t>(a_y)) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(a_x)) << 16);
		}

		constexpr float kCellSize = 4096.0f;
		constexpr float kSunkZ = -30000.0f;  // where deleted objects go, as with a deletion through BOS

		// A copied reference with its pose replaced (unless kept). A deleted one is initially disabled, sunk far
		// below the world and freed from its enable parent, which would otherwise switch it back on.
		Bytes PatchRef(const Bytes& a_rec, const RefEntry& a_r)
		{
			const auto type = Get<std::uint32_t>(a_rec.data());
			auto       flags = Get<std::uint32_t>(a_rec.data() + 8);
			const auto formID = Get<std::uint32_t>(a_rec.data() + 12);
			const auto version = Get<std::uint16_t>(a_rec.data() + 20);
			const Bytes data(a_rec.begin() + 24, a_rec.end());
			Bytes       body;
			bool        wroteData = false;
			const auto  putPose = [&]() {
                if (std::abs(a_r.scale - 1.0f) > 1e-4f) {
                    PutField(body, Tag("XSCL"), reinterpret_cast<const std::uint8_t*>(&a_r.scale), 4);
                }
                const float pose[6]{ a_r.pos.x, a_r.pos.y, a_r.pos.z, a_r.rotRad.x, a_r.rotRad.y, a_r.rotRad.z };
                PutField(body, Tag("DATA"), reinterpret_cast<const std::uint8_t*>(pose), sizeof(pose));
                wroteData = true;
			};
			PluginFile::ForEachField(data, [&](std::uint32_t a_field, const std::uint8_t* a_p, std::size_t a_n) {
				if (a_r.disable && a_field == Tag("XESP")) {
					return;
				}
				if (a_r.disable && a_field == Tag("DATA") && a_n >= 24) {
					Bytes pose(a_p, a_p + a_n);
					std::memcpy(pose.data() + 8, &kSunkZ, 4);
					PutField(body, a_field, pose.data(), pose.size());
					return;
				}
				if (!a_r.keepPose && a_field == Tag("XSCL")) {
					return;
				}
				if (!a_r.keepPose && a_field == Tag("DATA")) {
					putPose();
					return;
				}
				PutField(body, a_field, a_p, a_n);
			});
			if (!a_r.keepPose && !wroteData) {
				putPose();
			}
			if (a_r.disable) {
				flags |= 0x800;  // initially disabled
			}
			Bytes out;
			PutRecord(out, type, flags, formID, body, version);
			return out;
		}
	}

	bool WrittenByKrypton(const std::filesystem::path& a_path)
	{
		PluginFile  file;
		std::string ignored;
		return file.Open(a_path, a_path.filename().string(), ignored) && file.Author() == kAuthor;
	}

	std::vector<std::string> LoadedAfter(const std::vector<std::string>& a_loadOrder, const std::string& a_plugin,
		const std::vector<std::string>& a_needed)
	{
		std::set<std::string> needed;
		for (const auto& n : a_needed) {
			needed.insert(Lower(n));
		}
		std::vector<std::string> out;
		const auto               self = Lower(a_plugin);
		bool                     passed = false;
		for (const auto& n : a_loadOrder) {
			const auto l = Lower(n);
			if (l == self) {
				passed = true;
			} else if (passed && needed.contains(l)) {
				out.push_back(n);
			}
		}
		return out;
	}

	std::string Write(const Job& a_input, Report* a_report)
	{
		Job         a_job = a_input;  // references may change cells below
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

		// Records of the references that are changed, from the plugin that wins each.
		struct RefCopy
		{
			const PluginFile* src{ nullptr };
			Bytes             rec;
			bool              persistent{ false };
		};
		std::map<std::string, RefCopy> found;
		const auto                     refKey = [](const RefEntry& a_r) { return std::format("{:X}~{}", a_r.ref.local, Lower(a_r.ref.file)); };
		const auto                     sameKey = [](const FormKey& a_l, const FormKey& a_r) { return a_l.local == a_r.local && Lower(a_l.file) == Lower(a_r.file); };
		for (std::size_t i = 0, count = a_job.cells.size(); i < count; ++i) {
			for (std::size_t j = 0; j < a_job.cells[i].refs.size();) {
				const CellEntry c = a_job.cells[i];
				const RefEntry  r = c.refs[j];
				if (!r.isEdit) {
					++j;
					continue;
				}
				auto* src = open(r.source);
				if (!src) {
					return err;
				}
				const auto refID = src->ToFileID(r.ref);
				const auto cellID = src->ToFileID(c.cell);
				const auto world = c.interior ? std::optional<std::uint32_t>{ 0 } : src->ToFileID(c.world);
				bool       persistent = false;
				auto       rec = (refID && world) ? src->FindRef(*refID, cellID.value_or(0), c.interior, *world, c.persistentCell, c.x, c.y, persistent) :
				                                    std::nullopt;
				if (!rec) {
					logger::error("[ESL] {:X}~{} not found in {} (file ids: ref {}, cell {}, world {}; cell {:X}~{} at ({}, {}){}).", r.ref.local,
						r.ref.file, r.source, refID ? std::format("{:08X}", *refID) : "-", cellID ? std::format("{:08X}", *cellID) : "-",
						world ? std::format("{:08X}", *world) : "-", c.cell.local, c.cell.file, c.x, c.y, c.persistentCell ? ", persistent cell" : "");
					return UI::TrF("The reference {:X}~{} was not found in {}.", r.ref.local, r.ref.file, r.source);
				}
				logger::info("[ESL] Copying {:X}~{} from {} ({} bytes, {} group){}.", r.ref.local, r.ref.file, r.source, rec->size(),
					persistent ? "persistent" : "temporary", r.disable ? ", initially disabled" : (r.keepPose ? ", pose kept" : ", new pose"));
				found[refKey(r)] = { src, std::move(*rec), persistent };

				// The game calls references persistent that it only made so while playing: outdoors the file
				// decides between the worldspace's persistent cell and a grid cell.
				// A deleted one stays in the cell its record is in, wherever the game has moved it since.
				const bool elsewhere = r.disable && !persistent && cellID != src->FoundCell();
				if (c.interior || (persistent == c.persistentCell && !elsewhere) || src->FoundCell() == 0) {
					++j;
					continue;
				}
				const FormKey home{ src->FileOf(src->FoundCell()), src->FoundCell() & 0x00FFFFFF };
				auto          to = std::ranges::find_if(a_job.cells, [&](const CellEntry& a_c) { return !a_c.interior && sameKey(a_c.cell, home); });
				if (to == a_job.cells.end()) {
					CellEntry n;
					auto      info = !persistent && a_job.describeCell ? a_job.describeCell(home) : std::nullopt;
					if (info) {
						n = std::move(*info);
						n.fallbacks.push_back(r.source);
					} else {
						n.source = r.source;
						if (!persistent) {
							const auto raw = src->FindCell(src->FoundCell(), false, *world);
							const auto xy = raw ? GridOf(*raw, *src) : std::nullopt;
							if (!xy) {
								++j;  // no idea where it is in the grid: leave it where the game says
								continue;
							}
							std::tie(n.x, n.y) = *xy;
						}
					}
					n.cell = home;
					n.interior = false;
					n.world = c.world;
					n.persistentCell = persistent;
					n.refs.clear();
					a_job.cells.push_back(std::move(n));
					to = std::prev(a_job.cells.end());
				}
				logger::info("[ESL] {:X}~{} belongs to cell {:X}~{} ({}): written there.", r.ref.local, r.ref.file, home.local, home.file,
					to->persistentCell ? "persistent cell" : std::format("at {}, {}", to->x, to->y));
				to->refs.push_back(r);
				a_job.cells[i].refs.erase(a_job.cells[i].refs.begin() + static_cast<std::ptrdiff_t>(j));
			}
		}
		// An object moved across a cell border outdoors goes to the cell it now stands in: the game loads and
		// draws it with the cell its record is in. Persistent ones stay in the worldspace's persistent cell.
		for (std::size_t i = 0, count = a_job.cells.size(); i < count; ++i) {
			if (a_job.cells[i].interior || a_job.cells[i].persistentCell) {
				continue;
			}
			for (std::size_t j = 0; j < a_job.cells[i].refs.size();) {
				const RefEntry r = a_job.cells[i].refs[j];
				const FormKey  world = a_job.cells[i].world;
				const auto     x = static_cast<std::int32_t>(std::floor(r.pos.x / kCellSize));
				const auto     y = static_cast<std::int32_t>(std::floor(r.pos.y / kCellSize));
				if (!r.isEdit || r.keepPose || r.disable || (x == a_job.cells[i].x && y == a_job.cells[i].y)) {
					++j;
					continue;
				}
				auto to = std::ranges::find_if(a_job.cells, [&](const CellEntry& a_c) {
					return !a_c.interior && !a_c.persistentCell && a_c.x == x && a_c.y == y && sameKey(a_c.world, world);
				});
				if (to == a_job.cells.end()) {
					auto n = a_job.cellAt ? a_job.cellAt(world, x, y) : std::nullopt;
					if (!n) {
						logger::warn("[ESL] {:X}~{} was moved to ({}, {}), where the worldspace has no cell: left in its cell at ({}, {}).", r.ref.local,
							r.ref.file, x, y, a_job.cells[i].x, a_job.cells[i].y);
						++j;
						continue;
					}
					n->interior = false;
					n->persistentCell = false;
					n->world = world;
					n->x = x;
					n->y = y;
					n->refs.clear();
					a_job.cells.push_back(std::move(*n));
					to = std::prev(a_job.cells.end());
				}
				logger::info("[ESL] {:X}~{} was moved from the cell at ({}, {}) to {:X}~{} at ({}, {}): written there.", r.ref.local, r.ref.file,
					a_job.cells[i].x, a_job.cells[i].y, to->cell.local, to->cell.file, x, y);
				to->refs.push_back(r);
				a_job.cells[i].refs.erase(a_job.cells[i].refs.begin() + static_cast<std::ptrdiff_t>(j));
			}
		}
		std::erase_if(a_job.cells, [](const CellEntry& a_c) { return a_c.refs.empty(); });

		// Raw source records.
		struct Copied
		{
			const PluginFile* src{ nullptr };
			Bytes             rec;
		};
		std::vector<Copied> cellRecs(a_job.cells.size());
		std::vector<Copied> worldRecs(a_job.worlds.size());
		// The record from the plugin that wins it, else from the next one that really holds it.
		const auto locate = [&](const std::string& a_source, const std::vector<std::string>& a_fallbacks, const std::string& a_what,
								const auto& a_find) -> Copied {
			std::vector<std::string> names{ a_source };
			names.insert(names.end(), a_fallbacks.begin(), a_fallbacks.end());
			for (const auto& n : names) {
				if (n.empty()) {
					continue;
				}
				auto* src = open(n);
				if (!src) {
					logger::warn("[ESL] {}: {}", a_what, err);
					continue;
				}
				if (auto rec = a_find(*src); rec) {
					if (n != a_source) {
						logger::warn("[ESL] {} is not in {}; copied from {} instead.", a_what, a_source, n);
					}
					return { src, std::move(*rec) };
				}
			}
			std::string tried;
			for (const auto& n : names) {
				tried += (tried.empty() ? "" : ", ") + n;
			}
			logger::error("[ESL] {} was not found in any of: {}.", a_what, tried);
			return {};
		};
		for (std::size_t i = 0; i < a_job.worlds.size(); ++i) {
			const auto& w = a_job.worlds[i];
			worldRecs[i] = locate(w.source, w.fallbacks, std::format("Worldspace {:X}~{}", w.world.local, w.world.file), [&](PluginFile& a_f) {
				const auto id = a_f.ToFileID(w.world);
				return id ? a_f.FindWorld(*id) : std::nullopt;
			});
			if (!worldRecs[i].src) {
				return UI::TrF("The worldspace {:X}~{} was not found in {}.", w.world.local, w.world.file, w.source);
			}
		}
		for (std::size_t i = 0; i < a_job.cells.size(); ++i) {
			const auto& c = a_job.cells[i];
			const auto  where = c.interior ? std::string{ "interior" } : c.persistentCell ? std::string{ "persistent cell" } : std::format("at {}, {}", c.x, c.y);
			cellRecs[i] = locate(c.source, c.fallbacks, std::format("Cell {:X}~{} ({})", c.cell.local, c.cell.file, where), [&](PluginFile& a_f) {
				const auto id = a_f.ToFileID(c.cell);
				const auto world = c.interior ? std::optional<std::uint32_t>{ 0 } : a_f.ToFileID(c.world);
				return (id && world) ? a_f.FindCell(*id, c.interior, *world) : std::nullopt;
			});
			if (!cellRecs[i].src) {
				return UI::TrF("The cell {:X}~{} was not found in {}.", c.cell.local, c.cell.file, c.source);
			}
			logger::info("[ESL] Cell {:X}~{} '{}' copied from {} ({} object(s) in it to write).", c.cell.local, c.cell.file, c.name,
				cellRecs[i].src->Name(), c.refs.size());
		}
		err.clear();

		// The records of the changed references, in the order of the (settled) cells.
		std::vector<std::vector<RefCopy>> refRecs(a_job.cells.size());
		for (std::size_t i = 0; i < a_job.cells.size(); ++i) {
			for (const auto& r : a_job.cells[i].refs) {
				const auto it = r.isEdit ? found.find(refKey(r)) : found.end();
				refRecs[i].push_back(it != found.end() ? it->second : RefCopy{});
			}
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
				for (std::size_t j = 0; j < a_job.cells[i].refs.size(); ++j) {
					const auto& r = a_job.cells[i].refs[j];
					if (r.isEdit) {
						CopyRecord(refRecs[i][j].rec, *refRecs[i][j].src, note, r.name, ignored);
					} else {
						note(r.base.file, 0);
					}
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
		if (a_report) {
			a_report->masters = masters;
			std::set<std::string> seen;
			const auto            note = [&](const PluginFile* a_src) {
                if (a_src && seen.insert(Lower(a_src->Name())).second) {
                    a_report->sources.push_back(a_src->Name());
                }
			};
			for (const auto& w : worldRecs) {
				note(w.src);
			}
			for (const auto& c : cellRecs) {
				note(c.src);
			}
			for (const auto& list : refRecs) {
				for (const auto& r : list) {
					note(r.src);
				}
			}
		}
		if (masters.size() > 254) {
			return UI::TrN("Too many master plugins.");
		}
		if (a_job.dryRun) {
			return {};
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
            const auto writeRef = [&](std::size_t a_j) -> bool {
                const auto& r = c.refs[a_j];
                if (r.isEdit) {
                    auto copy = CopyRecord(refRecs[a_i][a_j].rec, *refRecs[a_i][a_j].src, map, r.name, err);
                    if (!copy) {
                        return false;
                    }
                    const auto out = PatchRef(*copy, r);
                    body.insert(body.end(), out.begin(), out.end());
                    ++records;
                    return true;
                }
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
                return true;
            };
            const auto persistentAt = [&](std::size_t a_j) { return c.refs[a_j].isEdit && refRecs[a_i][a_j].persistent; };
            for (const bool persistent : { true, false }) {
                std::vector<std::size_t> list;
                for (std::size_t j = 0; j < c.refs.size(); ++j) {
                    if (persistentAt(j) == persistent) {
                        list.push_back(j);
                    }
                }
                if (list.empty()) {
                    continue;
                }
                GroupScope group(body, cellID, persistent ? 8 : 9, groups);
                for (const auto j : list) {
                    if (!writeRef(j)) {
                        return false;
                    }
                }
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
				const auto inWorld = [&](const CellEntry& a_c) { return Lower(a_c.world.file) == Lower(world.world.file) && a_c.world.local == world.world.local; };
				// The persistent cell sits right in the world's group, outside the grid.
				for (const auto i : exteriors) {
					if (a_job.cells[i].persistentCell && inWorld(a_job.cells[i]) && !writeCell(i)) {
						return err;
					}
				}
				// Exterior cells: blocks of 32 x 32 cells, sub-blocks of 8 x 8.
				std::map<std::tuple<std::int32_t, std::int32_t, std::int32_t, std::int32_t>, std::vector<std::size_t>> blocks;
				for (const auto i : exteriors) {
					const auto& c = a_job.cells[i];
					if (!c.persistentCell && inWorld(c)) {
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
			PutString(hdr, Tag("CNAM"), kAuthor);
			PutString(hdr, Tag("SNAM"), "Objects placed and changed in the game with Krypton.");
			for (const auto& m : masters) {
				PutString(hdr, Tag("MAST"), m);
				const std::uint64_t zero = 0;
				PutField(hdr, Tag("DATA"), reinterpret_cast<const std::uint8_t*>(&zero), 8);
			}
			// No ONAM (list of changed temporary objects): only master-flagged plugins carry it.
		}
		Bytes file;
		PutRecord(file, Tag("TES4"), kLight, 0, hdr);  // not 0x1 (master): see EslWriter.h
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
			auto pending = a_job.outPath;
			pending += kPendingExt;
			std::error_code ec;
			if (::MoveFileExW(tmp.c_str(), a_job.outPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
				if (a_job.outPath.extension() != kPendingExt) {
					std::filesystem::remove(pending, ec);  // an older version still waiting must not replace this one
				}
			} else {
				// The game keeps every plugin in Data open, enabled or not.
				const auto code = ::GetLastError();
				if (a_job.outPath.extension() == kPendingExt || !std::filesystem::exists(a_job.outPath, ec) ||
					!::MoveFileExW(tmp.c_str(), pending.c_str(), MOVEFILE_REPLACE_EXISTING)) {
					logger::error("[ESL] Could not put {} in place (error {}).", FormUtils::PathToUtf8(a_job.outPath), code);
					return UI::TrN("Could not write the plugin file. See Krypton.log.");
				}
				logger::info("[ESL] {} is in use (error {}): the new version waits next to it until the next game start.",
					FormUtils::PathToUtf8(a_job.outPath), code);
				if (a_report) {
					a_report->deferred = true;
				}
			}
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
