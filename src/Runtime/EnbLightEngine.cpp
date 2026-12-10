#include "Runtime/EnbLightEngine.h"

#include "Runtime/ModelSwapEngine.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSEffectShaderMaterial.h>
#include <RE/B/BSEffectShaderProperty.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSModelDB.h>
#include <RE/B/BSVisit.h>
#include <RE/N/NiAlphaProperty.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstring>

namespace Krypton::Runtime
{
	namespace
	{
		constexpr std::string_view kPureTemplateRel = "Krypton\\_templates\\enb_light_pure.nif";
		constexpr std::string_view kGlowTemplateRel = "Krypton\\_templates\\enb_light_glow.nif";
		constexpr std::string_view kDarkTemplateRel = "Krypton\\_templates\\enb_light_dark.nif";
		// Pure light used textures\black.dds, but ENB derives the particle-light colour from the texture,
		// so a black texture produced a "black light" that darkened the area (kept as the Darkness style).
		// Pure light now uses a generated white texture with a very low alpha: white light, invisible sprite.
		constexpr std::string_view kClearTextureRel = "textures\\Krypton\\_templates\\enb_light_clear.dds";
		constexpr std::uint8_t     kClearTextureAlpha = 16;
		constexpr std::string_view kEmitterPrefix = "Krypton_EnbEmitter_";
		constexpr std::string_view kPureStyleChildTag = "Krypton_EnbPure";
		constexpr std::string_view kGlowStyleChildTag = "Krypton_EnbGlow";
		constexpr std::string_view kDarkStyleChildTag = "Krypton_EnbDark";

		std::string_view StyleTag(LightStyle a_style)
		{
			switch (a_style) {
			case LightStyle::GlowAndLight: return kGlowStyleChildTag;
			case LightStyle::Darkness: return kDarkStyleChildTag;
			default: return kPureStyleChildTag;
			}
		}

		// 4x4 uncompressed B8G8R8A8 DDS, white with a constant alpha.
		bool EnsureClearTextureWritten()
		{
			const auto path = std::filesystem::path{ "Data" } / std::filesystem::path(kClearTextureRel);
			std::vector<std::uint8_t> dds;
			auto u32 = [&](std::uint32_t v) {
				for (int i = 0; i < 4; ++i) dds.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
			};
			u32(0x20534444u);            // "DDS "
			u32(124u);                   // header size
			u32(0x1u | 0x2u | 0x4u | 0x8u | 0x1000u);  // CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT
			u32(4u);                     // height
			u32(4u);                     // width
			u32(16u);                    // pitch
			u32(0u);                     // depth
			u32(0u);                     // mip count
			for (int i = 0; i < 11; ++i) u32(0u);
			u32(32u);                    // pixel format size
			u32(0x41u);                  // DDPF_RGB | DDPF_ALPHAPIXELS
			u32(0u);                     // fourCC
			u32(32u);                    // bit count
			u32(0x00FF0000u);            // R mask
			u32(0x0000FF00u);            // G mask
			u32(0x000000FFu);            // B mask
			u32(0xFF000000u);            // A mask
			u32(0x1000u);                // caps: texture
			u32(0u); u32(0u); u32(0u); u32(0u);
			for (int i = 0; i < 16; ++i) {
				dds.push_back(255); dds.push_back(255); dds.push_back(255); dds.push_back(kClearTextureAlpha);
			}

			std::error_code ec;
			if (std::filesystem::is_regular_file(path, ec) && std::filesystem::file_size(path, ec) == dds.size()) {
				return true;
			}
			std::filesystem::create_directories(path.parent_path(), ec);
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			if (!out) {
				logger::error("[EnbLightEngine] Cannot write '{}'.", FormUtils::PathToUtf8(path));
				return false;
			}
			out.write(reinterpret_cast<const char*>(dds.data()), static_cast<std::streamsize>(dds.size()));
			logger::info("[EnbLightEngine] Generated pure-light texture '{}'.", FormUtils::PathToUtf8(path));
			return out.good();
		}

