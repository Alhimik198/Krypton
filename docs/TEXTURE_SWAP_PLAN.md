# План: подмена текстур в Krypton

Статус (2026-12-14): **этапы 1–4 сделаны.**

- Этапы 1–2: 8 слотов (`SubMeshOverride::textures`), браузер `textures\*.dds` с превью DDS в подсказке
  (`Widgets::TexturePreviewTooltip` → `BSShaderManager::GetTexture`, асинхронно, кеш 48), TXST из плагинов,
  отдельный раздел «Текстуры» (общее правило с «Материалом»).
- Флаги шейдера: `linkShader` («Подстроить шейдер», по умолчанию вкл.) — текстура в пустом слоте
  Glow / Height / Environment переводит обычный материал в glowmap (+own emit) / parallax / envmap
  (`CreateMaterial(feature)` + `CopyBaseMembers`). Особые материалы не трогаются.
- Риски: PBR (`textures\pbr\`) — только чтение; envmap + маска — предупреждение про ENB Complex Material.
- Этап 3: UV — сдвиг / повтор / прокрутка (`overrideUV`, `uv` в JSON), прокрутка каждый кадр (`OnScrollTick`).
- Этап 4: условие на часть (`condition`, общий `EffectCondition`), пересчёт раз в секунду (`OnConditionTick`).

## Цель

Пользователь выбирает объект, затем часть модели (как во вкладке «Материал»), и подменяет её
текстуры. Подмена применяется в реальном времени как примерка, сохраняется правилом
(этот объект / все копии базы / все с этой моделью), не попадает в сейв и снимается
вместе с правилом или Krypton.

## Готовые решения (исследование)

| Решение | Что умеет | Почему не подходит как есть |
|---|---|---|
| NetImmerse Override (RaceMenu) | текстуры и шейдерные свойства узлов в рантайме | пишет изменения в co-save; ориентирован на актёров |
| Material Swapper Framework | подмена материалов через BGSM/BGEM, JSON-конфиги | материалы Fallout, проблемы с PBR / Complex Material |
| `NetImmerse.SetNodeTextureSet` (SKSE Papyrus) | ставит TXST на узел | только из скриптов, без правил и UI |
| Base Object Swapper | меняет базу целиком | текстуры только через отдельную форму с Alternate Textures |

Ниша «правило в JSON → подмена текстуры конкретной части объекта» свободна.

## Где это писать (после декомпозиции 2026-12-11)

- Правила: `MaterialRule` уже хранится в `Runtime::ScopedRuleStore` (`include/Runtime/ScopedRuleStore.h`) —
  новые поля текстур просто расширяют `SubMeshOverride`, поиск по областям и превью менять не надо.
- Жизненный цикл примерка / сохранение / отмена: `PreviewSession::MaterialAxis` в `src/Preview/PreviewEffects.cpp`
  (общие шаблоны). Если текстуры станут отдельной вкладкой с отдельным JSON — новая `*Axis` + новый движок на `ScopedRuleStore`.
- UI: `src/UI/Effects/MaterialTab.cpp` (+ общие виджеты `include/UI/EffectsCommon.h`), браузер — `src/UI/AssetBrowser.cpp`.
- Перевод: после добавления строк — `python tools/i18n_check.py`.

## Архитектура

### 1. Данные

Расширить `Runtime::SubMeshOverride` (MaterialOverrideEngine.h):

```cpp
struct TextureSlotOverride {
    std::uint8_t slot;      // BSTextureSet::Texture: 0 diffuse, 1 normal, 2 glow/skin, 3 height/parallax,
                            // 4 env (cube), 5 env mask, 6 multilayer, 7 backlight/specular
    std::string  path;      // "textures\\...\\x.dds", lower-case, без префикса Data
};
std::vector<TextureSlotOverride> textures;   // пусто = текстуры не трогаем
std::string                      txstSpec;   // альтернатива: целый TXST из плагина ("0x123~Mod.esp")
float uvOffsetU, uvOffsetV, uvScaleU, uvScaleV;  bool overrideUV;   // этап 3
```

JSON: тот же `Krypton_Materials.json`, новые необязательные поля (старые файлы читаются как есть).

### 2. Применение (MaterialOverrideEngine::ApplyToRef)

Только `BSLightingShaderProperty` (для `BSEffectShaderProperty` — свой путь: `sourceTexture`/`greyscaleTexture`).

1. Снимок оригинала уже есть: `origMaterialClone` (полная копия материала, включая `textureSet`).
2. Клон материала (как сейчас для эмиссии): `mat->Create()` + `CopyMembers`, `hashKey = -1`.
3. Новый `RE::BSShaderTextureSet::Create()`, скопировать 8 путей из текущего набора,
   заменить переопределённые слоты (`SetTexturePath`).
4. `clone->OnLoadTextureSet(0, newSet)` — грузит текстуры через `BSShaderManager` (асинхронно
   из BSA/loose), затем `property->SetMaterial(clone, true)` и `property->SetupGeometry(geo)`
   (`InitializeShader` / `FinishSetupGeometry`) — как делает SKSE `SetNodeTextureSet`.
5. Флаги шейдера, зависящие от слотов: нормаль с картой окружения → `kEnvMap`, glow → `kOwnEmit`/`kGlowMap`,
   parallax → `kParallax`. Не включать флаги, если исходный шейдер другого типа (иначе чёрные модели).
6. Восстановление: существующий путь `SetMaterial(origMaterialClone, true)` уже возвращает оригинальный
   набор текстур (после фикса use-after-free из 1.9.0).

Поток: только главный поток (как остальные правки материалов). Загрузка DDS асинхронная —
кадр-два старой текстуры допустимы.

### 3. Источник текстур

- Расширить `BsaIndex` — сейчас индексирует только `meshes\*.nif`; добавить `textures\*.dds`
  (отдельная карта, тот же парсер архивов).
- `AssetBrowser` сделать параметрическим: `Category { root = "textures", ext = ".dds" }`,
  отдельный индекс и состояние на каждую категорию.
- Фильтры в браузере: по суффиксу (`_n` нормали, `_g` glow, `_s` specular, `_e`/`_m` env) —
  автоматически предлагать слот по суффиксу при выборе файла.
- Превью картинки: загрузить DDS в `ID3D11ShaderResourceView` (DirectXTex или `D3DX11`-аналог,
  `DirectX::CreateDDSTextureFromMemory` из DDSTextureLoader) и показать `ImGui::Image` 128×128
  в подсказке. Отложить до этапа 2, если долго.
- Альтернатива целиком: список записей TXST из `TESDataHandler` (`BGSTextureSet`) с поиском,
  применение — копирование 8 путей.

### 4. UI (вкладка «Материал»)

- В панели части: блок «Текстуры» — 8 строк-слотов (человеческие названия: «Цвет», «Рельеф
  (нормали)», «Свечение», «Высота», «Отражение», «Маска отражения», «Слой», «Блеск»),
  в каждой: текущий файл (подсказка — полный путь), кнопки «Выбрать…» (открывает браузер текстур
  в модальном окне), «Сбросить».
- Кнопка «Набор текстур из игры…» — поиск по TXST.
- Сводка в «Изменённые части»: «текстуры: цвет, рельеф».
- «Изменения» (вкладка): тип «Материал», в описании перечислены подменённые слоты.
- Мигание выбранной части (сделано в 1.10.x) помогает понять, к чему относится слот.

### 5. Этапы

1. **MVP**: слоты diffuse + normal, ручной ввод пути + браузер `.dds`, scope как у материалов,
   сохранение/откат, «Изменения».
2. Все 8 слотов + правильные флаги шейдера, TXST из плагинов, превью DDS в подсказке.
3. UV: сдвиг / масштаб, прокрутка (анимированный сдвиг на тике анимации — как у света),
   оттенок (`tintColor` для `kFace/kHairTint`-шейдеров не трогаем).
4. Условия (день/ночь, интерьер, позже — сезоны), общие с остальными эффектами.

### 6. Риски

- Модели с Complex Material / PBR (Community Shaders) — другой набор слотов и флаги; на первом этапе
  показывать предупреждение и не давать менять слоты, если у шейдера `kComplexMaterial`/PBR-флаги.
- Общие (кешированные) материалы: правку делать только на уникальном клоне, никогда на материале
  из глобального кеша (иначе поменяются все объекты с этим материалом).
- LOD: дальние модели (LOD) не меняются — это ограничение, писать в подсказке.
- Снег/мох (`kSnow`, `kProjectedUV`) — их текстуры приходят не из набора; не трогать.

## Другие механики на будущее (из того же исследования)

1. Правка существующего света игры (TESObjectLIGH-ref): цвет, радиус, тени, затухание.
2. Подмена модели по условию (время суток, погода, ячейка).
3. Подмена материала столкновений (звук шагов/ударов).
