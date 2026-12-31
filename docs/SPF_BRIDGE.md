# Мост к The Elder Python Scrolls (SPF)

Команды, которыми скрипт или тестировщик видит Krypton и управляет им без мыши. Без SPF ничего из этого не работает и ничего не меняет.

- На `kDataLoaded` Krypton просит интерфейс SPF (`SPF_MSG_REQUEST_API`) и регистрирует команды под именем `Krypton`. В логе: *[SPF] The Elder Python Scrolls found*.
- Вызов из Python: `spf.plugins.invoke_plugin_command("Krypton", "state", {})`.
- Код: `src/API/SpfBridge.cpp` (основа, `state`, `panel`, `select`), `SpfUiCommands.cpp` (`ui`, `pointer`, `text`, `key`), `SpfWorldCommands.cpp` (`view`, `build`), `SpfEditCommands.cpp` (`edit`, `rule`, `log`), `SpfProjectCommands.cpp` (`project`, `export`). `include/API/SpfPluginApi.h` — заголовок SPF без изменений.

## Правила

- Аргументы и ответы — объекты JSON. `form_id`: число, `"0x1A2B"` или `"0x1A2B~Plugin.esp"`. Углы в градусах.
- Ошибка: `{"code": "...", "error": "code: text"}`.
- Команда встаёт в очередь к потоку, которому принадлежат данные (задачи игры или рисование), и ждёт его. `timeout`: за 2 с до неё не дошло, ничего не сделано и не будет. `no_answer`: началась, но не закончилась за 10 с.
- Коды: `bad_args`, `not_in_game`, `timeout`, `no_answer`, `failed`, `window_closed`, `cannot_open`, `not_available`, `no_such`, `not_loaded`, `unsaved`, `not_saved`, `busy`, `no_field`, `not_building`, `cannot_place`, `nothing`, `no_set`, `bad_name`, `not_ours`, `not_a_test`, `players` (это правка или правило игрока).

## Команды

| Команда | Аргументы | Ответ |
|---|---|---|
| `state` | | `protocol`, `version`, `panel`, `section`, `selected`, `unsaved` [что именно], `items_unsaved`, `can_undo`, `can_redo`, `undo`, `redo`, `build`, `view_modes`, `message`, `messages` [5 последних], `status`, `blocked`, `pointer_held` |
| `panel` | `open?`, `section?`, `save?`, `discard?` | `open`, `section`; без `open` и `section` ещё `sections` [`id`, `title`, `group`, `available`, `needs`] |
| `select` | `form_id` или `clear: true`, `save?`, `discard?` | `selected` |
| `ui` | `filter?`, `window?`, `texts?`, `offset?`, `limit?` (1-1000) | `screen`, `total`, `next_offset`, `items` [`text`, `id`, `kind`, `x`, `y`, `w`, `h`, `enabled`, `window`, ...] |
| `pointer` | `action?`, `x?`, `y?`, `to_x?`, `to_y?`, `amount?`, `mods?` | `done`, `panel`, `x`, `y`, `held`, `window`, `item`, `active`, `text_field`, `popup` |
| `text` | `text`, `replace?` | как у `pointer` |
| `key` | `name`, `mods?` | как у `pointer` |
| `view` | `do?` (`list`, `set`, `off`), `mode?`, `on?`, `distance?`, `settings?`, `details?` | `scan`, `on`, `scripted`, `modes`, `settings`, `stats` |
| `build` | `do?` и его аргументы, см. ниже | |
| `edit` | `do?`, `form_id` и поза, см. ниже | положение, `unsaved`, `saved`, `deleted`, `placed`, `made_here` |
| `rule` | `kind`, `do?`, `form_id?`, `scope?`, `key?`, `params?` | `rule`, `saved`, `unsaved`, `made_here`, `status` |
| `data` | `do?` (`state`, `move`), `to?` (`overwrite`, `mod`), `name?` | `state` (`old`, `ready`, `waiting`, `off`, `conflict`), `kind`, `mod`, `folder`, `bos_file`, `can_write`, `others` |
| `project` | `do?` (`list`, `new`, `use`, `rename`, `copy`, `on`, `off`, `move`, `take_back`, `save`, `delete`, `undelete`), `name?`, `to?`, `ids?`, `sure?` | `in_use`, `unsaved`, `folder`, `projects`, `note` |
| `export` | `do?` (`check`, `write`), `project?`, `mod?`, `again?`, `unowned?`, `unowned_rules?` | `plugin`, `target` (`new`, `again`, `taken`), `problem`, `unowned_changes`, `note` |
| `log` | `lines?` (1-500, по умолчанию 30), `all?`, `filter?` | `matching`, `lines`: предупреждения и ошибки из `Krypton.log`; `all: true` — любые строки |

