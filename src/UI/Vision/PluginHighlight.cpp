#include "Building/Clearance.h"
#include "Core/MainTask.h"
#include "UI/ViewModesUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Vision/VisionConfig.h"

#include <RE/B/BSEffectShaderData.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSShaderProperty.h>
#include <RE/B/BSVisit.h>
#include <RE/S/State.h>

// Plugin colors view mode: the objects around the player glow in the color of the plugin that added them (or
// last changed them), with a legend to show / hide each plugin. The glow is X-Ray's object highlight
// (ClickLight style): an effect-shader fill + rim set on the model's geometry, one shader per color;
// geometry that already carries another effect (a spell, a shader from another mod) is left alone,
// and only our own shaders are ever removed. Gathered and applied on the main thread twice a second.

namespace Krypton::UI::PluginHighlight
{
	namespace
	{
		namespace B = Krypton::Building;

		constexpr std::size_t kMaxObjects = 600;
		constexpr auto        kRefresh = std::chrono::milliseconds(500);
		constexpr const char* kInGame = "(created in game)";

		struct Item
		{
			RE::NiPoint3  top{};  // where a label goes
			std::uint16_t plugin{ 0 };
			float         dist{ 0.0f };
		};

		struct PluginRow
		{
			std::string name;
			std::size_t count{ 0 };
			std::size_t order{ 0 };  // load order position, for stable colors
		};

		struct Shared
		{
			std::mutex             lock;
			std::vector<Item>      items;
			std::vector<PluginRow> plugins;
		};

		Shared& Data()
		{
			static Shared s;
			return s;
		}

		constexpr auto kMode = Vision::VisionMode::PluginColors;

		// Plugins switched off in the legend (this session only).
		std::set<std::string>& Hidden()
		{
			static std::set<std::string> s;
			return s;
		}

		std::atomic<bool>                     g_pending{ false };
		std::chrono::steady_clock::time_point g_last{};
		bool                                  g_wasEnabled{ false };

		ImVec4 Rgb(std::size_t a_order)
		{
			// Golden-ratio hues: neighbours in the load order get far-apart colors.
			const float h = std::fmod(0.13f + static_cast<float>(a_order) * 0.618034f, 1.0f);
			float       r, g, b;
			ImGui::ColorConvertHSVtoRGB(h, 0.75f, 1.0f, r, g, b);
			return { r, g, b, 1.0f };
		}

		ImU32 ColorOf(std::size_t a_order, float a_alpha = 1.0f)
		{
			auto c = Rgb(a_order);
			c.w = a_alpha;
			return ImGui::ColorConvertFloat4ToU32(c);
		}

		// ---- the glow (main thread) ----

		class Tinter
		{
		public:
			// a_want: reference -> load order position (its color). Everything else loses our glow.
			void Apply(const std::unordered_map<RE::FormID, std::size_t>& a_want)
			{
				for (auto it = applied_.begin(); it != applied_.end();) {
					if (a_want.contains(it->first)) {
						++it;
						continue;
					}
					Clear(it->first, it->second.root);
					it = applied_.erase(it);
				}
				for (const auto& [id, order] : a_want) {
					auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
					auto* root = ref && !ref->IsDeleted() && ref->Is3DLoaded() ? ref->Get3D(false) : nullptr;
					if (!root) {
						applied_.erase(id);
						continue;
					}
					auto&      shader = ShaderFor(order);
					const auto addr = reinterpret_cast<std::uintptr_t>(root);
					if (const auto it = applied_.find(id); it != applied_.end() && it->second.root == addr && it->second.shader == shader.get()) {
						continue;  // already glowing; a rebuilt 3D has a new root and gets it again
					}
					if (shader && Traverse(root, &shader)) {
						applied_[id] = { addr, shader.get() };
					}
				}
			}

			void ClearAll()
			{
				for (const auto& [id, entry] : applied_) {
					Clear(id, entry.root);
				}
				applied_.clear();
			}

		private:
			struct Entry
			{
				std::uintptr_t          root{ 0 };
				RE::BSEffectShaderData* shader{ nullptr };
			};

			RE::BSTSmartPointer<RE::BSEffectShaderData>& ShaderFor(std::size_t a_order)
			{
				auto& slot = shaders_[a_order];
				if (!slot) {
					auto* state = RE::BSGraphics::State::GetSingleton();
					if (!state || !state->GetRuntimeData().defaultTextureWhite) {
						return slot;
					}
					const auto c = Rgb(a_order);
					slot.reset(new RE::BSEffectShaderData());
					slot->baseTexture = state->GetRuntimeData().defaultTextureWhite;
					slot->fillColor = { c.x, c.y, c.z, 0.24f };
					slot->rimColor = { std::min(1.0f, c.x + 0.15f), std::min(1.0f, c.y + 0.15f), std::min(1.0f, c.z + 0.15f), 0.92f };
					slot->baseFillScale = 1.0f;
					slot->baseFillAlpha = 1.0f;
					slot->baseRimAlpha = 1.0f;
					slot->edgeExponent = 1.8f;
					slot->srcBlend = RE::NiAlphaProperty::AlphaFunction::kSrcAlpha;
					slot->destBlend = RE::NiAlphaProperty::AlphaFunction::kInvSrcAlpha;
					slot->zTestFunc = RE::BSGraphics::DepthStencilDepthMode::kTest;
					ours_.insert(slot.get());
				}
				return slot;
			}

