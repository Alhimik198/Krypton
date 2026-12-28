# Мост к The Elder Python Scrolls (SPF)

Команды, которыми скрипт или тестировщик видит Krypton и управляет им без мыши. Без SPF ничего из этого не работает и ничего не меняет.

- На `kDataLoaded` Krypton просит интерфейс SPF (`SPF_MSG_REQUEST_API`) и регистрирует команды под именем `Krypton`. В логе: *[SPF] The Elder Python Scrolls found*.
- Вызов из Python: `spf.plugins.invoke_plugin_command("Krypton", "state", {})`.
- Код: `src/API/SpfBridge.cpp` (основа, `state`, `panel`, `select`), `SpfUiCommands.cpp` (`ui`, `pointer`, `text`, `key`), `SpfWorldCommands.cpp` (`view`, `build`). `include/API/SpfPluginApi.h` — заголовок SPF без изменений.

## Правила

- Аргументы и ответы — объекты JSON. `form_id`: число, `"0x1A2B"` или `"0x1A2B~Plugin.esp"`. Углы в градусах.
- Ошибка: `{"code": "...", "error": "code: text"}`.
- Команда встаёт в очередь к потоку, которому принадлежат данные (задачи игры или рисование), и ждёт его. `timeout`: за 2 с до неё не дошло, ничего не сделано и не будет. `no_answer`: началась, но не закончилась за 10 с.
- Коды: `bad_args`, `not_in_game`, `timeout`, `no_answer`, `failed`, `window_closed`, `cannot_open`, `not_available`, `no_such`, `not_loaded`, `unsaved`, `not_saved`, `busy`, `no_field`, `not_building`, `cannot_place`, `nothing`, `no_set`, `bad_name`, `not_ours`, `not_a_test`.

## Команды

| Команда | Аргументы | Ответ |
|---|---|---|
| `state` | | `protocol`, `version`, `panel`, `section`, `selected`, `unsaved` [что именно], `can_undo`, `can_redo`, `undo`, `redo`, `build`, `view_modes`, `message`, `messages` [5 последних], `status`, `blocked`, `pointer_held` |
| `panel` | `open?`, `section?`, `save?`, `discard?` | `open`, `section`; без `open` и `section` ещё `sections` [`id`, `title`, `group`, `available`, `needs`] |
| `select` | `form_id` или `clear: true`, `save?`, `discard?` | `selected` |
| `ui` | `filter?`, `window?`, `texts?`, `offset?`, `limit?` (1-1000) | `screen`, `total`, `next_offset`, `items` [`text`, `id`, `kind`, `x`, `y`, `w`, `h`, `enabled`, `window`, ...] |
| `pointer` | `action?`, `x?`, `y?`, `to_x?`, `to_y?`, `amount?`, `mods?` | `done`, `panel`, `x`, `y`, `held`, `window`, `item`, `active`, `text_field`, `popup` |
| `text` | `text`, `replace?` | как у `pointer` |
| `key` | `name`, `mods?` | как у `pointer` |
| `view` | `do?` (`list`, `set`, `off`), `mode?`, `on?`, `distance?`, `settings?`, `details?` | `scan`, `on`, `scripted`, `modes`, `settings`, `stats` |
| `build` | `do?` и его аргументы, см. ниже | |

### state, panel, select
- `blocked`: `main_menu`, `loading_screen`, `console`, `game_paused`, `dialog`, `save_window`, `free_look`.
- `selected`: `form_id`, `spec`, `name`, `plugin`, `base`, `model`, `loaded`, `disabled`, `position`, `angle`, `scale`; `null`, если ничего не выбрано.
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
| `delete_set` | `name` | удалить набор, его объекты и файлы. Только имена на `test_` |
| `check` | `world_edits?` | проверка из окна сохранения без записи |
| `save` | `format?`, `world_edits?` | записать в выбранный набор |

- **`save` и `check` берут только объекты, поставленные командами** (`place`, `place_ghost`) после запуска игры. Чужие несохранённые правки остаются несохранёнными, другие наборы не переписываются. Окно «Сохранить» в самой панели работает по-старому: новые объекты из него попадут в выбранный набор все.
- `world_edits: true` добавляет в плагин изменения существующих объектов, в том числе сделанные игроком. По умолчанию выключено.
- `save` отвечает `ok`, `problem`, `written`, `not_written`, `warnings`, `still_unsaved`. Ошибка записи — это `ok: false`, а не ошибка команды.
- Поставленный объект сразу попадает в `_state.json`, как и при работе мышью: это рабочий список несохранённых правок.
- После `delete_set` прежние шаги отмены строительства не действуют.

## Ещё не сделано
`edit`, `rule` и `log` (изменение существующих объектов, правила света, материалов и звука, строки лога).