### state, panel, select
- `blocked`: `main_menu`, `loading_screen`, `console`, `game_paused`, `dialog`, `save_window`, `free_look`.
- `selected`: `form_id`, `spec`, `name`, `plugin`, `base`, `model`, `loaded`, `disabled`, `position`, `angle`, `scale`; `null`, если ничего не выбрано.
- Панель открывается в свойствах. `section: "BuildTab"` включает строительство, `section: "ItemTab"` — предметы, любой раздел объекта — свойства. `ViewTab` — отдельное окно: ответ называет его в `section`, а раздел рядом с ним в `beside`; открыто ли оно, видно в `state` по `view_window`.
- Закрыть панель, выбрать другой объект или снять выбор при несохранённых просмотрах нельзя: ответ `unsaved`. `discard: true` откатывает их, `save: true` сохраняет. Вопрос на экране при этом не появляется.

### ui, pointer, text, key
- Работают только при открытой панели. События идут в ImGui Krypton, по одному шагу за кадр. Курсор Windows не двигается, игра ничего не получает. Окно игры может быть неактивным.
- Координаты — доли экрана от 0 до 1. У элемента `x`, `y` — середина, у простого текста (`id` 0, `kind` `text`) — начало. `kind`: `item`, `check` (есть `checked`), `input`, `text`. `covered`: сверху другое окно.
- `ui` видит только нарисованное: остальное надо прокрутить. Подписи режимов просмотра над миром тоже попадают в список, с окном `Debug##Default` или пустым.
- `action`: `move`, `click`, `double`, `right`, `middle`, `drag` (от `x`, `y` к `to_x`, `to_y`), `wheel` (`amount`, -1 — один щелчок вниз), `release`. `mods`: `ctrl`, `shift`, `alt` через `+`.
- Щелчок мимо окон попадает в мир Krypton: выбирает объект, двигает гизмо, ставит предмет.
- Указатель держится, пока игрок не сдвинет мышь, панель не закроется, не пройдёт 30 с или не придёт `release`.
- `text` печатает в поле, по которому щёлкнули; `replace: true` сначала выделяет всё. `key` — имена ImGui: `Enter`, `Escape`, `Delete`, `LeftArrow`, `F5`, `A`.

### view
- 17 режимов (`object_info`, `physics`, `navmesh`, ... полный список даёт `list`) и `radar`.
- `list`: у включённых режимов `last_scan` с числом найденного (`found`; `looked_at` — сколько объектов просмотрено) и тем, что важно для режима. С `details: true` до 50 записей с `form_id` и `position`; если ответ не помещается, записи обрезаются и ставится `cut`.
- `stats`: `now` — с последней строки `[ViewModes]` в логе, `last` — сама эта строка. Время в мс.
- `set` включает (`on`, по умолчанию `true`) или выключает режим, меняет `distance` и любые `settings` из `list`, затем ждёт новый сбор. На диск ничего не пишется.
- `off` выключает всё и возвращает настройки игрока, какими они были до первого `set`. То, что меняли в панели между ними, тоже не сохраняется.
- С закрытой панелью режимы видны, если включить настройку `showWhenMenuClosed`.

### build

