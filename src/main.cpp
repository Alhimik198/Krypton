#include "PCH.h"
#include "Core/MainTask.h"
#include "API/SpfBridge.h"
#include "Core/DataPlace.h"
#include "Core/SaveGuard.h"

#include "KryptonVersion.h"

#include "Assets/BsaIndex.h"
#include "Building/BuildMode.h"
#include "Building/BuildOutput.h"
#include "Building/Favorites.h"
#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Assets/EffectLibrary.h"
#include "Assets/MeshVariantResolver.h"
#include "BOS/BOSConfigParser.h"
#include "BOS/BOSRuntimeTracker.h"
#include "Frameworks/FrameworkRules.h"
#include "MO2/ModIndex.h"
#include "Preview/PreviewSession.h"
#include "Runtime/BookmarkManager.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/ModelSwapEngine.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "UI/HotkeyManager.h"
#include "UI/OverlayRenderer.h"
#include "UI/Settings.h"
#include "Vision/VisionConfig.h"
#include "Utils/FormUtils.h"
#include "Items/ItemForge.h"
#include "Core/DoorPathGuard.h"

#include <cstdlib>

namespace
{
	void InitializeLog()
	{
		try {
			auto path = logger::log_directory();
			if (!path) {
				return;
			}

			// Keep the logs of the two previous game starts (Krypton.1.log, Krypton.2.log): a bug seen
			// last time is not lost when the game is started again to look at it.
			{
				const auto      dir = *path;
				std::error_code ec;
				std::filesystem::remove(dir / "Krypton.2.log", ec);
				std::filesystem::rename(dir / "Krypton.1.log", dir / "Krypton.2.log", ec);
				std::filesystem::rename(dir / "Krypton.log", dir / "Krypton.1.log", ec);
			}
			*path /= "Krypton.log"sv;
			auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(Krypton::FormUtils::PathToUtf8(*path), true);
			auto log = std::make_shared<spdlog::logger>("global log"s, std::move(sink));

			log->set_level(spdlog::level::info);
			log->flush_on(spdlog::level::info);

			spdlog::set_default_logger(std::move(log));
			spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] [%t] %v"s);
		} catch (...) {
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		Krypton::Preview::PreviewSession::GetSingleton()->OnGameRevertOrLoad();
		Krypton::Building::PlacementStore::GetSingleton()->OnRevert();
	}

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		Krypton::Preview::PreviewSession::GetSingleton()->OnGameSave();
		Krypton::Building::PlacementStore::GetSingleton()->OnSave(a_intfc);
	}

	void OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type == 'PLAC') {
				Krypton::Building::PlacementStore::GetSingleton()->OnLoad(a_intfc, version, length);
			} else if (type == 'PLSP') {
				Krypton::Building::PlacementStore::GetSingleton()->OnLoadSpots(a_intfc, version);
			}
		}
	}

	void MessageHandler(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}

		try {
			switch (a_msg->type) {
			case SKSE::MessagingInterface::kPostLoad:
				logger::info("[Lifecycle] kPostLoad received (BOS hooks install in this phase).");
				break;

			case SKSE::MessagingInterface::kPostPostLoad:
				logger::info("[Lifecycle] kPostPostLoad received — installing outer BOS runtime tracker & input hooks...");
				Krypton::BOS::BOSRuntimeTracker::GetSingleton()->InstallHooks();
				Krypton::Runtime::ModelSwapEngine::GetSingleton()->InstallHooks();
				Krypton::Core::DoorPathGuard::Install();  // game bug: pathing threads race on a door's cached location
				Krypton::UI::HotkeyManager::GetSingleton()->Install();
				break;

			case SKSE::MessagingInterface::kDataLoaded:
				// Every other plugin has installed its hooks by now, so this is the
				// moment to check nobody overwrote our vtable slot.
				Krypton::Runtime::ModelSwapEngine::GetSingleton()->VerifyHooks();
				logger::info("[Lifecycle] kDataLoaded received — scanning *_SWAP.ini & installing D3D11 overlay...");
				Krypton::BOS::BOSRuntimeTracker::GetSingleton()->LogSummary();
				logger::info("[Lifecycle] Step 1/4: Loading BOS *_SWAP.ini configs...");
				Krypton::BOS::BOSConfigParser::GetSingleton()->LoadAll("Data");
				logger::info("[Lifecycle] Step 2/4: Resolving the MO2 build layout (mod overwrite order & BSAs)...");
				Krypton::MO2::ModIndex::GetSingleton()->Initialize();
				Krypton::Assets::MeshVariantResolver::CleanupPreviewFiles();
				logger::info("[Lifecycle] Step 3/6: Loading saved asset (mesh) overrides...");
				Krypton::Runtime::ModelSwapEngine::GetSingleton()->LoadPatchFile();
				logger::info("[Lifecycle] Step 4/6: Initializing Object FX & Effect Library...");
				Krypton::Assets::EffectLibrary::GetSingleton()->Initialize();
				Krypton::Runtime::EnbLightEngine::GetSingleton()->Initialize();
				Krypton::Runtime::VfxAttachEngine::GetSingleton()->Initialize();
				Krypton::Runtime::MaterialOverrideEngine::GetSingleton()->Initialize();
				Krypton::Runtime::EffectShaderEngine::GetSingleton()->Initialize();
				Krypton::Runtime::SoundAttachEngine::GetSingleton()->Initialize();
				Krypton::Runtime::TransformOverrideEngine::GetSingleton()->Initialize();
				Krypton::Runtime::BookmarkManager::GetSingleton()->Initialize();
				Krypton::Items::ItemForge::GetSingleton()->LoadRules();     // only read: projects ask for them
				Krypton::Building::PlacementStore::GetSingleton()->Load();  // objects placed in build mode
				Krypton::Building::ProjectRules::LoadMods();                // rules of exported projects that are on
				Krypton::Building::PlacementStore::GetSingleton()->RescanPlacedRules();
				Krypton::Building::PlacementStore::GetSingleton()->DropOrphanRules();
				Krypton::Building::PlacementStore::GetSingleton()->InstallCellEvents();
				Krypton::Building::Favorites::GetSingleton()->Load();
				Krypton::Items::ItemForge::GetSingleton()->OnDataLoaded();  // item stats, clones, loot lists, recipes
				Krypton::Frameworks::FrameworkRules::GetSingleton()->LoadAsync();  // SPID / KID / SkyPatcher... configs, worker thread
				Krypton::UI::Settings::GetSingleton()->ApplyLanguage();
				Krypton::Vision::VisionConfig::GetSingleton()->Load();
				logger::info("[Lifecycle] Step 5/6: Activating the overlay (hook installed at plugin load)...");
				Krypton::UI::OverlayRenderer::GetSingleton()->Install();  // no-op if already hooked
				Krypton::UI::OverlayRenderer::GetSingleton()->Activate();
				Krypton::API::SpfBridge::Request();  // commands for The Elder Python Scrolls, if it is there
				logger::info("[Lifecycle] Companion DLLs (kDataLoaded): po3_BaseObjectSwapper={}, po3_Tweaks={}",
					::GetModuleHandleW(L"po3_BaseObjectSwapper.dll") != nullptr,
					::GetModuleHandleW(L"po3_Tweaks.dll") != nullptr);

				if (auto* console = RE::ConsoleLog::GetSingleton(); console) {
					const auto toggleName = Krypton::UI::HotkeyManager::GetSingleton()->GetToggleKeyName();
					console->Print(std::format("[Krypton] Runtime Editor v{} ready — press {} to toggle panel and pick objects with mouse",
						KRYPTON_VERSION_STRING, toggleName).c_str());
					const auto* index = Krypton::MO2::ModIndex::GetSingleton();
					const auto* bsa = Krypton::Assets::BsaIndex::GetSingleton();
					console->Print(std::format("[Krypton] MO2: {} mods | BSAs: {} ({} NIFs) | Lights:{} VFX:{} Mat:{} Shaders:{} Sounds:{} Trans:{}",
						index->GetModCount(),
						bsa->GetArchiveCount(),
						bsa->GetIndexedNifCount(),
						Krypton::Runtime::EnbLightEngine::GetSingleton()->GetPersistentCount(),
						Krypton::Runtime::VfxAttachEngine::GetSingleton()->GetPersistentCount(),
						Krypton::Runtime::MaterialOverrideEngine::GetSingleton()->GetPersistentCount(),
						Krypton::Runtime::EffectShaderEngine::GetSingleton()->GetPersistentCount(),
						Krypton::Runtime::SoundAttachEngine::GetSingleton()->GetPersistentCount(),
						Krypton::Runtime::TransformOverrideEngine::GetSingleton()->GetPersistentCount())
									   .c_str());
				}
				logger::info("[Lifecycle] Krypton initialization complete (INI files={}, Rules={}, BOSHook={}, ModelHook={}, "
							 "MeshOverrides={}, Lights={}, VFX={}, Materials={}, Shaders={}, Sounds={}, Transforms={}, MO2Mods={}, BSAs={}, BsaNIFs={}, InputHook={}, D3D11Hook={}).",
					Krypton::BOS::BOSConfigParser::GetSingleton()->GetIniCount(),
					Krypton::BOS::BOSConfigParser::GetSingleton()->GetRuleCount(),
					Krypton::BOS::BOSRuntimeTracker::GetSingleton()->AreHooksInstalled(),
					Krypton::Runtime::ModelSwapEngine::GetSingleton()->AreHooksInstalled(),
					Krypton::Runtime::ModelSwapEngine::GetSingleton()->GetPersistentCount(),
					Krypton::Runtime::EnbLightEngine::GetSingleton()->GetPersistentCount(),
					Krypton::Runtime::VfxAttachEngine::GetSingleton()->GetPersistentCount(),
					Krypton::Runtime::MaterialOverrideEngine::GetSingleton()->GetPersistentCount(),
					Krypton::Runtime::EffectShaderEngine::GetSingleton()->GetPersistentCount(),
					Krypton::Runtime::SoundAttachEngine::GetSingleton()->GetPersistentCount(),
					Krypton::Runtime::TransformOverrideEngine::GetSingleton()->GetPersistentCount(),
					Krypton::MO2::ModIndex::GetSingleton()->GetModCount(),
					Krypton::Assets::BsaIndex::GetSingleton()->GetArchiveCount(),
					Krypton::Assets::BsaIndex::GetSingleton()->GetIndexedNifCount(),
					Krypton::UI::HotkeyManager::GetSingleton()->IsInstalled(),
					Krypton::UI::OverlayRenderer::GetSingleton()->IsInstalled());
				break;

			case SKSE::MessagingInterface::kSaveGame:
				// Sent before the game serializes: drop Krypton's change data so edits never get baked
				// into the save (they are re-applied from the rule files on every load).
				Krypton::Core::SaveGuard::OnBeforeSave();
				break;

			case SKSE::MessagingInterface::kPreLoadGame:
			case SKSE::MessagingInterface::kNewGame:
				Krypton::Building::PlacementStore::GetSingleton()->SetReady(a_msg->type == SKSE::MessagingInterface::kNewGame);
				Krypton::Core::DataPlace::FinishLate();  // Base Object Swapper has read its files by now
				Krypton::Building::PlacementStore::GetSingleton()->SettleExports();
				Krypton::Building::PlacementStore::GetSingleton()->KeepEdits();
				logger::info("[Lifecycle] Game load/new game started — clearing active preview session.");
				Krypton::Preview::PreviewSession::GetSingleton()->OnGameRevertOrLoad();
				Krypton::Building::BuildMode::GetSingleton()->OnGameLoad();
				break;

			case SKSE::MessagingInterface::kPostLoadGame:
				logger::info("[Lifecycle] kPostLoadGame received.");
				Krypton::BOS::BOSRuntimeTracker::GetSingleton()->LogSummary();
				Krypton::Core::QueueMainTask([]() {
					Krypton::Core::SaveGuard::ReapplyDeletes();
					Krypton::Runtime::TransformOverrideEngine::GetSingleton()->RefreshAllLoaded();
					Krypton::Runtime::MaterialOverrideEngine::GetSingleton()->RefreshAllLoaded();
					Krypton::Runtime::EnbLightEngine::GetSingleton()->RefreshAllLoaded();
					Krypton::Runtime::VfxAttachEngine::GetSingleton()->RefreshAllLoaded();
					Krypton::Runtime::EffectShaderEngine::GetSingleton()->RefreshAllLoaded();
					Krypton::Runtime::SoundAttachEngine::GetSingleton()->RefreshAllLoaded();
					Krypton::Building::PlacementStore::GetSingleton()->SetReady(true);
					Krypton::Building::PlacementStore::GetSingleton()->SyncLoaded();
				});
				break;

			default:
				break;
			}
		} catch (const std::exception& e) {
			logger::error("[Lifecycle] Exception in MessageHandler (type={}): {}", a_msg->type, e.what());
		} catch (...) {
			logger::error("[Lifecycle] Unknown exception in MessageHandler (type={})", a_msg->type);
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	InitializeLog();

	const auto runtimeVer = a_skse ? a_skse->RuntimeVersion() : REL::Version{};
	const auto skseVer = a_skse ? a_skse->SKSEVersion() : 0;

	logger::info("============================================================");
	logger::info("Krypton — Runtime Editor v{} starting...", KRYPTON_VERSION_STRING);
	logger::info("Skyrim Runtime: {} | SKSE Version: 0x{:08X}", runtimeVer.string(), skseVer);
	logger::info("Companion DLLs: po3_BaseObjectSwapper={}, po3_Tweaks={}",
		::GetModuleHandleW(L"po3_BaseObjectSwapper.dll") != nullptr,
		::GetModuleHandleW(L"po3_Tweaks.dll") != nullptr);
	logger::info("============================================================");

	std::atexit([]() {
		// Runs during process teardown, when the MO2 VFS or the logger may already be gone.
		try {
			Krypton::Assets::MeshVariantResolver::CleanupPreviewFiles();
		} catch (...) {
		}
	});

	SKSE::Init(a_skse, { .log = false });  // Krypton.log is opened above by InitializeLog()
	{
		auto [mods, overwrite] = Krypton::MO2::ModIndex::PeekFolders();
		Krypton::Core::DataPlace::Init({ std::move(mods), std::move(overwrite), "Data",
			[](const std::filesystem::path& a_rel) { return Krypton::Building::Output::RealPath(std::filesystem::path{ "Data" } / a_rel); } });
	}
	Krypton::Assets::MeshVariantResolver::DropSessionCopies();
	Krypton::Building::ApplyPendingPlugins();  // plugins rewritten while the game had them loaded
	SKSE::AllocTrampoline(256);  // ProcessInputQueue + Renderer::End call hooks
	// Overlay hook now (not at kDataLoaded): hooks on the same call chain run in reverse install
	// order, so installing before other plugins makes Krypton draw above their HUDs.
	Krypton::UI::OverlayRenderer::GetSingleton()->Install();

	if (const auto* ser = SKSE::GetSerializationInterface(); ser) {
		ser->SetUniqueID('KRYP');
		ser->SetRevertCallback(OnRevert);
		ser->SetSaveCallback(OnSave);
		ser->SetLoadCallback(OnLoad);
		logger::info("[Lifecycle] Registered SKSE serialization callbacks (UID='KRYP').");
	}

	const auto* messaging = SKSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(MessageHandler)) {
		logger::error("[Lifecycle] Failed to register SKSE messaging listener.");
		return false;
	}

	if (!messaging->RegisterListener(nullptr, Krypton::API::SpfBridge::OnMessage)) {  // answers of other plugins
		logger::warn("[SPF] Messages of other plugins cannot be heard; no commands for The Elder Python Scrolls.");
	}

	logger::info("[Lifecycle] Krypton registered successfully.");
	return true;
}
