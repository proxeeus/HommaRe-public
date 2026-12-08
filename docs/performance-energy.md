# Производительность и энергопотребление: варианты (2026-10-18)

Исследование для Mac и особенно для iPad, где игра быстро сажает батарею.
Замеры сделаны на M1 Max. Машину параллельно грузили другие сессии (симулятор iOS, сборки), поэтому числа ориентировочные.

## Что измерено

| Сцена | Что видно |
|---|---|
| Главное меню, 60 fps | процесс ~60% одного ядра, из них главный гостевой поток ~42%; энергия по `top` (POWER) ≈ 62 |
| Главное меню, 40 fps | POWER ≈ 42: **на треть меньше**, энергия CPU почти линейна по частоте кадров |
| Ролик кампании, тяжёлый момент | в среднем ~45 fps (от 30 до 55), упор в CPU, ожидания главного потока ~3% |
| Профиль ролика (сэмплер lldb, 200 сэмплов) | код частиц игры (0067c240, 0066e070, 0066fc60) ~25%, granny2 (анимация) ~10%, сверка вершинных буферов (`gpu_sync_buffer_range`, memcmp) ~7%, эмуляция MMX ~4%, накладные расходы вызовов/возвратов ~5% |
| Компиляция шейдеров | в сессиях пользователя задержки до 1,7 с за кадр и до 3,4 с за сессию; кэш прогрева уже включён (3846098) |
| Presenter | на мониторе 100 Гц при лимите 60: повтор кадров (`RPT 41%`); на 120 Гц (iPad ProMotion) шаг кратный, повторов нет |

Уже не помогло (проверено, в среднем около 45 fps до и после): отключение проверки записей в память (`store_hooks = false` оставлено, вреда нет) и `restrict` у указателя на CPU-контекст в сгенерированном коде.

## Куда уходит батарея на iPad

1. **CPU, главный гостевой поток.** Игра рисует и симулирует мир непрерывно, даже на карте без действий игрока. Каждый кадр — полная работа транслированного кода, то есть P-ядро на высокой частоте.
2. **GPU, масштаб рендера.** Render target автоматически растягиваются до высоты экрана (`wanted_scale` в `d3d9_metal.mm`). У iPad Pro 13" при игре 1600×1200 это ×1,75, то есть рендер около 2800×2100. Со сглаживанием MSAA ×4 и анизотропией ×8–16 получается многократный объём закрашивания относительно оригинала.
3. **Лимит кадров 60 по умолчанию** при любом состоянии питания. Нет реакции на Low Power Mode и нагрев (`ProcessInfo.isLowPowerModeEnabled`, `thermalState`).
4. **Холостая работа в меню и на карте.** Статичная сцена всё равно рендерится 60 раз в секунду.

## Варианты (по соотношению выигрыш/цена)

### Быстрые (часы, без риска для игры)

1. **Адаптивный лимит кадров.** 60 в бою и роликах, 30 (или 40) на карте, в городе и меню, если 1–2 с нет ввода и камера не двигается. Игровые часы не трогаются, страдает только плавность в статике. Ожидание: −35…50% энергии CPU в «спокойных» сценах, где игрок проводит большую часть времени.
2. **Энергорежим iPad.** Учитывать Low Power Mode, `thermalState >= .serious` и работу от батареи: лимит 30–40, масштаб рендера 1,0–1,25, MSAA выключен. Обратно — при зарядке или после остывания. Настройка «Экономия батареи: авто/вкл/выкл».
3. **Потолок масштаба рендера на iPad.** По умолчанию ×1,0–1,25 вместо заполнения всей высоты экрана, плюс качественный апскейл при выводе. Для HoMM V с её 1600×1200 разница в чёткости небольшая, а GPU-нагрузка падает в 2–3 раза.
4. **MSAA по умолчанию выключен на iPad** (или ×2). Включённое сглаживание стоит дороже, чем даёт на экране с высокой плотностью.
5. **Presenter на некратных частотах (Mac 100/144 Гц).** Не повторять кадры, а темпировать по новым (или переключать дисплей на кратную частоту). Это снимает лишние композиции GPU. На iPad 120 Гц уже кратно.

### Средние (дни)

6. **Отслеживание записей в «ленивый» вершинный буфер вместо memcmp.** Сейчас каждый draw сравнивает свой диапазон 26-мегабайтного батч-буфера (~7% CPU в эффектах). Варианты: отслеживать записи гостя постранично (защита страниц или счётчик курсора добавления) либо доверять NOOVERWRITE для страниц за курсором.
7. **Нативные замены горячих функций игры** через уже существующий `game.toml [translate] native`: x87 min/max (00614540/00614570, вызываются миллионы раз), обновление частиц (0067c240, 0066e070, 0066fc60). C-версия с той же семантикой убирает эмуляцию x87 и накладные расходы вызова. Ожидание: −10…20% CPU в эффектах.
8. **NEON для эмуляции MMX/SSE-целых.** Сейчас это поэлементные циклы, ~4% в эффектах.
9. **PGO для сгенерированного кода.** Собрать инструментированную сборку, прогнать сценарий (меню, ролик, карта, бой), пересобрать с профилем clang. Обычно −10…20% CPU без изменения кода. Сценарий у нас уже автоматизирован (`xtrace2.sh`).

### Большие (недели, максимальный выигрыш)

10. **Кодогенерация транслятора.** Держать x86-регистры в локальных переменных внутри функции и сбрасывать их в контекст только на вызовах и выходах. Вычислять флаги лениво. x87 — нативными double без учёта тегов там, где их никто не читает. Быстрый путь `CALL`/`RET` без поиска по таблицам. Это даёт кратный, а не процентный выигрыш CPU, но требует перегенерации и серьёзного тестирования (unicorn-тесты транслятора есть).
11. **Распараллеливание.** Анимацию granny2 и частицы вынести в отдельные потоки нельзя, не меняя игру. Реально только хостовую часть: сверку буферов и подготовку draw на рендер-потоке.

## Рекомендация

Для батареи iPad начать с пунктов 1–4: адаптивный лимит, энергорежим, потолок масштаба, MSAA. Это самый большой выигрыш за небольшую цену, и это работа на стыке хоста iOS и kit (настройки `mods/display_settings.cpp`, `wanted_scale`, `Dev_Present`). Параллельно — дешёвый эксперимент с PGO (9). Затем нативные замены горячих функций (7) и отслеживание записей в буфер (6). Переработка кодогенерации (10) — отдельный проект, когда остальное исчерпано.