			// Removes our glow, but only from the 3D it was put on (a rebuilt 3D never had it).
			void Clear(RE::FormID a_id, std::uintptr_t a_root)
			{
				auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
				auto* root = ref && !ref->IsDeleted() && ref->Is3DLoaded() ? ref->Get3D(false) : nullptr;
				if (root && reinterpret_cast<std::uintptr_t>(root) == a_root) {
					Traverse(root, nullptr);
				}
			}

			// a_shader: set it where there is no effect or one of ours; null: remove ours.
			bool Traverse(RE::NiAVObject* a_root, const RE::BSTSmartPointer<RE::BSEffectShaderData>* a_shader) noexcept
			{
				__try {
					return TraverseCpp(a_root, a_shader);
				} __except (EXCEPTION_EXECUTE_HANDLER) {
					return false;
				}
			}

			bool TraverseCpp(RE::NiAVObject* a_root, const RE::BSTSmartPointer<RE::BSEffectShaderData>* a_shader)
			{
				RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geo) {
					auto* shaderProp = a_geo ? a_geo->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
					if (!shaderProp) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					const auto* cur = shaderProp->effectData.get();
					const bool  ours = cur && ours_.contains(cur);
					if (a_shader) {
						if ((!cur || ours) && cur != a_shader->get() && shaderProp->AcceptsEffectData()) {
							shaderProp->SetEffectShaderData(*a_shader);
						}
					} else if (ours) {
						shaderProp->SetEffectShaderData({});
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				return true;
			}

			std::unordered_map<std::size_t, RE::BSTSmartPointer<RE::BSEffectShaderData>> shaders_;
			std::unordered_set<const RE::BSEffectShaderData*>                           ours_;
			std::unordered_map<RE::FormID, Entry>                                        applied_;
		};

		Tinter& T()
		{
			static Tinter t;
			return t;
		}

		void Collect(float a_radius, bool a_lastChange, std::uint8_t a_types, std::set<std::string> a_hidden)
		{
			auto* tes = RE::TES::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!tes || !player || !dh) {
				return;
			}
			std::unordered_map<std::string, std::size_t> order;
			std::size_t                                  i = 0;
			for (auto* f : dh->files) {
				if (f) {
					order.emplace(std::string{ f->GetFilename() }, i++);
				}
			}
			struct Found
			{
				RE::FormID refID;
				Item       item;
			};
			std::vector<Found>                             found;
			std::vector<PluginRow>                         plugins;
			std::unordered_map<std::string, std::uint16_t> index;
			const auto                                     origin = player->GetPosition();
			tes->ForEachReferenceInRange(player, a_radius, [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref || a_ref == player || a_ref->IsDisabled() || a_ref->IsDeleted() || !a_ref->Get3D()) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				auto* base = a_ref->GetBaseObject();
				if (!base || (Vision::ClassifyFormTypeBit(base->GetFormType()) & a_types) == 0) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				std::string name;
				if (a_ref->IsDynamicForm()) {
					name = kInGame;
				} else if (auto* file = a_ref->GetFile(a_lastChange ? -1 : 0); file) {
					name = file->GetFilename();
				} else {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				auto [it, added] = index.try_emplace(name, static_cast<std::uint16_t>(plugins.size()));
				if (added) {
					const auto o = order.find(name);
					plugins.push_back({ name, 0, o != order.end() ? o->second : order.size() + plugins.size() });
				}
				++plugins[it->second].count;
				const auto box = B::MakeBox(base, a_ref->GetPosition(), a_ref->GetAngle(), a_ref->GetScale());
				found.push_back({ a_ref->GetFormID(), { { box.center.x, box.center.y, box.Top() }, it->second, box.center.GetDistance(origin) } });
				return RE::BSContainer::ForEachResult::kContinue;
			});
			std::ranges::sort(found, {}, [](const Found& f) { return f.item.dist; });
			if (found.size() > kMaxObjects) {
				found.resize(kMaxObjects);
			}
			std::unordered_map<RE::FormID, std::size_t> want;
			std::vector<Item>                           items;
			for (const auto& f : found) {
				const auto& p = plugins[f.item.plugin];
				if (!a_hidden.contains(p.name)) {
					want.emplace(f.refID, p.order);
					items.push_back(f.item);
				}
			}
			T().Apply(want);
			auto&            d = Data();
			std::scoped_lock lk(d.lock);
			d.items = std::move(items);
			d.plugins = std::move(plugins);
		}