| `do` | Аргументы | Что делает |
|---|---|---|
| `state` | | режим, предмет в руке, `pose`, `ghost` (где он встанет), `under_pointer`, набор, `unsaved` |
| `start`, `stop` | `form_id?` | включить или выключить режим; нужна открытая панель |
| `base` | `form_id` | взять предмет |
| `place` | `x`, `y`, `z`, `yaw?`, `pitch?`, `roll?`, `scale?`, `form_id?` | поставить точно в точку (начало объекта, без прижатия к поверхности); режим включать не нужно |
| `place_ghost` | | поставить предмет там, где сейчас призрак |
| `pose` | `x?`, `y?`, `z?`, `yaw?`, `pitch?`, `roll?`, `scale?`, `lift?`, `snap?`, `align?`, `snap_objects?` | поза предмета в руке; `x`, `y`, `z` — точка опоры, предмет на ней закрепляется |
| `pin` | `on?` | закрепить или отпустить |
| `undo`, `redo` | | общая история правок Krypton |
| `list` | `set?`, `offset?` | поставленные объекты; `placed_here` — поставлен командами |
| `remove` | `id` | убрать объект, поставленный командами |
| `sets` | | сохранённые наборы |
| `new_set`, `use_set` | `name`, `format?` (`json`, `esp`) | куда сохранять; файл появится при `save` |
| `delete_set` | `name` | удалить набор, его объекты и файлы. Только имена на `test_`. Занятый игрой плагин удалится при следующем запуске, об этом `note` |
| `check` | `world_edits?` | проверка из окна сохранения без записи |
| `save` | `format?`, `world_edits?` | записать в выбранный набор |

- **`save` и `check` берут только объекты, поставленные командами** (`place`, `place_ghost`), в том числе до перезапуска игры. Чужие несохранённые правки остаются несохранёнными, другие наборы не переписываются. Окно «Сохранить» в самой панели работает по-старому: новые объекты из него попадут в выбранный набор все.
- `world_edits: true` добавляет в плагин изменения существующих объектов, но только сделанные командой `edit`. По умолчанию выключено.
- `save` отвечает `ok`, `problem`, `written`, `not_written`, `warnings`, `still_unsaved`. Ошибка записи — это `ok: false`, а не ошибка команды.
- Поставленный объект сразу попадает в `_state.json`, как и при работе мышью: это рабочий список несохранённых правок.
- После `delete_set` прежние шаги отмены строительства не действуют.

### Что сделали команды
Поставленные объекты, перемещения, удаления и сохранённые правила записываются в `Data\SKSE\Plugins\Krypton\Krypton_ScriptMade.json`. Поэтому их можно убрать и после перезапуска. Чужое команды не заменяют и не удаляют: ответ `players` или `not_ours`.

### edit

| `do` | Что делает |
|---|---|
| `state` | как стоит объект и что Krypton о нём хранит |
| `list` | все сохранённые перемещения и удаления, `made_here` — сделаны командами |
| `move`, `rotate`, `scale` | показать новую позу: `x`, `y`, `z`, `pitch`, `roll`, `yaw`, `scale`, `static_lock`, `no_collision`; чего нет, остаётся. Имена равнозначны, поля можно смешивать |
| `save`, `revert` | сохранить или отбросить показанную позу |
| `delete` | удалить, как кнопка «Удалить объект»; пишет правило BOS |
| `restore` | вернуть удалённый или сохранённый командами объект |

- `project` у `save` и `delete` — имя существующего включённого проекта, которому принадлежит правка. Без него она идёт в проект, который в работе у игрока. Если правка объекта уже принадлежит другому включённому проекту, ответ `other_project`. Чья она, видно в `edit state`: `project`.
- Окно SPF над панелью: пока мышь над ним, SPF ставит окну игры `SetPropW(hwnd, L"SPF_MouseOverWindow", (HANDLE)1)` и снимает `RemovePropW`; Krypton тогда не слушает мышь.

- Нужна открытая панель, объект выбирается сам. Несохранённые просмотры другого объекта: `save` / `discard`, как у `select`.
- Перемещение объекта, поставленного командой `place`, сразу попадает в рабочий список, `save` ему не нужен.