Как мерить: `top -l N -s 2 -stats pid,cpu,idlew,power -pid <pid>` на Mac; на iPad — Xcode Energy Log / Instruments «Energy» и «Thermal State». Сценарии: `scratchpad/xtrace2.sh` (свежий профиль → ролик), `cpuprobe.sh` (меню).

## Сделано: пункты 1–4

- **Адаптивный лимит.** 10 с без ввода (до 2026-10-21 — 2,5 с) (клавиши, кнопки, колесо, реальное движение мыши или касание) → 30 fps. Любой ввод сразу возвращает обычный лимит. По умолчанию включён на iPad и в режиме экономии; `RECOMP_ADAPTIVE_FPS=1|0` переопределяет. Попутно `FrameDeadline` принимает любой лимит 20–240 (раньше только 40/60/120), а смена лимита больше не сбрасывает дедлайн.
- **Энергорежим** (`host/energy.mm`, политика в `mods/display_settings.cpp`). Включается при Low Power Mode, нагреве (`thermalState >= serious`) или работе от батареи на iPad. На Mac от батареи не включается, только LPM и нагрев. `RECOMP_ENERGY=on|off` форсирует. В режиме: лимит не выше 40, в простое 30, рендер ×1,0, без MSAA для вновь создаваемых target.
- **Потолок масштаба рендера.** На iPad ×1,25 вместо заполнения всей высоты экрана, в режиме экономии ×1,0. `RECOMP_D3D9_MAX_SCALE` переопределяет.
- **MSAA** выключается в режиме экономии; включённый в игре возвращается со следующим созданным render target.

Замер в главном меню (Mac, энергия CPU по `top`): обычный режим 60 fps → 56; простой с адаптивным лимитом 30 fps → 30 (−46%); режим экономии в простое → 31.

## Нативные инструменты Apple

- **MetalFX Spatial (сделано).** Если окно в 1,1–3 раза больше кадра, кадр перед presenter-ом увеличивается MetalFX: апскейл в духе FSR 1 с сохранением краёв вместо обычного растяжения. На iPad рендер теперь ×1,0 плюс MetalFX до разрешения экрана (раньше ×1,25 и растяжение). В режиме экономии то же на Mac. `RECOMP_METALFX=0` выключает, `=1` включает даже при малом увеличении. Сравнение на меню 1600×1200 → 1920×1440: края текста и текстуры заметно чётче.
- **MetalFX Temporal не подходит.** Ему нужны векторы движения и джиттер камеры, а D3D9-игра их не даёт. Сглаживания MetalFX Spatial не делает: заменяет он суперсэмплинг-масштаб, а не MSAA. MSAA остаётся выбором игрока (в режиме экономии выключен).
- **Game Mode (сделано).** `LSApplicationCategoryType = public.app-category.games` в Info.plist на Mac и iPad, на Mac ещё `LSSupportsGameMode`. В полноэкранном режиме система отдаёт игре приоритет CPU/GPU и снижает задержку контроллеров.
- **Ещё можно:** `MTLBinaryArchive` для готовых пайплайнов, чтобы прогрев шейдеров при первом запуске стал быстрее. `CAMetalDisplayLink` (macOS 14 / iOS 17) для более точного темпа кадров на ProMotion.

## Сделано: CPU транслированного кода (2026-10-18, вечер)

Замер: сценарий со свежим профилем до ролика кампании, средний fps на отрезке 110–165 с и 175–215 с (вторая часть ролика). Одна и та же машина, сборки по очереди.

| Сборка | Ролик, 110–165 с | Ролик, 175–215 с |
|---|---|---|
| До (087114c) | 46,4 · 46,4 · 44,4 | 42,2 · 42,0 · 41,5 |
| PGO по этому же сценарию | 47,3 · 48,9 | 42,2 · 45,0 |
| Векторный MMX + нативные min/max | **49,5 · 50,0** | **45,0 · 48,2** |

- **Векторная эмуляция MMX** (`runtime/x86.h`). Операции MMX — на векторных типах clang: NEON на Apple, SSE на x86, SIMD в wasm. Раньше каждую линию считал отдельный цикл. По счётчикам PGO это самый частый код игры: десятки миллиардов обращений к `mmx_mask`/`mmx_lane`/`mmx_put` за прогон, через распаковку вершин и анимацию (0068ed90 и соседи). Сверка со скалярной версией: 2 млн случайных и граничных входов на все операции и ширины, без расхождений. Микротест цепочки операций быстрее в 2,8 раза. Скалярные циклы остаются для других компиляторов и для `-DRECOMP_MMX_SCALAR`.
- **Нативные x87 max/min** (`native/overrides.c`, `game.toml [translate.native]`): 00614540/00614570, по ~2 млн вызовов в секунду каждая. Состояние гостя после вызова то же, что у транслированного оригинала: регистры, флаги, стек x87 и слово состояния.
- **Итог:** ролик +9…11% (≈45,7 → ≈49,8 и ≈41,9 → ≈46,6 fps). Картинка проверена по кадрам ролика.
- **PGO** (`tools/build.py --pgo generate|<.profdata>`). +2…5% при обучении на том же сценарии. По умолчанию не включён: функции без счётчиков (например, бой, которого нет в сценарии) clang считает холодными и оптимизирует по размеру. Имеет смысл, когда будет профиль настоящей игры: карта, город, бой, ход ИИ. Инструментированная сборка пишет счётчики непрерывно (`LLVM_PROFILE_FILE=…-%c%p.profraw`), чистый выход не нужен.
- **Невидимое окно.** Свёрнутое, скрытое или закрытое другими окнами окно получает лимит 10 кадров/с. Меню: CPU процесса 56% → 15%; показ окна сразу возвращает 60.

## Сделано: шимы d3d9 по профилю карты (ультраширокая сессия)

Внешний профиль (xctrace, «Битва полов», 21 fps, упор в CPU): ~17% главного потока в `Dev_DrawIndexedPrimitive`. Из них `gpu_sync_buffer_range` 15,9% (чистый memcmp 10,9%), побайтное копирование в `Batch::put` ~4%, `__RTDynamicCast` ~2,8%.