		std::uint16_t FloatToHalf(float a_value)
		{
			std::uint32_t bits = 0;
			std::memcpy(&bits, &a_value, sizeof(bits));
			const std::uint32_t sign = (bits >> 16) & 0x8000u;
			const std::int32_t  exp = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
			std::uint32_t       mant = bits & 0x007FFFFFu;

			if (exp <= 0) {
				if (exp < -10) {
					return static_cast<std::uint16_t>(sign);
				}
				mant = (mant | 0x00800000u) >> (1 - exp);
				return static_cast<std::uint16_t>(sign | ((mant + 0x00001000u) >> 13));
			}
			if (exp >= 31) {
				return static_cast<std::uint16_t>(sign | 0x7C00u);
			}
			return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exp) << 10) | ((mant + 0x00001000u) >> 13));
		}

		void AppendU8(std::vector<std::uint8_t>& a_buf, std::uint8_t a_v)
		{
			a_buf.push_back(a_v);
		}

		void AppendU16(std::vector<std::uint8_t>& a_buf, std::uint16_t a_v)
		{
			const std::size_t off = a_buf.size();
			a_buf.resize(off + 2);
			std::memcpy(a_buf.data() + off, &a_v, 2);
		}

		void AppendU32(std::vector<std::uint8_t>& a_buf, std::uint32_t a_v)
		{
			const std::size_t off = a_buf.size();
			a_buf.resize(off + 4);
			std::memcpy(a_buf.data() + off, &a_v, 4);
		}

		void AppendS32(std::vector<std::uint8_t>& a_buf, std::int32_t a_v)
		{
			AppendU32(a_buf, static_cast<std::uint32_t>(a_v));
		}

		void AppendU64(std::vector<std::uint8_t>& a_buf, std::uint64_t a_v)
		{
			const std::size_t off = a_buf.size();
			a_buf.resize(off + 8);
			std::memcpy(a_buf.data() + off, &a_v, 8);
		}

		void AppendF32(std::vector<std::uint8_t>& a_buf, float a_v)
		{
			std::uint32_t u = 0;
			std::memcpy(&u, &a_v, 4);
			AppendU32(a_buf, u);
		}

		void AppendSizedString(std::vector<std::uint8_t>& a_buf, std::string_view a_sv)
		{
			AppendU32(a_buf, static_cast<std::uint32_t>(a_sv.size()));
			a_buf.insert(a_buf.end(), a_sv.begin(), a_sv.end());
		}

		void AppendIdentityTransform(std::vector<std::uint8_t>& a_buf)
		{
			AppendF32(a_buf, 0.0f); AppendF32(a_buf, 0.0f); AppendF32(a_buf, 0.0f);
			AppendF32(a_buf, 1.0f); AppendF32(a_buf, 0.0f); AppendF32(a_buf, 0.0f);
			AppendF32(a_buf, 0.0f); AppendF32(a_buf, 1.0f); AppendF32(a_buf, 0.0f);
			AppendF32(a_buf, 0.0f); AppendF32(a_buf, 0.0f); AppendF32(a_buf, 1.0f);
			AppendF32(a_buf, 1.0f);
		}

		bool EnsureTemplateWritten(std::string_view a_relModel, std::string_view a_texturePath)
		{
			const auto bytes = EnbLightEngine::BuildMinimalEnbNif(a_texturePath);
			const auto fullPath = std::filesystem::path{ "Data" } / "meshes" / std::filesystem::path(a_relModel);

			std::error_code ec;
			if (std::filesystem::is_regular_file(fullPath, ec) &&
				std::filesystem::file_size(fullPath, ec) == bytes.size()) {
				return true;
			}

			if (fullPath.has_parent_path()) {
				std::filesystem::create_directories(fullPath.parent_path(), ec);
				if (ec) {
					logger::error("[EnbLightEngine] Failed to create template dir '{}': {}",
						FormUtils::PathToUtf8(fullPath.parent_path()), ec.message());
					return false;
				}
			}

			auto tmpPath = fullPath;
			tmpPath += L".tmp";
			{
				std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
				if (!out) {
					logger::error("[EnbLightEngine] Failed opening template tmp '{}'.", FormUtils::PathToUtf8(tmpPath));
					return false;
				}
				out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				out.flush();
				if (!out.good()) {
					std::filesystem::remove(tmpPath, ec);
					logger::error("[EnbLightEngine] Failed writing template tmp '{}'.", FormUtils::PathToUtf8(tmpPath));
					return false;
				}
			}
			if (!::MoveFileExW(tmpPath.c_str(), fullPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
				std::filesystem::remove(tmpPath, ec);
				logger::error("[EnbLightEngine] MoveFileExW failed for '{}' (Win32 error {}).",
					FormUtils::PathToUtf8(fullPath), ::GetLastError());
				return false;
			}

			logger::info("[EnbLightEngine] Generated ENB Light template '{}' ({} bytes, tex='{}').",
				FormUtils::PathToUtf8(fullPath), bytes.size(), a_texturePath);
			return true;
		}

		RE::NiAVObject* FindDirectChildByName(RE::NiNode* a_parent, std::string_view a_name)
		{
			if (!a_parent) {
				return nullptr;
			}
			for (const auto& childPtr : a_parent->GetChildren()) {
				if (childPtr && childPtr->name.c_str() && a_name == childPtr->name.c_str()) {
					return childPtr.get();
				}
			}
			return nullptr;
		}

		LightStyle StyleFromString(std::string_view a_str)
		{
			const auto lower = FormUtils::ToLower(FormUtils::Trim(a_str));
			if (lower == "glow" || lower == "glowandlight") {
				return LightStyle::GlowAndLight;
			}
			if (lower == "dark" || lower == "darkness") {
				return LightStyle::Darkness;
			}
			return LightStyle::PureLight;
		}

		void SetEmitterMaterialColor(RE::NiNode* a_emitterNode, float a_r, float a_g, float a_b, float a_intensity)
		{
			if (!a_emitterNode) {
				return;
			}
			const float r = std::clamp(a_r, 0.0f, 1.0f);
			const float g = std::clamp(a_g, 0.0f, 1.0f);
			const float b = std::clamp(a_b, 0.0f, 1.0f);
			const float clampedScale = std::clamp(a_intensity, 0.0f, 50.0f);

			RE::BSVisit::TraverseScenegraphGeometries(a_emitterNode, [&](RE::BSGeometry* a_geo) -> RE::BSVisit::BSVisitControl {
				auto* effect = a_geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
				auto* effProp = effect ? skyrim_cast<RE::BSEffectShaderProperty*>(effect) : nullptr;
				if (!effProp || !effProp->material) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto* curMat = static_cast<RE::BSEffectShaderMaterial*>(effProp->material);
				const bool  sameColor =
					std::fabs(curMat->baseColor.red - r) < 0.0005f &&
					std::fabs(curMat->baseColor.green - g) < 0.0005f &&
					std::fabs(curMat->baseColor.blue - b) < 0.0005f &&
					std::fabs(curMat->baseColor.alpha - 1.0f) < 0.0005f &&
					std::fabs(curMat->baseColorScale - clampedScale) < 0.0005f;
				if (sameColor) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}

				if (auto* sample = static_cast<RE::BSEffectShaderMaterial*>(curMat->Create())) {
					sample->CopyMembers(curMat);
					sample->hashKey = static_cast<std::uint32_t>(-1);
					sample->unk30 = 0;
					sample->baseColor.red = r;
					sample->baseColor.green = g;
					sample->baseColor.blue = b;
					sample->baseColor.alpha = 1.0f;
					sample->baseColorScale = clampedScale;
					effProp->SetMaterial(sample, true);
					if (effProp->material != sample) {
						delete sample;
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		void ApplyEmitterBaseState(RE::NiNode* a_emitterNode, const EnbEmitter& a_em, bool a_visible)
		{
			if (!a_emitterNode) {
				return;
			}
			a_emitterNode->SetAppCulled(!a_visible);
			a_emitterNode->local.translate.x = a_em.offsetX;
			a_emitterNode->local.translate.y = a_em.offsetY;
			a_emitterNode->local.translate.z = a_em.offsetZ;
			// Base template circle geometry has radius = 100.0 units -> scale 1.0 == 100 game units
			a_emitterNode->local.scale = std::clamp(a_em.radius / 100.0f, 0.05f, 20.0f);
			SetEmitterMaterialColor(a_emitterNode, a_em.colorR, a_em.colorG, a_em.colorB, a_em.intensity);
		}

		bool RecordHasAnimatedEmitter(const EnbLightRecord& a_rec)
		{
			if (!a_rec.enabled) {
				return false;
			}
			return std::ranges::any_of(a_rec.emitters, [](const EnbEmitter& e) {
				return e.enabled && e.animMode != LightAnimMode::Static;
			});
		}

		bool RecordHasConditionedEmitter(const EnbLightRecord& a_rec)
		{
			if (!a_rec.enabled) {
				return false;
			}
			return std::ranges::any_of(a_rec.emitters, [](const EnbEmitter& e) {
				return e.enabled && !e.condition.IsUnconditional();
			});
		}

		EnbEmitter ParseEmitterJson(const nlohmann::json& a_j, std::size_t a_idx)
		{
			EnbEmitter e;
			e.name = a_j.value("name", std::format("Light {}", a_idx + 1));
			e.style = StyleFromString(a_j.value("style", "pure"));
			if (a_j.contains("offset") && a_j["offset"].is_array() && a_j["offset"].size() >= 3) {
				e.offsetX = a_j["offset"][0].get<float>();
				e.offsetY = a_j["offset"][1].get<float>();
				e.offsetZ = a_j["offset"][2].get<float>();
			}
			if (a_j.contains("color") && a_j["color"].is_array() && a_j["color"].size() >= 3) {
				e.colorR = a_j["color"][0].get<float>();
				e.colorG = a_j["color"][1].get<float>();
				e.colorB = a_j["color"][2].get<float>();
			}
			e.intensity = a_j.value("intensity", 2.0f);
			e.radius = a_j.value("radius", 120.0f);
			e.animMode = EnbLightEngine::AnimModeFromString(a_j.value("animMode", "static"));
			e.animSpeed = a_j.value("animSpeed", 3.0f);
			e.animAmplitude = a_j.value("animAmplitude", 0.35f);
			e.flickerJitter = a_j.value("flickerJitter", 0.0f);
			if (a_j.contains("color2") && a_j["color2"].is_array() && a_j["color2"].size() >= 3) {
				e.color2R = a_j["color2"][0].get<float>();
				e.color2G = a_j["color2"][1].get<float>();
				e.color2B = a_j["color2"][2].get<float>();
			}
			e.condition.mode = ConditionModeFromString(a_j.value("condition", "always"));
			e.condition.startHour = a_j.value("startHour", 19.0f);
			e.condition.endHour = a_j.value("endHour", 6.0f);
			e.enabled = a_j.value("enabled", true);
			return e;
		}

		nlohmann::json SerializeEmitterJson(const EnbEmitter& a_e)
		{
			nlohmann::json obj;
			obj["name"] = a_e.name;
			obj["style"] = EnbLightEngine::StyleToString(a_e.style);
			obj["offset"] = { a_e.offsetX, a_e.offsetY, a_e.offsetZ };
			obj["color"] = { a_e.colorR, a_e.colorG, a_e.colorB };
			obj["intensity"] = a_e.intensity;
			obj["radius"] = a_e.radius;
			obj["animMode"] = EnbLightEngine::AnimModeToString(a_e.animMode);
			obj["animSpeed"] = a_e.animSpeed;
			obj["animAmplitude"] = a_e.animAmplitude;
			obj["flickerJitter"] = a_e.flickerJitter;
			obj["color2"] = { a_e.color2R, a_e.color2G, a_e.color2B };
			obj["condition"] = ConditionModeToString(a_e.condition.mode);
			if (a_e.condition.mode == ConditionMode::CustomHours) {
				obj["startHour"] = a_e.condition.startHour;
				obj["endHour"] = a_e.condition.endHour;
			}
			obj["enabled"] = a_e.enabled;
			return obj;
		}
	}

	EnbLightEngine* EnbLightEngine::GetSingleton()
	{
		static EnbLightEngine instance;
		return &instance;
	}

	const char* EnbLightEngine::ScopeToString(LightScope a_scope)
	{
		return Runtime::ScopeToString(a_scope);
	}

	const char* EnbLightEngine::StyleToString(LightStyle a_style)
	{
		switch (a_style) {
		case LightStyle::PureLight:
			return "pure";
		case LightStyle::GlowAndLight:
			return "glow";
		case LightStyle::Darkness:
			return "dark";
		default:
			return "pure";
		}
	}

	const char* EnbLightEngine::AnimModeToString(LightAnimMode a_mode)
	{
		switch (a_mode) {
		case LightAnimMode::Static:
			return "static";
		case LightAnimMode::Flicker:
			return "flicker";
		case LightAnimMode::Pulse:
			return "pulse";
		case LightAnimMode::ColorCycle:
			return "colorcycle";
		default:
			return "static";
		}
	}

	LightAnimMode EnbLightEngine::AnimModeFromString(std::string_view a_str)
	{
		const auto lower = FormUtils::ToLower(FormUtils::Trim(a_str));
		if (lower == "flicker") {
			return LightAnimMode::Flicker;
		}
		if (lower == "pulse") {
			return LightAnimMode::Pulse;
		}
		if (lower == "colorcycle" || lower == "cycle") {
			return LightAnimMode::ColorCycle;
		}
		return LightAnimMode::Static;
	}

	std::filesystem::path EnbLightEngine::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Lights.json";
	}

	std::filesystem::path EnbLightEngine::GetBackupDir()
	{
		return GetKryptonBackupDir();
	}

	std::vector<std::uint8_t> EnbLightEngine::BuildMinimalEnbNif(std::string_view a_texturePath)
	{
		// Block 0: BSFadeNode (84 bytes: 0 extras, 1 child=1, 0 effects)
		std::vector<std::uint8_t> b0;
		AppendS32(b0, 0);               // name index 0: "Krypton_EnbLightRoot"
		AppendU32(b0, 0);               // numExtraDataList
		AppendS32(b0, -1);              // controller
		AppendU32(b0, 0x0008000Eu);     // flags
		AppendIdentityTransform(b0);
		AppendS32(b0, -1);              // collisionObject
		AppendU32(b0, 1);               // numChildren
		AppendS32(b0, 1);               // child[0] -> NiBillboardNode
		AppendU32(b0, 0);               // numEffects

		// Block 1: NiBillboardNode (86 bytes)
		std::vector<std::uint8_t> b1;
		AppendS32(b1, 1);               // name index 1: "EnbBillboard"
		AppendU32(b1, 0);               // numExtraDataList
		AppendS32(b1, -1);              // controller
		AppendU32(b1, 0x0008000Eu);     // flags
		AppendIdentityTransform(b1);
		AppendS32(b1, -1);              // collisionObject
		AppendU32(b1, 1);               // numChildren
		AppendS32(b1, 2);               // child[0] -> BSTriShape
		AppendU32(b1, 0);               // numEffects
		AppendU16(b1, 2);               // billboardMode = ALWAYS_FACE_CENTER / SCREEN_FACING (2)

		// Block 2: BSTriShape (456 bytes: radial billboard disc of radius 100 with soft alpha rim)
		std::vector<std::uint8_t> b2;
		AppendS32(b2, 2);               // name index 2: "EnbEmitterShape"
		AppendU32(b2, 0);               // numExtraDataList
		AppendS32(b2, -1);              // controller
		AppendU32(b2, 0x0008040Eu);     // flags
		AppendIdentityTransform(b2);
		AppendS32(b2, -1);              // collisionObject
		AppendF32(b2, 0.0f);            // bound center X
		AppendF32(b2, 0.0f);            // bound center Y
		AppendF32(b2, 0.0f);            // bound center Z
		AppendF32(b2, 100.0f);          // bound radius
		AppendS32(b2, -1);              // skin
		AppendS32(b2, 3);               // shaderProperty -> Block 3
		AppendS32(b2, 4);               // alphaProperty  -> Block 4
		AppendU64(b2, 0x0003B00007650408ULL);  // SSE BSTriShape 32-byte vertex layout (pos+uv+norm+tang+colors)
		AppendU16(b2, 8);               // numTriangles
		AppendU16(b2, 9);               // numVertices
		AppendU32(b2, 9u * 32u + 8u * 6u);     // dataSize = 336

		constexpr float kDiag = 70.710678f;  // 100 / sqrt(2)
		struct VertSpec { float x, y, u, v; std::uint8_t alpha; };
		const VertSpec verts[9] = {
			{ -100.0f,    0.0f, 0.0000000f, 0.5000000f, 0 },
			{    0.0f,    0.0f, 0.5000000f, 0.5000000f, 255 },
			{  -kDiag,   kDiag, 0.1464466f, 0.1464466f, 0 },
			{  -kDiag,  -kDiag, 0.1464466f, 0.8535534f, 0 },
			{    0.0f, -100.0f, 0.5000000f, 1.0000000f, 0 },
			{   kDiag,  -kDiag, 0.8535534f, 0.8535534f, 0 },
			{  100.0f,    0.0f, 1.0000000f, 0.5000000f, 0 },
			{   kDiag,   kDiag, 0.8535534f, 0.1464466f, 0 },
			{    0.0f,  100.0f, 0.5000000f, 0.0000000f, 0 }
		};
		for (const auto& vt : verts) {
			AppendF32(b2, vt.x);
			AppendF32(b2, vt.y);
			AppendF32(b2, 0.0f);
			AppendF32(b2, 1.0f);
			AppendU16(b2, FloatToHalf(vt.u));
			AppendU16(b2, FloatToHalf(vt.v));
			AppendU8(b2, 128); AppendU8(b2, 128); AppendU8(b2, 255); AppendU8(b2, 128);
			AppendU8(b2, 255); AppendU8(b2, 128); AppendU8(b2, 128); AppendU8(b2, 128);
			AppendU8(b2, 255); AppendU8(b2, 255); AppendU8(b2, 255); AppendU8(b2, vt.alpha);
		}
		const std::uint16_t tris[8][3] = {
			{ 0, 1, 2 }, { 0, 3, 1 }, { 3, 4, 1 }, { 4, 5, 1 },
			{ 5, 6, 1 }, { 6, 7, 1 }, { 7, 8, 1 }, { 8, 2, 1 }
		};
		for (const auto& t : tris) {
			AppendU16(b2, t[0]);
			AppendU16(b2, t[1]);
			AppendU16(b2, t[2]);
		}
		AppendU32(b2, 0);               // particleDataSize

		// Block 3: BSEffectShaderProperty
		std::vector<std::uint8_t> b3;
		AppendS32(b3, -1);              // nameIndex
		AppendU32(b3, 0);               // numExtraDataList
		AppendS32(b3, -1);              // controller
		AppendU32(b3, 0xC0000000u);     // shaderFlags1: SLSF1_ZBuffer_Test | SLSF1_Soft_Effect
		AppendU32(b3, 0x00000020u);     // shaderFlags2: SLSF2_Vertex_Colors
		AppendF32(b3, 0.0f);            // uvOffset.u
		AppendF32(b3, 0.0f);            // uvOffset.v
		AppendF32(b3, 1.0f);            // uvScale.u
		AppendF32(b3, 1.0f);            // uvScale.v
		AppendSizedString(b3, a_texturePath);
		AppendU8(b3, 3);                // textureClampMode = WRAP_S_WRAP_T
		AppendU8(b3, 0);                // lightingInfluence
		AppendU8(b3, 0);                // envMapMinLOD
		AppendU8(b3, 0);                // unused byte
		AppendF32(b3, 1.0f);            // falloffStartAngle
		AppendF32(b3, 0.0f);            // falloffStopAngle
		AppendF32(b3, 1.0f);            // falloffStartOpacity
		AppendF32(b3, 0.0f);            // falloffStopOpacity
		AppendF32(b3, 1.0f);            // emissiveColor R
		AppendF32(b3, 1.0f);            // emissiveColor G
		AppendF32(b3, 1.0f);            // emissiveColor B
		AppendF32(b3, 1.0f);            // emissiveColor A
		AppendF32(b3, 1.0f);            // emissiveMultiple (baseColorScale)
		AppendF32(b3, 10.0f);           // softFalloffDepth
		AppendSizedString(b3, "");      // greyscaleTexture (empty)

		// Block 4: NiAlphaProperty (15 bytes)
		std::vector<std::uint8_t> b4;
		AppendS32(b4, -1);              // nameIndex
		AppendU32(b4, 0);               // numExtraDataList
		AppendS32(b4, -1);              // controller
		AppendU16(b4, 4109u);           // 0x100D alpha blending + sorter
		AppendU8(b4, 128u);             // threshold

		std::vector<std::uint8_t> nif;
		nif.reserve(1024);

		constexpr std::string_view kHdr = "Gamebryo File Format, Version 20.2.0.7\n";
		nif.insert(nif.end(), kHdr.begin(), kHdr.end());
		AppendU32(nif, 0x14020007u);    // 20.2.0.7
		AppendU8(nif, 1u);              // little-endian
		AppendU32(nif, 12u);            // userVersion
		AppendU32(nif, 5u);             // numBlocks
		AppendU32(nif, 100u);           // userVersion2 (SSE)

		AppendU8(nif, 0u);
		AppendU8(nif, 0u);
		AppendU8(nif, 0u);

		const std::string_view blockTypes[5] = {
			"BSFadeNode",
			"NiBillboardNode",
			"BSTriShape",
			"BSEffectShaderProperty",
			"NiAlphaProperty"
		};
		AppendU16(nif, 5u);
		for (const auto bt : blockTypes) {
			AppendSizedString(nif, bt);
		}
		for (std::uint16_t ti = 0; ti < 5; ++ti) {
			AppendU16(nif, ti);
		}
		AppendU32(nif, static_cast<std::uint32_t>(b0.size()));
		AppendU32(nif, static_cast<std::uint32_t>(b1.size()));
		AppendU32(nif, static_cast<std::uint32_t>(b2.size()));
		AppendU32(nif, static_cast<std::uint32_t>(b3.size()));
		AppendU32(nif, static_cast<std::uint32_t>(b4.size()));

		const std::string_view strings[3] = {
			kLightNodeName,
			"EnbBillboard",
			"EnbEmitterShape"
		};
		std::uint32_t maxStr = 0;
		for (const auto s : strings) {
			maxStr = std::max(maxStr, static_cast<std::uint32_t>(s.size()));
		}
		AppendU32(nif, 3u);
		AppendU32(nif, maxStr);
		for (const auto s : strings) {
			AppendSizedString(nif, s);
		}

		AppendU32(nif, 0u);             // numGroups

		nif.insert(nif.end(), b0.begin(), b0.end());
		nif.insert(nif.end(), b1.begin(), b1.end());
		nif.insert(nif.end(), b2.begin(), b2.end());
		nif.insert(nif.end(), b3.begin(), b3.end());
		nif.insert(nif.end(), b4.begin(), b4.end());

		AppendU32(nif, 1u);
		AppendS32(nif, 0);

		return nif;
	}

	void EnbLightEngine::Initialize()
	{
		EnsureClearTextureWritten();
		const bool pureWritten = EnsureTemplateWritten(kPureTemplateRel, kClearTextureRel);
		if (EnsureTemplateWritten(kDarkTemplateRel, "textures\\black.dds")) {
			std::string regErr;
			ModelSwapEngine::RegisterLooseAsset(kDarkTemplateRel, &regErr);
			RE::BSModelDB::DBTraits::ArgsType args{};
			if (RE::BSModelDB::Demand(kDarkTemplateRel.data(), darkProto_, args) != RE::BSResource::ErrorCode::kNone) {
				darkProto_.reset();
			}
		}
		const bool glowWritten = EnsureTemplateWritten(kGlowTemplateRel, "textures\\effects\\fxglowwhite01dark.dds");

		if (pureWritten) {
			std::string regErr;
			ModelSwapEngine::RegisterLooseAsset(kPureTemplateRel, &regErr);
			RE::BSModelDB::DBTraits::ArgsType args{};
			const auto                        err = RE::BSModelDB::Demand(kPureTemplateRel.data(), pureProto_, args);
			if (err != RE::BSResource::ErrorCode::kNone || !pureProto_) {
				logger::warn("[EnbLightEngine] Failed to preload pure ENB light template (err={}, node={}).",
					static_cast<int>(err), pureProto_ != nullptr);
			}
		}

		if (glowWritten) {
			std::string regErr;
			ModelSwapEngine::RegisterLooseAsset(kGlowTemplateRel, &regErr);
			RE::BSModelDB::DBTraits::ArgsType args{};
			const auto                        err = RE::BSModelDB::Demand(kGlowTemplateRel.data(), glowProto_, args);
			if (err != RE::BSResource::ErrorCode::kNone || !glowProto_) {
				logger::warn("[EnbLightEngine] Failed to preload glow ENB light template (err={}, node={}).",
					static_cast<int>(err), glowProto_ != nullptr);
			}
		}

		templatesReady_ = (pureProto_ != nullptr) && (glowProto_ != nullptr);
		LoadConfig();

		logger::info("[EnbLightEngine] Initialized (templatesReady={}, loadedRules={}).",
			templatesReady_, GetPersistentCount());
	}

	RE::NiPointer<RE::NiAlphaProperty> EnbLightEngine::CloneDefaultAlphaProperty() const
	{
		RE::NiPointer<RE::NiAlphaProperty> result;
		if (!pureProto_) {
			return result;
		}
		RE::NiPointer<RE::NiAVObject> clonedTree{ pureProto_->Clone() };
		if (!clonedTree) {
			return result;
		}
		RE::BSVisit::TraverseScenegraphGeometries(clonedTree.get(), [&](RE::BSGeometry* a_geo) -> RE::BSVisit::BSVisitControl {
			auto* alphaObj = a_geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].get();
			auto* clonedAlpha = alphaObj ? skyrim_cast<RE::NiAlphaProperty*>(alphaObj) : nullptr;
			if (!clonedAlpha) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			clonedAlpha->SetAlphaBlending(true);
			clonedAlpha->SetSrcBlendMode(RE::NiAlphaProperty::AlphaFunction::kSrcAlpha);
			clonedAlpha->SetDestBlendMode(RE::NiAlphaProperty::AlphaFunction::kInvSrcAlpha);
			clonedAlpha->SetAlphaTesting(false);
			clonedAlpha->alphaThreshold = 0;
			result.reset(clonedAlpha);
			return RE::BSVisit::BSVisitControl::kStop;
		});
		return result;
	}

	void EnbLightEngine::RecomputeFastPathLocked()
	{
		hasAnyLight_.store(
			!previewByRef_.empty() || !byRefKey_.empty() || !byBaseKey_.empty() || !byModelKey_.empty(),
			std::memory_order_relaxed);

		bool anyAnim = false;
		bool anyCond = false;
		const auto scanMap = [&](const auto& a_map) {
			for (const auto& [k, rec] : a_map) {
				if (RecordHasAnimatedEmitter(rec)) {
					anyAnim = true;
				}
				if (RecordHasConditionedEmitter(rec)) {
					anyCond = true;
				}
				if (anyAnim && anyCond) {
					break;
				}
			}
		};
		scanMap(previewByRef_);
		if (!anyAnim || !anyCond) {
			scanMap(byRefKey_);
		}
		if (!anyAnim || !anyCond) {
			scanMap(byBaseKey_);
		}
		if (!anyAnim || !anyCond) {
			scanMap(byModelKey_);
		}

		hasAnimated_.store(anyAnim, std::memory_order_relaxed);
		hasConditioned_.store(anyCond, std::memory_order_relaxed);
	}

	std::optional<EnbLightRecord> EnbLightEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		if (!a_ref) {
			return std::nullopt;
		}

		if (const auto it = previewByRef_.find(a_ref->GetFormID()); it != previewByRef_.end()) {
			return it->second;
		}

		const auto refSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref));
		if (!refSpec.empty()) {
			if (const auto it = byRefKey_.find(refSpec); it != byRefKey_.end()) {
				return it->second;
			}
		}

		const auto* base = a_ref->GetBaseObject();
		if (base) {
			const auto baseSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(base));
			if (!baseSpec.empty()) {
				if (const auto it = byBaseKey_.find(baseSpec); it != byBaseKey_.end()) {
					return it->second;
				}
			}
			const auto modelKey = NormalizeModelKey(FormUtils::GetModelPath(base));
			if (!modelKey.empty()) {
				if (const auto it = byModelKey_.find(modelKey); it != byModelKey_.end()) {
					return it->second;
				}
			}
		}

		return std::nullopt;
	}

	bool EnbLightEngine::ShouldAttachToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAnyLight_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && !eff->emitters.empty();
	}

	bool EnbLightEngine::ApplyToRef(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || a_ref->IsDeleted()) {
			return false;
		}
		auto* root3D = a_ref->Get3D();
		auto* rootNode = root3D ? root3D->AsNode() : nullptr;
		if (!rootNode) {
			return false;
		}

		std::optional<EnbLightRecord> effective;
		RE::NiPointer<RE::NiNode>     pureProto;
		RE::NiPointer<RE::NiNode>     glowProto;
		RE::NiPointer<RE::NiNode>     darkProto;
		{
			std::shared_lock lock(mutex_);
			effective = ResolveEffectiveLocked(a_ref);
			pureProto = pureProto_;
			glowProto = glowProto_;
			darkProto = darkProto_ ? darkProto_ : pureProto_;
		}

		const RE::FormID refID = a_ref->GetFormID();
		RE::NiAVObject*  containerObj = FindDirectChildByName(rootNode, kLightNodeName);
		RE::NiNode*      container = containerObj ? containerObj->AsNode() : nullptr;

		if (!effective || !effective->enabled || effective->emitters.empty()) {
			{
				std::unique_lock lock(mutex_);
				trackedAnimRefs_.erase(refID);
				trackedCondRefs_.erase(refID);
			}
			if (containerObj) {
				rootNode->DetachChild(containerObj);
				RE::NiUpdateData ud{};
				ud.flags = RE::NiUpdateData::Flag::kDirty;
				rootNode->Update(ud);
				return true;
			}
			return false;
		}

		if (!pureProto || !glowProto) {
			return false;
		}

		if (!container) {
			container = RE::NiNode::Create();
			if (!container) {
				return false;
			}
			container->name = kLightNodeName;
			rootNode->AttachChild(container, true);
		}

		// Remove stale/surplus emitter children beyond current emitter count
		std::vector<RE::NiAVObject*> toDetach;
		for (const auto& childPtr : container->GetChildren()) {
			if (!childPtr) {
				continue;
			}
			const char* nm = childPtr->name.c_str();
			if (!nm || !std::string_view(nm).starts_with(kEmitterPrefix)) {
				toDetach.push_back(childPtr.get());
				continue;
			}
			const std::string_view tail = std::string_view(nm).substr(kEmitterPrefix.size());
			std::size_t            parsedIdx = static_cast<std::size_t>(-1);
			const auto [ptr, ec] = std::from_chars(tail.data(), tail.data() + tail.size(), parsedIdx);
			if (ec != std::errc() || ptr != tail.data() + tail.size() || parsedIdx >= effective->emitters.size()) {
				toDetach.push_back(childPtr.get());
			}
		}
		for (auto* stale : toDetach) {
			container->DetachChild(stale);
		}

		for (std::size_t i = 0; i < effective->emitters.size(); ++i) {
			const auto&            em = effective->emitters[i];
			const std::string      childName = std::format("{}{}", kEmitterPrefix, i);
			const std::string_view wantStyleTag = StyleTag(em.style);
			RE::NiNode*            proto = em.style == LightStyle::GlowAndLight ? glowProto.get() :
			                               (em.style == LightStyle::Darkness ? darkProto.get() : pureProto.get());

			RE::NiAVObject* existingObj = FindDirectChildByName(container, childName);
			RE::NiNode*     emitterNode = existingObj ? existingObj->AsNode() : nullptr;

			if (emitterNode && FindDirectChildByName(emitterNode, wantStyleTag) == nullptr) {
				container->DetachChild(emitterNode);
				emitterNode = nullptr;
			}

			if (!emitterNode) {
				RE::NiAVObject* clonedRaw = proto->Clone();
				emitterNode = clonedRaw ? clonedRaw->AsNode() : nullptr;
				if (!emitterNode) {
					continue;
				}
				emitterNode->name = childName;
				if (auto& ch = emitterNode->GetChildren(); !ch.empty() && ch[0]) {
					ch[0]->name = wantStyleTag;
				}
				container->AttachChild(emitterNode, true);
			}

			const bool condOk = em.enabled && EvaluateCondition(em.condition, a_ref);
			ApplyEmitterBaseState(emitterNode, em, condOk);
		}

		{
			std::unique_lock lock(mutex_);
			if (RecordHasAnimatedEmitter(*effective)) {
				trackedAnimRefs_.insert(refID);
			} else {
				trackedAnimRefs_.erase(refID);
			}
			if (RecordHasConditionedEmitter(*effective)) {
				trackedCondRefs_.insert(refID);
			} else {
				trackedCondRefs_.erase(refID);
			}
		}

		RE::NiUpdateData ud{};
		ud.flags = RE::NiUpdateData::Flag::kDirty;
		rootNode->Update(ud);
		return true;
	}

	bool EnbLightEngine::ApplyToHandle(RE::ObjectRefHandle a_handle)
	{
		auto  refPtr = a_handle.get();
		auto* ref = refPtr.get();
		return ref ? ApplyToRef(ref) : false;
	}

	void EnbLightEngine::OnAnimationTick(float a_elapsedSec)
	{
		std::vector<RE::FormID> refs;
		{
			std::shared_lock lock(mutex_);
			if (trackedAnimRefs_.empty()) {
				return;
			}
			refs.assign(trackedAnimRefs_.begin(), trackedAnimRefs_.end());
		}

		std::vector<RE::FormID> deadRefs;
		for (const auto refID : refs) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID);
			auto* root3D = ref ? ref->Get3D() : nullptr;
			auto* rootNode = root3D ? root3D->AsNode() : nullptr;
			if (!ref || !rootNode) {
				continue;
			}

			RE::NiAVObject* containerObj = FindDirectChildByName(rootNode, kLightNodeName);
			RE::NiNode*     container = containerObj ? containerObj->AsNode() : nullptr;
			if (!container) {
				continue;
			}

			std::optional<EnbLightRecord> eff;
			{
				std::shared_lock lock(mutex_);
				eff = ResolveEffectiveLocked(ref);
			}
			if (!eff || !eff->enabled) {
				deadRefs.push_back(refID);
				continue;
			}

			bool touchedPos = false;
			for (std::size_t i = 0; i < eff->emitters.size(); ++i) {
				const auto& em = eff->emitters[i];
				if (!em.enabled || em.animMode == LightAnimMode::Static) {
					continue;
				}
				const std::string childName = std::format("{}{}", kEmitterPrefix, i);
				RE::NiAVObject*   emObj = FindDirectChildByName(container, childName);
				RE::NiNode*       emNode = emObj ? emObj->AsNode() : nullptr;
				if (!emNode || emNode->GetAppCulled()) {
					continue;
				}

				const float phase = static_cast<float>((refID & 0xFFu) * 0.37f + i * 1.91f);
				const float t = a_elapsedSec * std::max(0.1f, em.animSpeed) + phase;

				float r = em.colorR;
				float g = em.colorG;
				float b = em.colorB;
				float inten = em.intensity;

				if (em.animMode == LightAnimMode::Flicker) {
					const float wave =
						0.58f * std::sinf(t * 6.1f) +
						0.28f * std::sinf(t * 14.3f + 1.1f) +
						0.14f * std::sinf(t * 29.7f + 2.4f);
					const float factor = std::clamp(1.0f + wave * em.animAmplitude, 0.05f, 3.0f);
					inten *= factor;
					if (em.flickerJitter > 0.001f) {
						emNode->local.translate.x = em.offsetX + em.flickerJitter * std::sinf(t * 11.3f);
						emNode->local.translate.y = em.offsetY + em.flickerJitter * std::cosf(t * 9.7f);
						emNode->local.translate.z = em.offsetZ + 0.5f * em.flickerJitter * std::sinf(t * 15.1f);
						touchedPos = true;
					}
				} else if (em.animMode == LightAnimMode::Pulse) {
					const float s = 0.5f + 0.5f * std::sinf(t * 2.0f);
					const float minF = std::max(0.05f, 1.0f - em.animAmplitude);
					const float maxF = 1.0f + em.animAmplitude * 0.5f;
					inten *= (minF + (maxF - minF) * s);
				} else if (em.animMode == LightAnimMode::ColorCycle) {
					const float s = 0.5f + 0.5f * std::sinf(t * 1.5f);
					r = em.colorR + (em.color2R - em.colorR) * s;
					g = em.colorG + (em.color2G - em.colorG) * s;
					b = em.colorB + (em.color2B - em.colorB) * s;
				}

				SetEmitterMaterialColor(emNode, r, g, b, inten);
			}

			if (touchedPos) {
				RE::NiUpdateData ud{};
				ud.flags = RE::NiUpdateData::Flag::kDirty;
				container->Update(ud);
			}
		}

		if (!deadRefs.empty()) {
			std::unique_lock lock(mutex_);
			for (const auto id : deadRefs) {
				trackedAnimRefs_.erase(id);
			}
		}
	}

	void EnbLightEngine::OnConditionTick()
	{
		if (!hasConditioned_.load(std::memory_order_relaxed)) {
			return;
		}
		std::vector<RE::FormID> refs;
		{
			std::shared_lock lock(mutex_);
			refs.assign(trackedCondRefs_.begin(), trackedCondRefs_.end());
		}
		for (const auto refID : refs) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID);
			auto* root3D = ref ? ref->Get3D() : nullptr;
			auto* rootNode = root3D ? root3D->AsNode() : nullptr;
			if (!ref || !rootNode) {
				continue;
			}
			RE::NiAVObject* containerObj = FindDirectChildByName(rootNode, kLightNodeName);
			RE::NiNode*     container = containerObj ? containerObj->AsNode() : nullptr;
			if (!container) {
				continue;
			}
			std::optional<EnbLightRecord> eff;
			{
				std::shared_lock lock(mutex_);
				eff = ResolveEffectiveLocked(ref);
			}
			if (!eff) {
				continue;
			}
			for (std::size_t i = 0; i < eff->emitters.size(); ++i) {
				const auto& em = eff->emitters[i];
				if (em.condition.IsUnconditional()) {
					continue;
				}
				const std::string childName = std::format("{}{}", kEmitterPrefix, i);
				if (auto* emObj = FindDirectChildByName(container, childName); emObj) {
					const bool wantVisible = eff->enabled && em.enabled && EvaluateCondition(em.condition, ref);
					if (emObj->GetAppCulled() == wantVisible) {
						emObj->SetAppCulled(!wantVisible);
					}
				}
			}
		}
	}

	void EnbLightEngine::ClearTrackedRefs()
	{
		std::unique_lock lock(mutex_);
		auditionRefID_ = 0;
		auditionPresetName_.clear();
		trackedAnimRefs_.clear();
		trackedCondRefs_.clear();
	}

	bool EnbLightEngine::ShowAuditionEmitter(RE::TESObjectREFR* a_ref, std::string_view a_label, const EnbEmitter& a_emitter)
	{
		if (!a_ref || a_label.empty()) {
			StopAudition();
			return false;
		}
		auto* root3D = a_ref->Get3D();
		auto* rootNode = root3D ? root3D->AsNode() : nullptr;
		if (!rootNode) {
			return false;
		}

		RE::NiPointer<RE::NiNode> proto;
		{
			std::shared_lock lock(mutex_);
			if (auditionRefID_ == a_ref->GetFormID() && auditionPresetName_ == a_label &&
				FindDirectChildByName(rootNode, kAuditionNodeName) != nullptr) {
				lock.unlock();
				StopAudition();
				return false;
			}
			proto = (a_emitter.style == LightStyle::GlowAndLight) ? glowProto_ :
			        (a_emitter.style == LightStyle::Darkness && darkProto_ ? darkProto_ : pureProto_);
		}
		if (!proto) {
			return false;
		}

		StopAudition();

		RE::NiAVObject* clonedRaw = proto->Clone();
		RE::NiNode*     audNode = clonedRaw ? clonedRaw->AsNode() : nullptr;
		if (!audNode) {
			return false;
		}
		audNode->name = kAuditionNodeName;
		rootNode->AttachChild(audNode, true);
		ApplyEmitterBaseState(audNode, a_emitter, true);

		RE::NiUpdateData ud{};
		ud.flags = RE::NiUpdateData::Flag::kDirty;
		rootNode->Update(ud);

		{
			std::unique_lock lock(mutex_);
			auditionRefID_ = a_ref->GetFormID();
			auditionPresetName_ = std::string(a_label);
		}
		return true;
	}

	void EnbLightEngine::StopAudition()
	{
		RE::FormID prevID = 0;
		{
			std::unique_lock lock(mutex_);
			prevID = auditionRefID_;
			auditionRefID_ = 0;
			auditionPresetName_.clear();
		}
		if (prevID == 0) {
			return;
		}
		auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(prevID);
		auto* root3D = ref ? ref->Get3D() : nullptr;
		auto* rootNode = root3D ? root3D->AsNode() : nullptr;
		if (!rootNode) {
			return;
		}
		if (auto* audObj = FindDirectChildByName(rootNode, kAuditionNodeName); audObj) {
			rootNode->DetachChild(audObj);
			RE::NiUpdateData ud{};
			ud.flags = RE::NiUpdateData::Flag::kDirty;
			rootNode->Update(ud);
		}
	}

	std::string EnbLightEngine::GetAuditionPresetName() const
	{
		std::shared_lock lock(mutex_);
		return auditionPresetName_;
	}

	void EnbLightEngine::RefreshAllLoaded()
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		std::size_t applied = 0;
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (a_ref && a_ref->Get3D() && ApplyToRef(a_ref)) {
				++applied;
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (applied > 0) {
			logger::info("[EnbLightEngine] RefreshAllLoaded: updated {} light node(s).", applied);
		}
	}

	void EnbLightEngine::RefreshMatchingLoaded(LightScope a_scope, std::string_view a_key, RE::FormID a_formID)
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		const std::string normKey = a_scope == LightScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (a_ref && a_ref->Get3D() && RefMatchesRule(a_ref, a_scope, normKey, a_formID)) {
				ApplyToRef(a_ref);
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
	}

	void EnbLightEngine::SetPreviewLight(RE::FormID a_refID, const EnbLightRecord& a_record)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lock(mutex_);
		previewByRef_[a_refID] = a_record;
		RecomputeFastPathLocked();
	}

	void EnbLightEngine::ClearPreviewLight(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void EnbLightEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<EnbLightRecord> EnbLightEngine::GetPreviewLight(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	bool EnbLightEngine::SaveRecord(const EnbLightRecord& a_record, std::string& a_outMessage)
	{
		EnbLightRecord normalized = a_record;
		normalized.key = normalized.scope == LightScope::ModelPath ?
							 NormalizeModelKey(normalized.key) :
							 NormalizeSpecKey(normalized.key);
		if (normalized.key.empty()) {
			a_outMessage = "Light rule key is empty.";
			return false;
		}
		if (normalized.scope != LightScope::ModelPath && normalized.formID == 0) {
			normalized.formID = FormUtils::ResolveFormSpec(normalized.key);
		}
		if (normalized.emitters.empty()) {
			return RemoveRecord(normalized.scope, normalized.key, a_outMessage);
		}

		{
			std::unique_lock lock(mutex_);
			switch (normalized.scope) {
			case LightScope::Reference:
				byRefKey_[normalized.key] = normalized;
				break;
			case LightScope::BaseForm:
				byBaseKey_[normalized.key] = normalized;
				break;
			case LightScope::ModelPath:
				byModelKey_[normalized.key] = normalized;
				break;
			}
			RecomputeFastPathLocked();
		}

		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved ENB light ({}, {} emitter(s)) for '{}' to {}",
			ScopeToString(normalized.scope),
			normalized.emitters.size(),
			normalized.key,
			FormUtils::PathToUtf8(GetConfigFilePath()));
		logger::info("[EnbLightEngine] {}", a_outMessage);
		return true;
	}

	bool EnbLightEngine::RemoveRecord(LightScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == LightScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;

		{
			std::unique_lock lock(mutex_);
			switch (a_scope) {
			case LightScope::Reference:
				removed = byRefKey_.erase(normKey) > 0;
				break;
			case LightScope::BaseForm:
				removed = byBaseKey_.erase(normKey) > 0;
				break;
			case LightScope::ModelPath:
				removed = byModelKey_.erase(normKey) > 0;
				break;
			}
			RecomputeFastPathLocked();
		}

		if (!removed) {
			a_outMessage = std::format("No saved ENB light rule for '{}' ({}).", normKey, ScopeToString(a_scope));
			return false;
		}

		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Removed ENB light rule '{}' ({}).", normKey, ScopeToString(a_scope));
		logger::info("[EnbLightEngine] {}", a_outMessage);
		return true;
	}

	std::optional<EnbLightRecord> EnbLightEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<EnbLightRecord> EnbLightEngine::FindPersistentRecord(LightScope a_scope, std::string_view a_key) const
	{
		const std::string normKey = a_scope == LightScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		std::shared_lock  lock(mutex_);
		switch (a_scope) {
		case LightScope::Reference:
			if (const auto it = byRefKey_.find(normKey); it != byRefKey_.end()) {
				return it->second;
			}
			break;
		case LightScope::BaseForm:
			if (const auto it = byBaseKey_.find(normKey); it != byBaseKey_.end()) {
				return it->second;
			}
			break;
		case LightScope::ModelPath:
			if (const auto it = byModelKey_.find(normKey); it != byModelKey_.end()) {
				return it->second;
			}
			break;
		}
		return std::nullopt;
	}

	std::vector<EnbLightRecord> EnbLightEngine::GetAllRecords() const
	{
		std::vector<EnbLightRecord> out;
		{
			std::shared_lock lock(mutex_);
			out.reserve(byRefKey_.size() + byBaseKey_.size() + byModelKey_.size());
			for (const auto& [k, rec] : byRefKey_) {
				out.push_back(rec);
			}
			for (const auto& [k, rec] : byBaseKey_) {
				out.push_back(rec);
			}
			for (const auto& [k, rec] : byModelKey_) {
				out.push_back(rec);
			}
		}
		std::ranges::sort(out, [](const EnbLightRecord& a, const EnbLightRecord& b) {
			if (a.scope != b.scope) {
				return static_cast<int>(a.scope) < static_cast<int>(b.scope);
			}
			return a.key < b.key;
		});
		return out;
	}

	std::size_t EnbLightEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return byRefKey_.size() + byBaseKey_.size() + byModelKey_.size();
	}

	bool EnbLightEngine::LoadConfig()
	{
		const auto      path = GetConfigFilePath();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			return true;
		}

		std::ifstream ifs(path);
		if (!ifs) {
			logger::warn("[EnbLightEngine] Failed to open '{}'.", FormUtils::PathToUtf8(path));
			return false;
		}

		try {
			nlohmann::json j;
			ifs >> j;
			if (!j.is_object() || !j.contains("lights") || !j["lights"].is_array()) {
				logger::warn("[EnbLightEngine] Unexpected JSON layout in '{}'.", FormUtils::PathToUtf8(path));
				return false;
			}

			std::unordered_map<std::string, EnbLightRecord> newRef;
			std::unordered_map<std::string, EnbLightRecord> newBase;
			std::unordered_map<std::string, EnbLightRecord> newModel;
			std::size_t                                     loaded = 0;
			std::size_t                                     skipped = 0;

			for (const auto& item : j["lights"]) {
				if (!item.is_object()) {
					++skipped;
					continue;
				}
				const auto scopeOpt = ScopeFromString(item.value("scope", "reference"));
				if (!scopeOpt) {
					++skipped;
					continue;
				}
				EnbLightRecord rec;
				rec.scope = *scopeOpt;
				rec.key = item.value("key", std::string{});
				rec.key = rec.scope == LightScope::ModelPath ? NormalizeModelKey(rec.key) : NormalizeSpecKey(rec.key);
				if (rec.key.empty()) {
					++skipped;
					continue;
				}
				if (rec.scope != LightScope::ModelPath) {
					rec.formID = FormUtils::ResolveFormSpec(rec.key);
					if (rec.formID == 0) {
						logger::warn("[EnbLightEngine] Skipping light rule '{}' (form not loaded).", rec.key);
						++skipped;
						continue;
					}
				}
				rec.displayName = item.value("displayName", rec.key);
				rec.enabled = item.value("enabled", true);

				if (item.contains("emitters") && item["emitters"].is_array()) {
					std::size_t idx = 0;
					for (const auto& ej : item["emitters"]) {
						if (ej.is_object()) {
							rec.emitters.push_back(ParseEmitterJson(ej, idx++));
						}
					}
				} else {
					// v1.5.0 legacy flat light object
					rec.emitters.push_back(ParseEmitterJson(item, 0));
				}

				if (rec.emitters.empty()) {
					++skipped;
					continue;
				}

				switch (rec.scope) {
				case LightScope::Reference:
					newRef[rec.key] = std::move(rec);
					break;
				case LightScope::BaseForm:
					newBase[rec.key] = std::move(rec);
					break;
				case LightScope::ModelPath:
					newModel[rec.key] = std::move(rec);
					break;
				}
				++loaded;
			}

			{
				std::unique_lock lock(mutex_);
				byRefKey_ = std::move(newRef);
				byBaseKey_ = std::move(newBase);
				byModelKey_ = std::move(newModel);
				RecomputeFastPathLocked();
			}
			logger::info("[EnbLightEngine] Loaded '{}': {} active light rule(s), {} skipped.",
				FormUtils::PathToUtf8(path), loaded, skipped);
			return true;
		} catch (const std::exception& e) {
			logger::error("[EnbLightEngine] JSON parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			return false;
		}
	}

	bool EnbLightEngine::SaveConfig(std::string& a_outMessage)
	{
		const auto     all = GetAllRecords();
		nlohmann::json root;
		root["version"] = 2;
		root["lights"] = nlohmann::json::array();

		for (const auto& rec : all) {
			nlohmann::json item;
			item["scope"] = ScopeToString(rec.scope);
			item["key"] = rec.key;
			item["displayName"] = rec.displayName;
			item["enabled"] = rec.enabled;
			item["emitters"] = nlohmann::json::array();
			for (const auto& em : rec.emitters) {
				item["emitters"].push_back(SerializeEmitterJson(em));
			}
			root["lights"].push_back(std::move(item));
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetBackupDir(),
			"Krypton_Lights",
			root.dump(2),
			a_outMessage);
	}
}