		void RequestCollect(const Vision::VisionSettings& a_cfg)
		{
			const auto now = std::chrono::steady_clock::now();
			if (now - g_last < kRefresh || g_pending.exchange(true)) {
				return;
			}
			g_last = now;
			Core::QueueMainTask([radius = a_cfg.EffectiveLayerDistance(kMode), last = a_cfg.pluginLastChange,
									types = a_cfg.layers[static_cast<std::size_t>(kMode)].typeMask, hidden = Hidden()]() {
				// Switched off while this was waiting: do not put the glow back on.
				if (Vision::VisionConfig::GetSingleton()->IsModeOn(kMode)) {
					Collect(radius, last, types, hidden);
				} else {
					T().ClearAll();
				}
				g_pending.store(false);
			});
		}
	}

	void DrawOptions()
	{
		auto*      mgr = Vision::VisionConfig::GetSingleton();
		auto       cfg = mgr->GetVision();
		auto&      hidden = Hidden();
		const bool on = mgr->IsModeOn(kMode);
		const auto setLast = [&](bool a_last) {
			cfg.pluginLastChange = a_last;
			mgr->SetVision(cfg);
			g_last = {};
		};
		if (ImGui::RadioButton(Tr("Plugin that added it"), !cfg.pluginLastChange)) {
			setLast(false);
		}
		ImGui::SameLine();
		if (ImGui::RadioButton(Tr("Last plugin that changed it"), cfg.pluginLastChange)) {
			setLast(true);
		}

		std::vector<PluginRow> plugins;
		{
			auto&            d = Data();
			std::scoped_lock lk(d.lock);
			plugins = d.plugins;
		}
		std::ranges::sort(plugins, {}, &PluginRow::order);
		if (on && !plugins.empty()) {
			if (ImGui::SmallButton(Tr("Show all##ph"))) {
				hidden.clear();
				g_last = {};
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Hide all##ph"))) {
				for (const auto& p : plugins) {
					hidden.insert(p.name);
				}
				g_last = {};
			}
			if (ImGui::BeginChild("##phList", ImVec2(0.0f, std::min(260.0f, 28.0f * plugins.size() + 12.0f)), ImGuiChildFlags_Borders)) {
				for (const auto& p : plugins) {
					ImGui::PushID(p.name.c_str());
					bool shown = !hidden.contains(p.name);
					if (ImGui::Checkbox("##on", &shown)) {
						if (shown) {
							hidden.erase(p.name);
						} else {
							hidden.insert(p.name);
						}
						g_last = {};
					}
					ImGui::SameLine();
					const ImVec2 at = ImGui::GetCursorScreenPos();
					const float  sz = ImGui::GetTextLineHeight();
					ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + 2.0f), ImVec2(at.x + sz, at.y + sz - 2.0f), ColorOf(p.order), 3.0f);
					ImGui::Dummy(ImVec2(sz, sz));
					ImGui::SameLine();
					const char* label = p.name == kInGame ? Tr(kInGame) : p.name.c_str();
					ImGui::TextUnformatted(std::format("{}  ({})", label, p.count).c_str());
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
		}
	}

	void ReleaseIfOff(bool a_panelOpen)
	{
		const auto* mgr = Vision::VisionConfig::GetSingleton();
		if (!g_wasEnabled || (mgr->IsModeOn(kMode) && (a_panelOpen || mgr->IsHudOverlayActive()))) {
			return;
		}
		g_wasEnabled = false;
		Core::QueueMainTask([]() { T().ClearAll(); });
		std::scoped_lock lk(Data().lock);
		Data().items.clear();
	}

	void DrawOverlay(float a_viewW, float a_viewH)
	{
		const auto* mgr = Vision::VisionConfig::GetSingleton();
		if (!mgr->IsModeOn(kMode)) {
			return;
		}
		g_wasEnabled = true;
		const auto cfg = mgr->GetVision();
		RequestCollect(cfg);
		auto* cam = RE::Main::WorldRootCamera();
		if (!cfg.layers[static_cast<std::size_t>(kMode)].showLabels || !cam || a_viewW <= 1.0f || a_viewH <= 1.0f) {
			return;
		}
		std::vector<Item>      items;
		std::vector<PluginRow> plugins;
		{
			auto&            d = Data();
			std::scoped_lock lk(d.lock);
			items = d.items;
			plugins = d.plugins;
		}
		auto* dl = ImGui::GetBackgroundDrawList();
		for (const auto& item : items) {
			if (item.plugin >= plugins.size()) {
				continue;
			}
			float sx = 0.0f, sy = 0.0f, sz = 0.0f;
			if (!RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port, item.top, sx, sy, sz, 1e-5f) || sz <= 0.0f) {
				continue;
			}
			const auto&  name = plugins[item.plugin].name;
			const ImVec2 ts = ImGui::CalcTextSize(name.c_str());
			const ImVec2 p(sx * a_viewW - ts.x * 0.5f, (1.0f - sy) * a_viewH - ts.y - 4.0f);
			const float  fade = std::clamp(1.0f - item.dist / (cfg.EffectiveLayerDistance(kMode) * 1.15f), 0.35f, 1.0f);
			dl->AddText(ImVec2(p.x + 1.0f, p.y + 1.0f), IM_COL32(0, 0, 0, static_cast<int>(200 * fade)), name.c_str());
			dl->AddText(p, ColorOf(plugins[item.plugin].order, fade), name.c_str());
		}
	}
}