- **Отслеживание записей в ленивые буферы.** Счётчики (`RECOMP_D3D9_SYNC_STATS=1`) показали: игра блокирует 26-мегабайтный буфер ~10 000 раз в секунду (NOOVERWRITE). Каждая блокировка сбрасывала отметки «страница сверена», и отрисовки сравнивали до 3,4 ГБ/с, из них 95% — неизменные страницы. Теперь каждая запись гостя (`wr*` в `x86.h`, x87 80-битные сохранения, memcpy/memset из CRT) отмечает свою 4К-страницу, если она попадает в диапазон ленивых буферов. Это одно вычитание и одно сравнение. Отрисовка синхронизирует только отмеченные страницы. Гостевая копия больших буферов выровнена по странице. Сравнивается 40–130 МБ/с вместо 0,9–3,4 ГБ/с. `RECOMP_D3D9_WRITE_TRACK=verify` сверяет и «чистые» страницы и пишет в лог пропущенные записи: на сценарии с роликом их ноль. `=0` возвращает старое поведение.
- **`Batch::put`** — `resize` с аллокатором без зануления и `memcpy` вместо `vector::insert`, который libc++ копировал побайтно.
- **`same_type`** в `dynamic_cast` сравнивает декорированные имена прямо в гостевой памяти, а не собирает две `std::string` на каждый дескриптор базового класса.

## Ветка perf: кодогенерация и Metal (ночь на 19.10)

Замер: CPU-время процесса на кадр ролика кампании (110–165 с сценария). Его меньше задевает чужая нагрузка, чем fps. Машина спокойная (load ~4), по два прогона.

| Сборка | CPU на кадр | fps |
|---|---|---|
| До отслеживания записей (fe91e25) | 21,3 мс | 50,5 |
| main 8b01235 (отслеживание записей в буферы) | 19,4 мс | 54,0 |
| + живость флагов по переходам (`flag_liveness = "cfg"`) | 18,9 мс | 54,0 |
| + регистры в локальных переменных (`reg_cache = true`) | **17,1 мс** | **56,5** |

- **Живость флагов по графу переходов внутри функции** (`[translate] flag_liveness = "cfg"`). Раньше на каждом Jcc/JMP все шесть флагов считались живыми, и `CMP; Jcc` вычислял все шесть. Теперь вычисляется только то, что читают дальше. Вызовы, возвраты и выходы из тела функции по-прежнему держат все флаги: `--check-flags` показал, что 4239 мест в игре читают флаги после вызова, а 39 функций — на входе. Обращений к флагам в сгенерированном коде стало на 17,5% меньше. Попутно LAHF и CMC объявлены читателями флагов: раньше их не было в таблице.
- **Регистры x86 в локальных переменных** (`[translate] reg_cache = true`). `c->r[N]` внутри тела становится `rN_`. В контекст значения пишутся только перед вызовами, возвратами и помощниками, которые используют регистры (imul/mul/div, строковые операции, сервисы рантайма), и читаются обратно после. Компилятор держит регистры в регистрах процессора, а не перечитывает их после каждой записи в гостевую память. Применено к 98 761 функции; 864 оставлены как были: setjmp/SEH, вызов в одной строке с goto или меткой case.
- **Проверка хука в CALL_FN** — relaxed-загрузка, барьер acquire только на пути, где хук стоит.
- **x87**: запись в регистр больше не обнуляет `st_bits` (он читается только при `st_exact`).
- **MTLBinaryArchive** для записанных пайплайнов: в меню 10 пайплайнов создаются из архива за 10,4 мс вместо 47,8.
- **CAMetalDisplayLink** не делал. У presenter уже есть свой точный пейсер по часам дисплея, а настоящая польза — снижать частоту панели ProMotion на iPad под лимит кадров. Проверить это можно только на устройстве.

Проверки: тесты транслятора (271, в том числе сверка с Unicorn) проходят и в старом, и в новом режиме; тесты кита — как раньше (только две известные ошибки pefile в runtime_tests); сценарий до ролика — без падений, кадры не пустые. Глазами картинку новой сборки не смотрел.

## Что делают другие (моды HoMM V, порты на Mac и iPad)

**Моды и советы для самой HoMM V.** Отдельного мода на FPS нет. Что встречается:
- Привязка процесса к одному ядру и высокий приоритет (Steam). Это помогало старому многопоточному коду на Windows; у нас гостевой код и так кооперативный на одном потоке, поток уже `user-interactive`.
- Под Wine просадки на некоторых картах лечились D9VK, то есть быстрым слоем D3D9. Временно помогал и сброс видеонастроек (`gfx_recreate`): это указывает на накопление состояния рендера. У нас свой слой D3D9→Metal, тот же класс решения.
- Heroes 5.5 заявляет ускорение хода ИИ за счёт переписанного модуля ИИ. Время хода ИИ упирается в CPU транслированного кода. Это отдельная метрика, которую стоит мерить наряду с fps.
- Тяжёлые видеонастройки игры: `gfx_true_water_reflection`, тени, частицы. Их можно выставлять пресетом под устройство, не меняя игру.

**Cyberpunk 2077 на Mac (доклад CD PROJEKT RED и Apple, WWDC26).**
- Пресет «Для этого Mac»: устройство определяется, под него выставляются целевой fps (30 или 60), MetalFX с динамическим разрешением (50–80% от выходного) и VSync. Пресеты подобраны на повторяемых стресс-сценах.
- Рендер останавливается, когда окно закрыто другими окнами (`NSWindow.occlusionState`).
- Game Mode через категорию игры. Профилирование через Metal HUD и собственный профайлер по потокам.

**Assassin's Creed Shadows на Mac и iPad.** MetalFX и динамическое разрешение стали обязательной частью минимальных требований (720p30 на M1 Max). Metal 3 встроен в сам движок Anvil.

**Resident Evil Village и RE4 на iPhone и iPad.** MetalFX, настраиваемое разрешение и режим 30 fps ради нагрева. Минимум видеонастроек, зато оптимизированный вариант «из коробки».

**Что из этого применимо к нам:**
1. Сделано: MetalFX Spatial, Game Mode, адаптивный лимит, энергорежим.
2. Сделано: окно свёрнуто, скрыто или полностью закрыто другими окнами — лимит 10 кадров/с (`host_window_unseen`, `SDL_EVENT_WINDOW_OCCLUDED`). Игра продолжает работать (музыка, таймеры, сеть), только не рисует впустую.
3. Можно: пресеты под устройство из собственных переменных игры (`gfx_quality`, тени, частицы, отражения воды) — по умолчанию для iPad и слабых Mac.
4. Можно: динамический масштаб рендера под целевой fps. В HoMM V мы упираемся в CPU, а не в GPU, поэтому на Mac выигрыш мал. На iPad с высоким разрешением экрана он полезнее.

