# Отчёт аудита совместимости `Krypton` с Skyrim AE 1.6.1170 и `dMenu`

> **Отчёт устарел (пометка от 2026-12-28).** Он описывает сборку до перехода на alandtse. В нынешнем коде уже есть: CommonLibSSE-NG от alandtse, `GetRendererDataSingleton`, адреса для AE и проверка места вызова перед установкой перехватов. Выводы о несовместимости ниже к текущей версии не относятся.

> **Статус документа:** только отчёт об исследовании. Исходный код, система сборки и конфигурации проекта не изменялись.  
> **Проверенная версия проекта:** `Krypton v1.10.0` ([Krypton.dll](file:///D:/SKSE_dev/Krypton/build/Release/Krypton.dll), `3 469 312` байт)  
> **Эталоны бинарной сверки:** `SkyrimSE.exe 1.5.97.0` (`version-1-5-97-0.bin`) и `SkyrimSE.exe 1.6.1170.0` (`versionlib-1-6-1170-0.bin`), `dmenu.dll v1.0.0.0`, донор `CommonLibSSE-NG-alandtse` (`v16.12.0`).

---

## 1. Итоговый вердикт

| Критерий | Статус | Причина |
|---|---|---|
| **Совместимость с Skyrim AE `1.6.1170`** | **НЕ СОВМЕСТИМ (CTD, порча `ControlMap` и отключённая loose-регистрация мешей)** | Устаревший `../donors/CommonLibSSE-NG` (`b93280e`), сдвиги структур `RE::TES` и `RE::ControlMap` в `1.6.1130+`, отсутствие AE ID в `ModelSwapEngine::RegisterLooseAsset`, удалённый `RE::Offset::TESObjectREFR::MoveTo`. |
| **Заголовок `SKSEPlugin_Version`** | **Устаревшие флаги совместимости** | В собранной DLL: `viEx=0x1`, `vi=0x1` (отсутствует `AddressLibraryV5 = 0x2`). |
| **Связь с крашем `dMenu` (`rsi=0x1AE, read at 0x1C8`)** | **КРАШ НЕ ИЗ `Krypton` (но есть свои риски с хуками и UI)** | В `Krypton` **нет `EventListener` и нет подписки на `SKSE::ModCallbackEvent`**. Сообщённый краш произошёл в `AmbientAwareness::Events::EventListener` (`EventListener.cpp:1279`). При этом у `Krypton` отсутствует `PatchGuard` на call-хуках и есть риски конфликта ввода с `dMenu`. |

---

## 2. Анализ совместимости с `dMenu`

### 2.1. Почему краш `dmenu_updateSettings (rsi=0x1AE, read at 0x1C8)` не из `Krypton`

Дизассемблирование `dmenu.dll v1.0.0.0` (`dmenu.dll+0x34426` и `dmenu.dll+0x44013`) доказало, что `dMenu` обнуляет только первые 16 байт 32-байтной структуры `SKSE::ModCallbackEvent` (`movdqu xmmword ptr [rsp+0x20], xmm0`), оставляя `sender` (`+0x18`) неинициализированным (`0x1AE`).

- `Krypton` не содержит ни одного `BSTEventSink<SKSE::ModCallbackEvent>` и вообще не слушает `ModCallbackEvent`.
- Описанный краш с точностью до инструкции относится к **[AmbientAwareness\src\Events\EventListener.cpp:1279](file:///D:/SKSE_dev/AmbientAwareness/src/Events/EventListener.cpp#L1279)** (и латентно присутствует в `SkyrimPythonFramework` — [EventBridge.cpp:500](file:///D:/SKSE_dev/SkyrimPythonFramework/src/Engine/EventBridge.cpp#L500)).

### 2.2. Реальные риски совместимости `Krypton` с `dMenu` (и другими хуками)

1. **Отсутствие `PatchGuard` и `FallbackInputSink` ([HotkeyManager.cpp:155-157](file:///D:/SKSE_dev/Krypton/src/UI/HotkeyManager.cpp#L155-L157), [OverlayRenderer.cpp:104-105](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L104-L105)):**
   - В отличие от `X-ray` (`PatchGuard.h`) и `SkyrimPythonFramework` (`Core::IsRelCallSite` + `SafetyInputSink`), `Krypton` вызывает `SKSE::GetTrampoline().write_call<5>` вслепую на `PollInputDevices+0x7B` и `Renderer::End+0x9`.
   - Конкретно с `dmenu.dll v1.0.0.0` (`+0x8F80`, тоже `write_call<5>`) чейнинг работает, но если другой плагин поставит `JMP` (E9/FF25) вместо `CALL` (E8) или офсет сдвинется в другой версии игры, `Krypton` затрёт середину инструкции и немедленно упадёт.
2. **`WndProc` ([OverlayRenderer.cpp:315-318, 606](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L315-L318) vs `dmenu.dll+0x1B035, +0x1C730..0x1C79E`):**
   - `dmenu.dll` сабклассирует окно Skyrim через **`SetWindowLongPtrA`** в `D3DInitHook` и выходит из своего `WndProc` прямым **`jmp rax`** (не импортируя `CallWindowProcA/W`).
   - `Krypton` подключает `SetWindowLongPtrW` + `CallWindowProcW` **лениво** в `InitImGui()` внутри `Renderer::End` (уже после `D3DInitHook`), поэтому при нормальном запуске цепочка не падает. Переносить перехват `WndProc` раньше `D3DInit` категорически нельзя.
3. **Конфликт фокуса, `FreeLook` и `ControlMap`:**
   - [HotkeyManager.cpp:183-196](file:///D:/SKSE_dev/Krypton/src/UI/HotkeyManager.cpp#L183-L196) проверяет только нативные меню `RE::UI` (`IsApplicationMenuOpen`, `IsModalMenuOpen`, `GameIsPaused`, `Console` и т.д.). Поскольку `dMenu` не регистрирует `RE::IMenu`, `Krypton` может открыться поверх `dMenu`, вызывая одновременный захват мыши, клавиатуры и конфликт флагов `ControlMap`.

---

## 3. Гарантированные проблемы на Skyrim AE `1.6.1170`

| # | Серьёзность | Место в `Krypton` | Причина на `1.6.1170` и последствие |
|---|---|---|---|
| **1** | **КРИТ (CTD)** | **16 вызовов `tes->ForEachReference*`**:<br>• [EffectLibrary.cpp:886, 957](file:///D:/SKSE_dev/Krypton/src/Assets/EffectLibrary.cpp#L886)<br>• [PreviewSession.cpp:1934, 3143](file:///D:/SKSE_dev/Krypton/src/Preview/PreviewSession.cpp#L1934)<br>• [EffectShaderEngine.cpp:476, 494](file:///D:/SKSE_dev/Krypton/src/Runtime/EffectShaderEngine.cpp#L476)<br>• [EnbLightEngine.cpp:1074, 1092](file:///D:/SKSE_dev/Krypton/src/Runtime/EnbLightEngine.cpp#L1074)<br>• [MaterialOverrideEngine.cpp:620, 638](file:///D:/SKSE_dev/Krypton/src/Runtime/MaterialOverrideEngine.cpp#L620)<br>• [SoundAttachEngine.cpp:484, 502](file:///D:/SKSE_dev/Krypton/src/Runtime/SoundAttachEngine.cpp#L484)<br>• [TransformOverrideEngine.cpp:1019](file:///D:/SKSE_dev/Krypton/src/Runtime/TransformOverrideEngine.cpp#L1019)<br>• [VfxAttachEngine.cpp:538, 556](file:///D:/SKSE_dev/Krypton/src/Runtime/VfxAttachEngine.cpp#L538)<br>• [ScopeStats.cpp:40](file:///D:/SKSE_dev/Krypton/src/UI/ScopeStats.cpp#L40) | Сдвиг `RE::TES::worldSpace` (`+0x140 -> +0x148` в `1.6.1130+`, [TES.h](file:///D:/SKSE_dev/donors/CommonLibSSE-NG-alandtse/include/RE/T/TES.h#L132-L219)). Любой скан/обновление эффектов, материалов, света, звуков и статистики в экстерьере на `1.6.1170` читает мусор вместо `TESWorldSpace*` и вызывает мгновенный CTD. |
| **2** | **КРИТ (порча памяти / CTD)** | [OverlayRenderer.cpp:207, 210, 215](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L207-L215) | В `1.6.1130+` `RE::ControlMap::enabledControls` сдвинулся на `+8` байт, а `ToggleControls` принимает обязательный 3-й аргумент `bool a_storeState`. Старый код портит память `ControlMap`. В `alandtse` заменить на `cm->GetRuntimeData().enabledControls.underlying()` и `cm->ToggleControls(..., true)`. |
| **3** | **КРИТ (`1.6.1130+` рендер)** | [OverlayRenderer.cpp:251, 342, 373](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L251) | `RE::BSGraphics::Renderer::GetRendererData()` на `alandtse` должен быть заменён на `RE::BSGraphics::Renderer::GetRendererDataSingleton()`. |
| **4** | **ВЫС (сломан горячий loose-релоад на AE)** | [ModelSwapEngine.cpp:575-608](file:///D:/SKSE_dev/Krypton/src/Runtime/ModelSwapEngine.cpp#L575-L608) | Регистрация новых loose-файлов в `BSResource` отключена при `!REL::Module::IsSE()`, из-за чего сгенерированные превью и новые `.nif` на `1.6.1170` не видны без рестарта игры. **Бинарно найдены точные AE ID для `1.6.1170` (см. ниже!).** |
| **5** | **ВЫС (не скомпилируется на `alandtse`)** | [BookmarkManager.cpp:141](file:///D:/SKSE_dev/Krypton/src/Runtime/BookmarkManager.cpp#L141), [TransformOverrideEngine.cpp:176](file:///D:/SKSE_dev/Krypton/src/Runtime/TransformOverrideEngine.cpp#L176) | `RE::Offset::TESObjectREFR::MoveTo` удалён в `CommonLibSSE-NG-alandtse`. Заменить на `RELOCATION_ID(56227, 56626)` (подтверждён в бинарниках: SE `0x9ae5c0`, AE `0xa447f0`). |
| **6** | **ВЫС (потеря лога на `alandtse`)** | [main.cpp:187, 208](file:///D:/SKSE_dev/Krypton/src/main.cpp#L187-L208) | `InitializeLog()` до `SKSE::Init(a_skse)` — без `InitInfo{ .log = false }` дефолтный логгер `Krypton.log` будет перезаписан после миграции. |
| **7** | **ВЫС (`SKSEPlugin_Version`)** | Собранный [Krypton.dll](file:///D:/SKSE_dev/Krypton/build/Release/Krypton.dll) | `viEx=0x1` вместо `0x3` (исправится после пересборки на `alandtse`). |

### 3.1. Бинарное решение для AE `1.6.1170` в `ModelSwapEngine::RegisterLooseAsset`

Дизассемблирование `SkyrimSE.exe 1.5.97` и `SkyrimSE.exe 1.6.1170` показало, что 8-функционный блок `BSResource` (`SE 68483..68490`) в `1.6.1170` линейно отображается в `AE 69838..69845` (со сдвигом `+1355`):
- **`OpenFile`**: `RELOCATION_ID(68484, 69839)`
  - SE ID `68484` (`+0xC44CB0`) ↔ AE ID `69839` (`+0xD0A100`).
  - Идентичная 4-аргументная сигнатура (`const char* path, BSTSmartPointer<Stream>& out, bool, Location*`), идентичная ветка `test r8b, r8b`, вызов локации (в AE хелпер `SE 68483 / AE 69838` заинлайнен с проверкой и обращением к `0xd040a0`), и идентичный хвостовой виртуальный вызов открытия потока через `BSResource`.
- **`RegisterLoose`**: `RELOCATION_ID(68490, 69845)`
  - SE ID `68490` (`+0xC451A0`) ↔ AE ID `69845` (`+0xD0A6D0`).
  - Полностью идентичный пролог и логика с TLS-кэшем (`0x898` / `0x890` в `gs:[0x58]`) и 2-аргументной регистрацией `(const char*, BSTSmartPointer<Stream>&)`.
- Ограничение `if (REL::Module::IsSE())` можно безопасно убрать и использовать оба `RELOCATION_ID` на SE и AE.

---

## 4. Изменения API при миграции на `CommonLibSSE-NG-alandtse`

1. **Сборка ([CMakeLists.txt:17](file:///D:/SKSE_dev/Krypton/CMakeLists.txt#L17), [build.bat:19](file:///D:/SKSE_dev/Krypton/build.bat#L19)):**
   - Переключить `COMMONLIB_SSE_FOLDER` на `../donors/CommonLibSSE-NG-alandtse`.
   - Добавить `SKSE_SUPPORT_PATCH_SAFETY=OFF`, `COMMONLIB_ENABLE_IPO=OFF`.
2. **`include/PCH.h`:** при конфликте макросов WinAPI после `<Windows.h>` добавить `#undef GetObject`.
3. **`BSGeometry::GetGeometryRuntimeData().properties[kEffect / kProperty]`** → **`shaderProperty` / `alphaProperty`** (**14 мест**):
   - [EffectLibrary.cpp:38](file:///D:/SKSE_dev/Krypton/src/Assets/EffectLibrary.cpp#L38)
   - [EnbLightEngine.cpp:182, 598](file:///D:/SKSE_dev/Krypton/src/Runtime/EnbLightEngine.cpp#L182)
   - [MaterialOverrideEngine.cpp:307, 409, 432, 451, 452, 487, 505, 515, 568, 570, 574](file:///D:/SKSE_dev/Krypton/src/Runtime/MaterialOverrideEngine.cpp#L307)
4. **`NiObject::Clone()`** (в `alandtse` возвращает `NiObject*` вместо `NiAVObject*`) → `netimmerse_cast<RE::NiAVObject*>(...->Clone())` (**4 места**):
   - [EnbLightEngine.cpp:593, 787, 1014](file:///D:/SKSE_dev/Krypton/src/Runtime/EnbLightEngine.cpp#L593)
   - [VfxAttachEngine.cpp:66](file:///D:/SKSE_dev/Krypton/src/Runtime/VfxAttachEngine.cpp#L66)
5. **`BSAudioManager::BuildSoundDataFromDescriptor` → `GetSoundHandle` (2 места):**
   - [SoundAttachEngine.cpp:362, 398](file:///D:/SKSE_dev/Krypton/src/Runtime/SoundAttachEngine.cpp#L362)
6. **`RE::DebugNotification` → `RE::SendHUDMessage::ShowHUDMessage` (3 места):**
   - [PreviewSession.cpp:273, 3053, 3080](file:///D:/SKSE_dev/Krypton/src/Preview/PreviewSession.cpp#L273)
7. **Havok API (5 мест):**
   - `COL_LAYER::kClutterLarge` удалён (`ReferenceScanner.cpp:71`);
   - `collidable->broadPhaseHandle.collisionFilterInfo & 0x7Fu` → `collidable->GetCollisionLayer()` ([ReferenceScanner.cpp:54](file:///D:/SKSE_dev/Krypton/src/Runtime/ReferenceScanner.cpp#L54));
   - `pickData.rayHitCollectorA8` → `pickData.closestRayHitCollector` ([ReferenceScanner.cpp:388, 506](file:///D:/SKSE_dev/Krypton/src/Runtime/ReferenceScanner.cpp#L388), [TransformOverrideEngine.cpp:657](file:///D:/SKSE_dev/Krypton/src/Runtime/TransformOverrideEngine.cpp#L657)).

---

## 5. Бинарная верификация остальных компонентов (`1.5.97` vs `1.6.1170`)

| Компонент / файл | Что используется | Результат сверки `1.5.97` vs `1.6.1170` | Статус |
|---|---|---|---|
| [BOSRuntimeTracker.cpp:21](file:///D:/SKSE_dev/Krypton/src/BOS/BOSRuntimeTracker.cpp#L21) | `TESObjectREFR::VTABLE[0][0x13]` (`InitItemImpl`) | SE `0x2850e0` vs AE `0x2d8730` — совпадают. | **SAFE** |
| [ModelSwapEngine.cpp:28-29](file:///D:/SKSE_dev/Krypton/src/Runtime/ModelSwapEngine.cpp#L28-L29) | `TESObjectREFR::VTABLE[0]` слоты `0x6A` (`Load3D`) и `0x6D` (`ShouldBackgroundClone`) | `0x6A`: `0x28fb90` SE / `0x2e3970` AE; `0x6D`: `0x291780` SE / `0x2e5740` AE — совпадают. | **SAFE** |
| `ObjectTransformManager.cpp`, `TransformOverrideEngine.cpp` | `RELOCATION_ID(19363, 19790)` (`SetPosition`), `(19359, 19786)` (`SetAngle`), `(76160, 77988)` (`NiAVObjectFromCdBody`) | Все 3 пары бинарно идентичны в `1.5.97` и `1.6.1170`. | **SAFE** |
| [EnbLightEngine.cpp:201](file:///D:/SKSE_dev/Krypton/src/Runtime/EnbLightEngine.cpp#L201), [MaterialOverrideEngine.cpp:87](file:///D:/SKSE_dev/Krypton/src/Runtime/MaterialOverrideEngine.cpp#L87) | `BSShaderMaterial::hashKey` (`+0x2C`), `unk30` (`+0x30`) | Смещения в [BSShaderMaterial.h:60-64](file:///D:/SKSE_dev/donors/CommonLibSSE-NG-alandtse/include/RE/B/BSShaderMaterial.h#L60-L64) (`sizeof == 0x38`) без изменений. | **SAFE** |
| [HotkeyManager.cpp:155](file:///D:/SKSE_dev/Krypton/src/UI/HotkeyManager.cpp#L155), [OverlayRenderer.cpp:104](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L104) | `PollInputDevices+0x7B` (`67315`/`68617`), `Renderer::End+0x9` (`75461`/`77246`) | Инструкции `E8 CALL` по указанным смещениям валидны на обеих версиях. | **Нужен `PatchGuard`** |

---

## 6. Дополнительные найденные ошибки логики (Правило 7)

1. **Дубликат блока копипасты в [ModelSwapEngine.cpp:590-608](file:///D:/SKSE_dev/Krypton/src/Runtime/ModelSwapEngine.cpp#L590-L608):**
   - Два идентичных подряд блока `if (!REL::Module::IsSE()) { static std::once_flag s_warned; ... }`. Каждый имеет свой локальный `static s_warned`, поэтому на AE предупреждение пишется в `Krypton.log` **дважды подряд** (при обновлении на `RELOCATION_ID(68484, 69839)` и `(68490, 69845)` оба блока нужно просто удалить).
2. **Утечка ImGui-контекста на каждом кадре при ошибке инициализации ([OverlayRenderer.cpp:260-313](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L260-L313)):**
   - В `OverlayRenderer::InitImGui()`:
     - На строке **267** вызывается `imguiContext_ = ImGui::CreateContext()`, а на строках **310–313** при ошибке `ImGui_ImplWin32_Init` / `ImGui_ImplDX11_Init` возвращается `false` **без `ImGui::DestroyContext`, без `ImGui_ImplWin32_Shutdown`, без сброса `imguiContext_ = nullptr` и без флага `imguiFailed_`**!
     - Нет проверки `::IsWindow(hwnd_)` и счётчика неудачных попыток (как в `X-ray::OverlayRenderer::InitImGui`). При сбое инициализации каждый последующий кадр `EndFrameHook` будет создавать и терять новый `ImGuiContext`.
3. **Отсутствие `PatchGuard` и `FallbackInputSink`** ([HotkeyManager.cpp:155-157](file:///D:/SKSE_dev/Krypton/src/UI/HotkeyManager.cpp#L155-L157), [OverlayRenderer.cpp:104-105](file:///D:/SKSE_dev/Krypton/src/UI/OverlayRenderer.cpp#L104-L105)): высокий риск краша при конфликте с чужими JMP-хуками или будущими патчами игры.
4. **Ловушка `SKSE::Init(a_skse)` в [main.cpp:208](file:///D:/SKSE_dev/Krypton/src/main.cpp#L208)** — потеря лога при переходе на `alandtse`.
5. **Деплой по умолчанию в [build.bat:20](file:///D:/SKSE_dev/Krypton/build.bat#L20):** указывает на временную папку SE `X:\LastriumApp\legacy-build-9\modpack\mods\test\SKSE\Plugins`; целесообразно поддержать отдельные цели SE/AE.

---

## 7. Рекомендуемый порядок правок (не применялось)

1. Перевести `CMakeLists.txt` и `build.bat` на `../donors/CommonLibSSE-NG-alandtse` (`SKSE_SUPPORT_PATCH_SAFETY=OFF`, `COMMONLIB_ENABLE_IPO=OFF`, двойной деплой SE/AE).
2. Исправить `SKSE::Init(a_skse, SKSE::InitInfo{ .log = false })` в `src/main.cpp:208` и добавить `#undef GetObject` в `include/PCH.h`.
3. В `src/UI/OverlayRenderer.cpp` обновить `ControlMap::GetRuntimeData().enabledControls` + 3-arg `ToggleControls(..., true)` и `GetRendererDataSingleton()`, а также устранить утечку контекста / добавить `::IsWindow(hwnd_)` и `PatchGuard`.
4. В `src/Runtime/ModelSwapEngine.cpp:575-608` заменить SE-only ветку на `RELOCATION_ID(68484, 69839)` и `RELOCATION_ID(68490, 69845)` и удалить дубликат `if (!REL::Module::IsSE())`.
5. Обновить `RELOCATION_ID(56227, 56626)` для `MoveTo`, `shaderProperty`/`alphaProperty`, `netimmerse_cast<RE::NiAVObject*>(...->Clone())`, `GetSoundHandle`, `GetCollisionLayer()`, `closestRayHitCollector` и `SendHUDMessage::ShowHUDMessage`.
6. Пересобрать и проверить на `1.5.97` и `1.6.1170` (включая hot-reload сгенерированных NIF на AE и совместную работу с `dMenu`).