### rule
- `kind`: `light`, `vfx`, `material` (или `texture`), `shader`, `sound`, `model`. Положение объекта — это `edit`.
- `do`: `list`, `state`, `preview`, `save`, `revert`, `remove`. `scope`: `ref` (этот объект), `base` (все копии), `model` (та же модель; у `kind: model` нет).
- `preview` берёт `params: {"items": [...]}` в том же виде, что в файлах правил и в ответе `list`. Чего в элементе нет, получает значение по умолчанию. У звука есть `"mute_original": true`, список звуков может быть пустым.
  - свет: `{"offset": [0, 0, 20], "color": [1.0, 0.7, 0.4], "intensity": 2.0, "radius": 120}`;
  - звук: `{"soundSpec": "0x123~Skyrim.esm", "volume": 1.0}`;
  - шейдер: `{"shaderSpec": "0x123~Skyrim.esm"}`;
  - эффект: `{"nifPath": "effects\\fxfirewithembers01.nif", "offset": [0, 0, 20], "scale": 1.0}`;
  - материал: `{"shapeIndex": 0, "shapeName": "...", "hidden": true}`.
- `kind: model`: `state` перечисляет `variants`, `preview` берёт `params: {"index": n}`.
- `remove` убирает только сохранённое командами: по `form_id` и `scope` или по `scope` и `key` из `list`.

### project и export
- Проект — это набор. `project new` создаёт пустой и сразу берёт его в работу; `use` включает выключенный.
- `project save` и `export write` берут из несохранённых новых объектов только поставленные командами и правки, сделанные для этого проекта. Объекты игрока перечислены в `players_objects_left_unsaved`. `all: true` берёт всё, как кнопка в панели (`players_objects_taken`); `others: true` (все проекты сразу) работает только вместе с ним.
- `move` переносит объекты (`ids` из `build list`) в проект `to` и сразу пишет файлы.
- `delete` без `sure: true` удаляет только проекты на `test_`. Экспортированный мод остаётся. Если в проекте есть работа игрока, ответ `players` с её списком; `keep_players: true` удаляет остальное и оставляет её в мире без проекта.
- Проект живёт в моде: положение и удаление держит Krypton, пока проект у него есть. Если проект удалён, а мод оставлен, действует только плагин. Тогда прежнее положение предмета, записанное в сохранении, сильнее плагина: так устроена игра. `warnings` у `export` называет закреплённые предметы.
- `lives_in_mod`: плагин хотя бы раз загружен из мода; `mod_off`: мод выключен, Krypton ничего из проекта не показывает. `take_back` возвращает показ через Krypton. `undelete` берёт `name` из `deleted`.
- `export check` ничего не пишет. `export write` сначала сохраняет проект (если он в работе — вместе с новыми объектами), затем пишет плагин. Мод с прежним экспортом заменяется только с `again: true`.
- `project new` и `project use` выбирают и набор для `build save` (у проекта `build_saves_here`). Обратно не так: `build use_set` и `new_set` не меняют проект, который игрок видит в работе, а правила и правки существующих объектов идут именно в него. `build state` показывает оба: `set` и `project`.
- `rule state` с `kind: light` даёт `attached`: место каждого источника, который сейчас висит на модели, и `hidden`. Пустой список при правиле значит, что свет не наложен.
- `from_mods` в `rule list` считает только правила этого вида. Копии из `project copy` имеют `made_here`.
- Правило поставленного объекта имеет ключ `placed:<номер>`; номер — `id` из `build list`. Оно принадлежит проекту объекта.
- `unowned_rules: true` берёт ничьи правила света, эффектов, звука, материалов, моделей, предметов (`item`, `clone`, `loot`) и замен Form (`swap`). В `rule list` у правила есть `project`, `from_mods` — сколько правил пришло из включённых модов; в `rule state` `from_mod` — проект, чьё правило сейчас действует.
- `unowned: true` берёт изменения существующих объектов, не входящие ни в один проект.