Источники: [WineHQ 38166](https://list.winehq.org/pipermail/wine-bugs/2019-July/518366.html), [Steam: HoMM V fps](https://steamcommunity.com/app/15170/discussions/0/1471966894882344124), [Steam: ToE](https://steamcommunity.com/app/15370/discussions/0/3013438019098067726), [Heroes 5.5](https://www.gamepressure.com/download/heroes-of-might-and-magic-v-tribes-of-the-east-might-magic-heroe/z2f291), [WWDC26 Cyberpunk 2077](https://developer.apple.com/videos/play/wwdc2026/356/), [Inven: Cyberpunk 60 fps на Mac](https://www.invenglobal.com/articles/22679/how-cyberpunk-2077-succeeded-in-running-at-60-fps-on-mac), [Press Start: AC Shadows на Mac](https://press-start.com.au/features/2025/03/25/assassins-creed-shadows-is-the-best-example-of-aaa-mac-gaming-so-far/), [AppleInsider: AC Shadows](https://appleinsider.com/articles/25/03/04/assassins-creed-shadows-to-finally-debut-in-march-for-mac-and-ipad), [Notebookcheck: RE Village iPhone](https://www.notebookcheck.com/Resident-Evil-Village-startet-mit-60-Rabatt-auf-dem-Apple-iPhone-samt-MetalFX-Upscaling-und-einstellbarer-Aufloesung.763390.0.html), [GSMArena: RE4 iPhone](https://m.gsmarena.com/resident_evil_4_for_iphone_review-news-61067.php), [WWDC23 Bring your game to Mac 2](https://developer.apple.com/videos/play/wwdc2023/10124/).

## Ночь на 20.10: отдалённая карта «Битва полов» (ветка perf-night)

### Как мерили

Автоматический бенчмарк `~/Games/homm5-perf-tools/mapcpu.sh`: копия профиля с одним сохранением «Битвы полов» (сделано тем же маршрутом 20.10), загрузка через «Сетевая игра → Один компьютер → Обычный режим → Загрузить», жест трекпада до упора отдаляет камеру, затем 60 с замера: CPU процесса на кадр и средний fps из `RECOMP_FPS_LOG`. Сцена одинаковая в каждом прогоне (без сохранения игра каждый раз случайно выбирает фракцию и героя). Окно 800×600 точек (1600×1200 рендер), M1 Max, без стартовых роликов. Разброс между повторами — около ±2%.

Профиль (xctrace) до изменений: главный поток упирается в CPU, GPU 3 мс. Сцена обходится трижды за кадр (основной вид, тень `00625300`, отражение `00622f80`), около 650 отрисовок и 450 тыс. треугольников за кадр; скиннинг и габариты мешей на CPU; `0060d260` пересобирает индексы на каждую отрисовку.

### Результаты

Итог без ограничения кадров (`frame_limit` 0 в профиле бенчмарка, `BENCH=bench-profile-uncapped`), по два прогона вперемешку. С ограничением 60 fps у дисплея 60 Гц кадр чуть длиннее 16,7 мс пропускает слот, и fps около этой границы плохо отражает разницу CPU — ранние ночные цифры ниже снимались так.

| Сборка | CPU на кадр | fps |
|---|---|---|
| integrate (до ночи) | 28,2 мс | 43,0 |
| perf-night | 25,9 мс | 45,9 (+6,5%) |
| perf-night + `RECOMP_CPUID_SSE=1` | 22,2 мс | 54,1 (+26%) |

Промежуточные замеры (с ограничением 60 fps, поэтому только для порядка шагов): integrate 28,7 мс / 42,6 fps; страничная защита, фиксированная база, подсказка возврата, кеш ключей шейдеров, синхронизация только читаемых байтов — 26,7 / 46,4; то же с SSE — 23,9 / 51,6. Позже: `lean_calls`, повторная синхронизация открытых страниц только после Lock, выгрузка изменённых участков вместо всего промежутка (31,6 → 6,4 МБ за кадр; без ограничения кадров 52,0 → 54,3 fps).

Отдельно (A/B по два прогона на сборке без изменений кодогенерации): `RECOMP_CPUID_SSE=1` +10% fps, `gfx_low_ram 0` +2% (на грани шума), вместе +11%.

### Что сделано (коммиты в perf-night)

- **SSE в CPUID** (`[game] cpuid_sse = true` во всех трёх играх с 20.10 по решению пользователя; `RECOMP_CPUID_SSE=0` выключает на прогон). Игра (флаг `0114a088` = бит 25 EDX, пишет `00480830`) и granny2 (`50076498`) проверяют только SSE и переходят на свои векторные пути: скиннинг `0066f600`, разбор вершин, выборка анимаций. Транслятору не хватало пяти инструкций (MOVHLPS, MOVLHPS, MOVNTPS, CVTPS2PI, CVTTPS2PI) — добавлены с проверкой по Unicorn (ничьи, NaN, выход за int32). После перегенерации ловушки остались только в ветках AVX рантайма компилятора. Картинка на карте проверена по кадрам. **Кандидат на включение по умолчанию** после проверки боя, города и роликов.
- **Страничная защита «ленивых» буферов** (`[translate] write_track = "protect"`). Переведённые записи больше не сравнивают адрес с отслеживаемым диапазоном; буферы защищены от записи целыми страницами хоста (16 КБ), первая запись в кадре ловится сигналом и снимает защиту до `Present`. Около 115 сигналов на кадр. Сама по себе дала около +2%: профиль приписывал `recomp_track` 19%, но это в основном стоимость самих записей.
- **Фиксированная база памяти гостя** (`[translate] fixed_guest_base`, только macOS): арена на 1 ТиБ (`0x10000000000`; ниже `0x7000000000` macOS подсказку игнорирует), переведённый код адресует её константой. Около +1%: внеочередное исполнение M1 почти прячет лишнюю загрузку указателя.
- **Подсказка возврата** (`[translate] ret_hint`): каждый CALL кладёт адрес продолжения в `X86.ret_expect`, функция берёт его на входе, RET с тем же адресом возвращается без поиска по таблицам. Вместе с правками отрисовки ниже — около +6%.
- **Путь отрисовки**: ключ шейдера считается один раз на шейдер (игра меняет шейдеры ~700 раз за кадр); на открытой в этом кадре странице синхронизируются только байты, которые читает отрисовка, и только если с прошлой синхронизации был Lock (проходы тени и отражения перерисовывают те же вершины: 72% сравнений были равны); в GPU уходят участки изменённых страниц, а не весь промежуток между первой и последней (`RECOMP_D3D9_UPLOAD_RUNS=0` возвращает старое).
- **`lean_calls`**: переведённые вызовы без проверок профилировщика и frame watch (две глобальные загрузки и сравнение EBP на каждый вызов); `RECOMP_PROFILE` и `RECOMP_WATCH_FRAME` теперь требуют сборки без этой опции.
- **Инфраструктура**: счётчики кадра в логе (`RECOMP_D3D9_FRAME_STATS` или `RECOMP_FPS_LOG`: отрисовки, треугольники, блокировки буферов, состояния, сигналы защиты), `RECOMP_UNSEEN_FPS=0` для замеров за закрытым экраном, клики автоввода в долях окна, скрипты `mapcpu.sh`, `abmap.sh`, `smoke.sh`, `framecmp.py`.
- **HoF и ToE**: включены те же флаги кодогенерации, что у базовой игры (`flag_liveness = "cfg"`, `reg_cache`, `write_track`, `fixed_guest_base`, `ret_hint`). Дымовой прогон меню (`smoke.sh`, свежий профиль, 3D-сцена меню, CPU на кадр за 25–45 с):

| Меню | integrate | perf-night | perf-night + SSE |
|---|---|---|---|
| Повелители Орды (HoF) | 24,2 мс, 46,5 fps | 18,5 мс, 58,8 fps | 17,4 мс, 59,6 fps; после `lean_calls` и правок выгрузки — 16,4 мс, 60 fps |
| Владыки Севера (ToE) | 15,0 мс, 60 fps | 12,0 мс, 60 fps | 11,3 мс, 60 fps; после `lean_calls` и правок выгрузки — 10,1 мс, 60 fps |
| Базовая игра | — | 6,9 мс, 60 fps | 6,7 мс, 60 fps |

  Кадры меню совпадают с integrate (сверено глазами по листам кадров); падений нет.

### Что не сделано и почему

- Нативные замены `0066fc60`/`0066e070`/`0060d260`: с SSE игра сама берёт векторный скиннинг, а сборка индексов после страничной защиты стоит ~3%. Отложено до профиля с SSE.
- Повторный обход сцены тенью и отражением, склейка отрисовок, прореживание анимации дальних объектов — меняют поведение игры, только после решения пользователя.

### Правило с 20.10: без компромиссов

Производительность — только за счёт нашего кода (транслятор, рантайм, слой D3D9→Metal, нативные замены с тем же результатом, перенос работы на GPU), а не за счёт графики и поведения оригинала. Поэтому прореживание анимаций (`RECOMP_HOMM5_ANIM_LOD`) выключено по умолчанию: модели анимируются каждый кадр, как в игре; `=1` включает его как опцию (на отдалённой «Битве полов» оно давало 54 → ~63 fps). Без него ToE на отдалённой камере на Mac — 25–29 мс игры на кадр (~33–40 fps), неровный темп кадров при движении камеры за героем виден как рывки; цель — 60 fps честными оптимизациями (списки отрисовки 26%, проход тени 21%, выборка анимаций 17%, путь отрисовки kit 10%, скиннинг на GPU).

Исправлено 20.10: утечка командных буферов Metal на игровом потоке iOS (02816a6; телефон закрывал игру в бою ToE), замирание моделей при прореживании (31c98da), загрузка 2D-текстур без ожидания потока рендера и лог долгих кадров `RECOMP_D3D9_HITCH_MS` (a700016).

### Профиль ToE, отдалённая камера (20.10, Mac, без прореживания)

«Битва полов» в ToE, камера отдалена до упора, 20 с Time Profiler (`toe-far.trace`), 25–29 мс игры на кадр. Сохранение для повторов — `~/Games/homm5-perf-tools/bench-toe-profile`.

Наш код (главный поток):
- путь отрисовки из обёртки игры `00508e30` (DrawIndexedPrimitive) — 9,7%: `gpu_sync_buffer_range` 2,7% своего времени + `memcmp` 2,3% (сравнение страниц) + `write_track_mode()` 0,7% (вызов на каждую синхронизацию) + копирования ~1%;
- диспетчер косвенных вызовов (`recomp_call_inner`, `recomp_lookup`, `module_index` модуля игры) — ~2,3%;
- помощники x87 (`fx87`, `fpush`, `fdrop`, `ftag_put`…) — 5,1%, больше всего в granny `50011890`;
- `recomp_rdtsc` — 1,8% (часть — прокачка событий внутри).

Код игры: выборка анимаций `CSkeletonAnimator::Update` (`005642c0`, в ToE = базовой `0067c240`) — 22,7% вместе с granny; крупные узлы сцены `0057e1d0`/`0057ec90` 31,5%, `0057c1f0` 24,7%, `0055a810` 20,6% (соответствие базовым спискам отрисовки и проходу тени — уточнить).

### SSE: что проверено

Карта (отдалённая и обычная камера), главное меню базовой игры, HoF и ToE, экран расстановки войск в «Дуэли» (Один компьютер → Дуэль → Следующий ×3) — картинка как без SSE, падений и ловушек «unmodelled SSE» нет. Сам бой (атаки, заклинания) и ролики не проверены: автоввод не подтвердил расстановку (ни клик по кулаку, ни Enter). SSE включён по умолчанию до этой проверки (решение пользователя 20.10); бой и ролики стоит пройти вручную: `~/Games/homm5-night-run.sh` (`SSE=0` — без SSE для сравнения).

### Следующий большой шаг: стек x87 в локальных переменных

Granny (анимация) и старый код игры — около 15% кадра — исполняют x87 через помощники рантайма: каждая инструкция пишет `c->st[(top+i)&7]` по динамическому индексу, перетегирует регистр (`ftag_put`), проверяет NaN и точность (`fx87`), двигает `fpu_top`. В прямолинейном коде вроде `fn_50011890` (вычитания, деления, обмены FXCH) глубина стека известна статически, и транслятор мог бы держать ячейки в локальных `double` (как `reg_cache` держит регистры), материализуя стек, теги и `fpu_top` только на вызовах, возвратах, FSTSW/FSTENV/FSAVE, FLDCW и переходах с разной глубиной. Работа на день-два с проверкой по Unicorn (у тестов есть сравнение слова тегов); ожидание — заметная доля из этих 15%.

### Профиль после изменений (с SSE)

Путь отрисовки в ките ~13% (сверка и копирование буферов, загрузка в GPU, `Batch::put`), проверка возвратов ~8% до подсказки, granny ~15% (эмуляция x87), обход сцены и списки отрисовки игры — остальное. Следующие крупные цели: стек x87 в локальных переменных транслятора (granny и старый код игры), удешевление `gpu_draw`, ленивые теги x87.

## Наклон камеры на отдалении (2026-12-06, ветка shadow-tilt)

ToE, камера отдалена до упора и наклонена к горизонту (pitch −30, дистанция 69: пределы самой игры). Было: чёрные треугольники и полосы, тени ломаются, 1–9 fps. Стало: картинка верная, ~32 fps (7000 отрисовок и 900 тыс. треугольников на кадр).

- **Причина.** Пул вершин формата 5 (`00501a40` просит 0xc0000 вершин, 24 МБ, класс 832040) не вмещает такой вид. Аллокатор `00507840` тогда вытесняет: старит все диапазоны на 5 кадров, берёт Lock без флагов (в D3D9 ждёт GPU) и раздаёт диапазоны, из которых уже рисовал этот же кадр. Начавшись, вытеснение держится: каждый кадр заново заполняет то, что вытеснил прошлый (35–40 обычных Lock в секунду, вдвое больше отрисовок).
- **Полосы.** Вершины после такого Lock уходят в свежую копию буфера, а карта скиннинга на GPU (буфер 0 vertex fetch) писалась на месте: уже поставленные отрисовки читали записи новых владельцев. Теперь первая запись карты после Lock без NOOVERWRITE идёт в свежую копию (`g_vfetch.renew`, kit/dx/d3d9.cpp).
- **Сверка страниц.** Отрисовка сверяла каждую открытую страницу между своим наименьшим и наибольшим индексом после каждого Lock: при вытеснении открыты сотни страниц, до 5 ГБ сравнений за кадр. Теперь только страницы, до которых доходят её индексы (`draw_page_mask`, `RECOMP_D3D9_DRAW_PAGES=0` — по-старому): 5,4 ГБ → 90 МБ за кадр. Проверено повершинно на вытесняющем виде: ни одна читаемая вершина не разошлась с гостевой копией.
- **Пул.** `homm5_pool_create` (замена `00504d30`, native/scene.c) просит класс 2178309 вершин (70 МБ, в 2,6 раза больше); при неудаче игра сама просит меньше. `RECOMP_HOMM5_POOL_VERTS=n` — другое число, `0` — как в игре. На вытесняющем виде 8,6 → 32 fps, обычных Lock 0. Пока только ToE: базовой игре и HoF нужны свои адреса.
- **Повтор.** Сохранение карты, `mission_camera_def_pos 50 -30 16 69`, клик по портрету героя, Home. Вытеснение начинается не каждый раз; с `RECOMP_D3D9_PROBE_HOTKEY=1` и `RECOMP_HOST_DUMP_DIR` в наших прогонах начиналось всегда.
- **Что дальше.** Оставшееся — CPU игры на таком виде: обход сцены `00541c10` ~33%, вызовы D3D9 ~30%, `005a2510` ~14%.

### Same view: 32 → 40 fps (2026-12-06, continued)

Measured with the same scenario plus `RECOMP_UNSEEN_FPS=0 RECOMP_ASSUME_FOCUS=1` (otherwise a window behind other windows is capped at 10 fps, and the game without focus sleeps 40 ms a frame itself: `Sleep(0x28)` in its main loop `004db860`). M2 Pro, two runs each, interleaved with the shadow-tilt build. No switches: everything below is the engine's behaviour.

| Build | fps | draws per frame |
|---|---|---|
| shadow-tilt (b8c703c) | 31.8 · 32.1 | 7150 |
| + rounding mode, `guest_call`, native index fill (4109b96) | 34.7 · 34.6 | 7150 |
| + MaxVertexIndex 0xffffff, sync by mask pages (c39a057) | **40.0 · 40.2** | **2000** |

- **Rounding mode.** The game sets MXCSR to truncate, so every import call wrote FPCR twice: to round-to-nearest on the way into the shim and back on the way out. The D3D9 device methods (draws, states, constants, textures, streams, buffer Lock/Unlock) are tens of thousands of calls a frame with no float arithmetic of their own; they now run in the guest's rounding mode (`fp_neutral_import`, runtime/imports.cpp). That was 4.7% of the main thread.
- **`guest_call`.** A call from native code into guest code ended in a `longjmp` through `recomp_callback_return`, and on macOS `setjmp`/`longjmp` save and restore the signal mask with a system call (three syscalls per call, once per skinned part in the GPU skinning path). The callee now gets the sentinel as its expected return (ret_hint), so a plain RET comes straight back, and the jump buffer uses `_setjmp`/`_longjmp`.
- **Index fill `00507290`.** The native path only covered fills into an already locked buffer, and every batch flush unlocks it, so each draw's first fill ran the translated original. The native path now makes the original's calls itself (the flush `00508e30` on a mode change, the ring entry's Lock with NOOVERWRITE, `0050ba90`) with the same frame, registers and return addresses, then copies the indices.
- **MaxVertexIndex.** The big one. The enlarged pool (2178309 vertices) produced vertex indices past 2^20, the device (MaxVertexIndex 0xfffff) refused one draw, and the game answers a failed DrawIndexedPrimitive by dropping base offsets from its indices for good (`00508e30` sets `010f7898`): every fill then flushes the batch, one draw per piece of geometry. The device now reports and enforces 0xffffff, what D3D9 hardware of the time reported (GeForce 8 and later; the primitive limit stays 0xfffff): 7150 → 2000 draws a frame.
- **Sync by mask.** Batches take vertices from all over the 70 MB pool, and two loops ran over every page of a draw's index span (~17000 pages). The sync now visits only the mask's pages (`PageMask::next`), and the mask is built from 64-vertex blocks marked in the same pass that finds the index span (NEON, 16 indices at a time). Checked vertex by vertex: 6.9 billion vertex reads, none differing from the guest copy.

Picture (F8 probe frames): the main view, reflection and shadow map match the shadow-tilt build apart from animation.

**User's decision (2026-12-06):** game internals may change, the picture may not. Animation LOD (40 → 44–45 fps on this view) and a reflection without particles (40 → 46 fps) were rejected; the goal is 60 fps with no loss of quality.

**Where the time goes now** (40 fps, ~25 ms a frame, 25 s `sample`): water reflection `0057a5d0` 32% (scene walk 14%, of which particles 10.5%; draw list 13%; particle drawing 5.5%), main scene walk `00541c10` 29% (particles 10%, quadtree and animation 9%, `00541640` 6%), shadow 11%, main draw list 10%, main particles 4%. By function: the `CStandardParticleEffect` particles (vtable slot 0x1c, `005a2510`) are 13.6% self time: each particle's key frames are found by binary search and interpolated, bound by memory and branches. The kit's draw path is ~15% (sync 3.7%, `mprotect` from re-closing pages 3.3%, index scan 3%).

Checked and not helping:
- **Culling the reflection by the water.** The reflection is culled with the main view's camera plus four planes through the projected box of the visible water; on this view that box is nearly the whole screen (visible water at both the top edge of the frame and the shore at the bottom). Culling by an object's mirrored footprint against the 16×16 water cells (`0057a5d0` takes their spheres, radius 8√2) drops only 4–6% of objects: the cells cover 64% of the screen. It would need per-pixel water visibility, which exists only after the main pass (a frame late).
- **`RECOMP_D3D9_RECLOSE=0`**: 40.8 vs 40.1 fps, within noise; the default was tuned on another map.
- **Compiler flags for the translated code**: `-mcpu=apple-m1` 39.9/40.0 vs 40.0 fps (interleaved), `-O3` on top no better.

Next steps with no loss of picture, by expected gain:
1. **Particles once a frame (needs a native evaluation).** Each pass has its own `NGScene::CTransparentRenderer` (the main one allocated per frame by `005460d0`, the reflection's kept); `0059aef0` (ECX the renderer, the scene object on the stack) has the effect evaluate into the renderer's particle interface at +0xc (vtable `0xf4d8d8`: slot 0 the camera at +0x40, slot 1 `0059aa30` a quad, slot 2 `0059aeb0` lighting from the light set at +0x140 through `00585b40`/`00587570`). The reflection renderer's camera is the mirrored one (up and forward flipped in z, the eye at 2h − z), so every quad differs from the main pass's: recording the renderer calls and replaying them to the second pass, with every input compared byte for byte, never applies (tried, 0 replays). What both passes share is the camera-independent part (each particle's position, colour, size and frame from its key-frame tracks); reusing that needs `005a2510` (1771 instructions, 52 calls) evaluated natively, the quads built per pass from that pass's camera.
2. **Code generation.** XMM registers and flags in function locals, as `reg_cache` does for the general registers: the particles and all of the game's SSE code go through `c->xmm` and `c->eflags_*` in memory. In `005a2510`'s generated C, 1771 instructions make 1127 `c->xmm` accesses and 1136 flag reads and writes, against 945 guest memory accesses; every guest store may alias the context, so none of it stays in registers.
3. **Vertex ranges from the index fill.** The native `homm5_ib_fill` knows each fill's base and nverts: pass them to d3d9 instead of scanning each draw's indices (3%).

### XMM registers and flags in locals (2026-12-07): +11% on the far tilted view

`[translate] xmm_flag_cache = true` (ToE, commit 90ac6fa) does for the XMM registers and the arithmetic flags what `reg_cache` does for the general registers: each translated body keeps them in C locals (`uint32_t xN_[4]`, `fcf_` … `faf_`), and writes them back to the context only at calls, returns and the helpers that may read them, and only what changed since the last write-back (a dataflow over the body's gotos and labels, per XMM lane and per flag). `xmm_f32` and its kin and `recomp_comis` have local forms (macros in `x86.h`); the shift, multiply and EFLAGS helpers keep the flags in the context on their own line. Every ToE body takes it (67978, granny2 1956). In `005a2510` the context accesses that remain are the write-backs and reloads at its calls and returns. The earlier scratch profile was gone, so these runs use a copy of the player's profile with the same procedure (load save 0, hero portrait at 74 s, Home at 77 s); its save gives a lighter view than the one measured on 2026-12-06 (about 1555 draws and 669k primitives a frame rather than 2000 and 906k). Interleaved runs on the M2 Pro: shadow-tilt `af3a4ba` 48.6 · 48.3 · 49.0 fps, with the change 53.6 · 53.8 · 54.2 · 54.9 fps. Two runs were discarded: one where the Home key was lost during a vertex-pool thrash at 10 fps, and one where the window was used during the run. In `sample`, `005a2510`'s self time fell from 14.1% to 10.4% of the game thread and all translated code from 54.7% to 50.0%. The F8 probe frames (main view, reflection 512×512, shadow 1024×1024) match apart from animation. `test_translate_insns` now runs every case with both caches off and with both on, compares the XMM registers at the return, and has a caller/callee case that carries XMM lanes and CF across calls, a branch and a skipped call.

### A denser map: the vertex pool one class up (2026-12-07): 14 → 28 fps

The player's save on Rise to Power, a tilted far view over its forests (about 1570 draws and 3 million triangles a frame, against 1555 and 669 thousand on the benchmarked view), ran at 14 fps. The scene's format-5 vertex pool was still evicting at 2178309 vertices. In this game every rigid part (`00556660`'s type 1: one matrix, each vertex lit on the CPU through `005856c0` → `00586880`) is filled into that pool. The GPU skinning path takes only the skinned type 2. So once its ranges were evicted, every rigid part was filled and lit again about every other frame: 2900 parts and 590 thousand vertices a frame, 230 vertex-buffer locks and 2300 `mprotect` calls. The fill alone was 36% of the game thread, its buffer traffic most of another 20%. The parts' own light cache was not the problem: one light context, a constant version, and every rigid part cacheable; the parts simply never stayed in the pool. The pool's default is now the next Fibonacci size class, 3524578 vertices (113 MB): 32 rigid fills and 97 locks a frame, 14.0 → 28.1 fps on the save. The class after it (5702887) gave 26.5 fps, and the benchmarked far view is unchanged (54.9 · 55.2 → 54.7 · 54.9 fps). F8 probe frames on the save: the shadow map is identical, the reflection differs in 0.03% of pixels, the main view only by animation and the cursor. At 28 fps the rest is spread out: the kit's draw path about 23% of the game thread (page sync, index scan, `mprotect`, index fill) and Granny's animation about 12% (the forest's animated parts).

### The draw path on a dense view (2026-12-07): index fills reported, no prewrite hints

At 28 fps the Rise to Power save's game thread was ~27% the d3d9 layer's draw path, and nearly all of that was index data. Heroes V rebuilds every batch's indices each frame (the native fill `homm5_ib_fill`, 3 million triangles: 36 MB of 32-bit indices a frame). The layer then read them twice more: once to find the vertex pages each draw reaches (`draw_index_span`), and once comparing the open pages against its own copy (41 MB compared a frame, 35.7 of the 35.8 MB it found changed being indices). On top of that, ~1,600 protection changes a frame came from the pool allocator's prewrite hints.
- **Index fills reported.** The native fill now calls `d3d9_index_filled` (native_seam.h) after each copy, with the lowest and highest index it wrote, taken in the same NEON loop. The layer copies the bytes into its own copy, marks them synced under the current Lock (the per-page `open_sync` ranges a draw's sync keeps), and sends them to the GPU before the next draw or Lock that touches the buffer. A draw whose index range those reports tile exactly since the last Lock takes its span and vertex blocks from them instead of reading the indices (`draw_index_fills`); anything else falls back to the scan and the compare. On the save, 1,186 of ~1,570 draws a frame, 32 MB of indices, take this path, and the bytes compared on open pages fall from 41 MB to 4.7 MB a frame. Checked with a temporary check that re-read every reported index (3.15 billion, none outside its fill's range or different in the layer's copy) and with `RECOMP_D3D9_SYNC_VERIFY=1` (0 differences).
- **No prewrite hints for ToE.** `homm5_pool_alloc` opened each new pool range's pages before the write (`d3d9_prewrite`, about 50 faults a frame saved when it was added). Since the skinned parts are drawn on the GPU, most of those ranges are never written by the CPU; each still cost two protection changes and a compare in every draw that read it. With the hook removed for ToE: 918 → 99 protection changes a frame on the save (69 faults instead), 270 → 56 on the zoomed-out map (45 faults).

Interleaved runs (M2 Pro), the build before these two changes against the build with both:

| View | before | after |
|---|---|---|
| Rise to Power save (1570 draws, 3 M triangles) | 27.7 · 27.7 fps | 29.7 · 29.5 fps |
| The far tilted view of 2026-12-06 (1995 draws, 906 k triangles) | 44.1 · 43.8 fps | 46.1 · 46.2 fps |

The second row is the view measured on 2026-12-06 at 40 fps; it reappeared because these runs' profile copy listed save 0 first. Before this, the prewrite hints alone (an existing A/B variable, `RECOMP_D3D9_PREWRITE=0`) measured 54.6 · 54.7 → 55.5 · 55.9 fps on the lighter far view (1555 draws) and 27.9 → 29.0 on the save. F8 probe frames on the save: the shadow map identical, the reflection 0.01% of pixels, the main view only where the cursor is.

### Four smaller steps on the dense view (2026-12-08): 30.0 → 31.0 fps

Profile of the installed build on the Rise to Power save at 30 fps (33 ms a frame, game thread busy throughout, render thread mostly idle): animation ~25%, the d3d9 draw path ~20%, reflection and shadow passes ~40% of it overlapping both. Four steps, each checked, gave about +3.5% together:
- **Index reports where they cover part of a draw** (b76bf5f). The leftover index scans (4.5% of the game thread, 6.8 million indices a frame) were draws whose range the native fill's reports covered only in part: batches crossing the ring's end, or begun after it wraps, where the game's own fill writes some chunks. `draw_index_fills` now uses every report inside the range and scans only the bytes between them: 0.79 million indices a frame, 1479 of ~1570 draws from reports. An exact temporary check (each index's block against the result) passed over 11.7 billion indices. A cache of whole-draw scans until the next Lock was tried first and dropped: Heroes V locks its ring before every draw, so it never hit.
- **One write of the indices** (b76bf5f). The fill writes the layer's copy of the index buffer beside the guest's (`d3d9_index_host`) instead of the layer copying 32 MB a frame after it; the pages are opened up front, the write being certain.
- **Granny's SSE quaternion-to-matrix composite natively** (dd82246). `50010900`, the SSE member of the four routines granny2 picks by CPUID, translated into 585 unvectorized ARM instructions (1.6% of the game thread); generated from its listing as one 4-lane operation per SSE instruction, same order, same FPCR: check mode compared 25 million calls, 0 differences. The other translated Granny hot spots (`5003cfc0`, `50016f40`) are mostly call protocol around calls into code that is already native; not ported.
- **General registers written back by dirty set** (7a5f524), as the XMM lanes and flags already were: a call in `005a2510` stores three registers where it stored seven. No measurable change on its own (31.0 · 30.9 → 31.1 · 30.9 fps); kept, as it does strictly less work.

Interleaved runs (M2 Pro):

| View | f11bf46 (installed) | + index and Granny steps | + registers |
|---|---|---|---|
| Rise to Power save (1570 draws, 3 M triangles) | 29.9 · 30.0 fps | 30.7 · 30.7 (31.0 · 30.9) fps | 31.1 · 30.9 fps |
| The far tilted view of 2026-12-06 (1995 draws, 906 k triangles) | 46.2 · 46.0 fps | – | 46.7 · 46.7 fps |

F8 probe frames on the save: the shadow map identical; the main view and the reflection differ only in the flicker of the fire glows, which a build running at another frame rate catches at another phase (two runs of the same build: 0.22% and 0.01% of pixels; the new build against the installed: 1.11% and 0.96%, all in those glows). Beyond this, the save's frame is the reflection and shadow passes, animation, and the rest of the draw path, none above a few percent alone: more than ~31 fps on a view this dense needs work moved off the game thread.

**Paused here (2026-12-08).** Where it stands, where the time goes and the options left, with how to measure: [fps-future-work.md](fps-future-work.md).
