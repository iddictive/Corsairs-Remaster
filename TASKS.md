# Active work

## 04 Dec · бэклог с живого теста (обломки, брызги, вода в полёте, острова)

- **Взаимодействие с уничтоженными / тонущими кораблями (`WRECK-01`, `Backlog`):** позволить стрелять ядрами/ракетами/лазером по уже потопленным корпусам (снесение мачт, повторное разрушение и раскалывание лазером или ядерным ударом), пока корабль не утонет ниже ватерлинии; опционально оставлять на плаву только **расколотые половинки** (`SHIP_CUT_FRAGMENTS`), тогда как целые потопленные корпуса (`ship_phonk_nuclear.cpp`, `phonk_ordnance.cpp`) должны естественно тонуть и тушить огонь водой.
- **Водные брызги / султаны от попаданий (`VFX-SPRAY-01`, `Backlog`):** проработать лёгкую и реалистичную GPU-механику локальных вертикальных водяных султанов и брызг при падении ракет/суббоеприпасов в воду (не 2D-пятна на поверхности и отдельно от расходящихся волн и объёмного дыма).
- **Мозаика сетки и «пластилин» воды в полёте (`CW-02`, `Backlog`):** разобрать и исправить перестройку квадратов сетки воды в динамике полёта (`SeaMorphGrid` / шаг CDLOD-блоков в `sea_geomorph.h` и `sea.cpp`), а также ползущую под углом повторяющуюся деформацию/узор волн и остаточный «пластилиновый» блеск под острыми углами (`sea_shaders.hpp`).
- **Сглаживание и контрастное освещение островов (`ISLAND-01`, `Backlog`):** выяснить причину жёсткой угловатости и резкого скачка света/теней на соседних треугольниках островов («одна грань супер-тёмная рядом со светлой») — проверить нормали/швы в `island_geometry.hpp`, `geom_static.cpp`, мягкость теней/лайтмапов и флаг `STORM_METAL_ISLAND_GEOMETRY`.

## 03 Dec · текущие открытые задачи (Взрывы-сабмодуль, Гарпун, Лазер, FPS)

- **Отдельный репозиторий для взрывов и дыма (`EX-01`, `Backlog`):** вынести визуальные/физические процедуры взрывов, ударной волны, огня и дыма в отдельный подключаемый репозиторий-сабмодуль по аналогии с `third_party/ballistic-missiles` (`iddictive/ballistic-missiles`), оставив в `Corsairs` только тонкую прослойку интеграции с Metal/Storm. Включая **пространственное слияние / коалесценцию дыма и объёмов** (при залпе сотен ракет из одной зоны вместо наложения N отдельных спрайтов/реймарчей и вытеснения старых — слияние плотности в существующие облака/воксельные ячейки с плавным ростом радиуса и насыщением плотности до физического предела). Источник: запрос владельца 03 Dec. Приёмка: отдельный репо с собственными тестами/демо, подключённый сабмодулем; в `Corsairs` нет дублирования чистой математики/параметров взрывов.
- **Реалистичная рябь и свет на воде (`CW-01`, `Backlog`):** доработать шейдер ряби/отражений в `experiments/native-metal/sea_shaders.hpp` — найти баланс между старой непериодической пятнистостью (которая лучше маскировала тайлинг, но давала странные светлые/серые пятна-засветы) и новой более равномерной рябью (которая убрала проплешины, но сделала паттерн более повторяющимся), и довести воду до более реалистичного вида без потери GPU-перформанса (~6.2–6.4 ms). Источник: отзыв владельца 03 Dec по живому тесту. Приёмка: A/B GPU-кадры без тайлинга и без странных засветов/серых провалов в открытом море и у берега.
- **Гарпун (оставлен в игре):** трос сейчас растягивается до бесконечности, нельзя нормально буксировать/разгонять и таскать корабли за собой в полёте; переделать физику троса, натяжения и буксировки (`phonk_ordnance.cpp`).
- **Лазер (временно отключён, слот `KEY_7` передан ракетам):** сделать полноценный урон и прикольную механику перед возвращением в слот оружия (`ship_phonk_laser.cpp`).
- **FPS в бою:** продолжить оптимизацию просадок в тяжёлых боях (профиль 5с CPU+GPU в дебаггере -> `Logs/perf-capture-latest.md`, см. также `CQ-01` ниже).

## 03 Dec · установленный пакет 76e35e1c… (ракеты/кассеты/Циркон/Калибр/джиттер, картечь, коалесценция и порядок дыма, свечение боеголовок, стабилизатор, вода/цунами, FPS)

Установленный `metal-engine` обновлён до SHA-256 `76e35e1cb66ddec2bb89ff885bcb83967317081c51c0761a0bd9f8de36e7e010` (`run.sh --stage-only`, `0 pending` в обоих таргетах, `codesign --verify --deep --strict` зелёный). Включено:
- `third_party/ballistic-missiles@bcbd871`: физика кассетных суббоеприпасов (`clusterAirDrag = 0.16`, ручное раскрытие только по скорости `canOpenManualCluster`, авто-раскрытие `canOpenCluster`), повышенный запас высоты «Циркона» над волнами (`cruiseSkim 16–21 м`, ближняя дуга `9–16 м`), убрана `S`-змейка у «Калибра» (оставлены прямые/плавные односторонние дуги).
- `phonk_ordnance.cpp`, `core_impl.cpp`, `s_device.cpp`: убран миллиметровый джиттеринг ракет на замедлении (точный формат `"%.9g"` вместо 6-значного `"%g"` для `MissileView`, камерно-относительный `TransformWorld` для мешей ракет, прямой `-lookFrom` в `SetCamera`, неокруглённый `visualDeltaTime` в аккумуляторе слоу-мо) + активный обход волн у «Циркона».
- `deck_camera.cpp`: оптический стабилизатор при зуме/подзорной трубе + лёгкая базовая стабилизация ~12% (8% в 3-м лице) на `1×`, слабеющая при сильном штормовом крене.
- `sea_shaders.hpp`, `backend.mm`: убран дефект плоской бирюзовой заливки на высоких волнах/цунами выше уровня камеры (`seaUnderSurface` больше не путает `viewToEye.y < 0` с погружённой камерой); корректировка ряби/отражений (дальнейшая доводка реализма воды вынесена в `CW-01`).
- `missile_trail_vfx.hpp`, `backend.mm`: пространственная коалесценция дыма (O(1) spatial hash в шлейфах/стартах + слияние перекрывающихся объёмов `clusterImpacts`), сортировка и чередование по глубине `MissileTrailVfx` / `ClusterImpacts` / `NuclearBlasts` (дальний дым больше не рисуется поверх ближнего), усилены объём и дальняя видимость раскалённых падающих боеголовок, подняты лимиты взрывов/дыма/ракет (512/4096/256).
- Картечь (`Grapes_Tracer` на все 6 дробин), трассеры дротиков, обрезан паразитный 1300 Гц писк из 4 WAV-сэмплов, убран 40 мс скриптовый фриз `NationUpdate` при залпах.
- Приёмка в живой игре (**И**) остаётся на игроке.

## 30 Nov · текущие открытые задачи (исторический снимок)

## 30 Nov · установленный пакет 5200fedd… (VFX, волны, 3D-факел, Mach, кумулятив, точность, звук, дебаггер, профайлер)

Установленный `metal-engine` обновлён до SHA-256 `5200feddf87d0fcae9811154c62400cf379b2adb5bd662b725c85df69b1eab54` (`run.sh --stage-only`, `zero pending` в обоих таргетах). Исправлены: длительность дыма `6.5–14 с` и плавный подъём + полосы на фоне воды (`cluster_impact_render.hpp`), полигональность и быстрое затухание волн (`sea_impact_wave.hpp`), 3D-струя из 3 плоскостей с кольцами Маха под реальный `Mach` и без превращения в шар (`missile_trail_vfx.hpp`), кумулятивная БЧ (`PHONK_WARHEAD_TANDEM`: ПКМ-триггер, направленный пробой без 90 м сплэша и без неконтактного подрыва), точность `Kalibr`/`Kinzhal` (`phonk_ordnance.cpp`), слышимость `Oreshnik` на ~8–12 км (`audio_voice_policy.h`, `sound_alias.ini`), и единая система ползунков в дебаггере (`debuger.c`, `debuger.ini`). Добавлен встроенный 5с CPU+GPU профайлер (`shared/perf_capture.hpp`, `core_impl.cpp`, `backend.mm`, кнопка `"Снять профиль (5с CPU+GPU)"` в `debuger.c` -> `Logs/perf-capture-latest.md`). Живой бой (**И**) и замер FPS в 20-корабельном бою остаются на проверку игроку.

## 29 Nov · единый вход для доводки игровых эффектов и звука

Поручение `Sentinel_9504a5508b00819196dd1ab7f13e920a`: один агент собирает
полный, пригодный для следующих исполнителей бэклог Corsairs; остальные
продолжают Formatry. Это **сводка существующих открытых задач**, не новый
параллельный трекер и не поручение сейчас менять игру. Взрывы, огонь, специальные
эффекты и звуковой микс пользователь по-прежнему не принял.

**Вход для исполнителя:** [актуальная передача и сценарии проверки](docs/destruction-atmosphere-handoff.md#handoff-20261129).
Статус и приоритет меняются здесь; передача хранит владельцев кода, ограничения,
входные сцены и критерии приёмки. Исторические записи ниже остаются доказательствами,
но не заменяют этот порядок работы.

Read-only сверка 29 Nov: checkout `main@70b002d`, установленный `metal-engine`
имеет SHA-256 `f89c5ad07af21263ac4c67a8456975fec0e6f76c106c819d89c045558cf7d62f`.
Он совпадает с последней квитанцией. Игра, GPU-пробы и звук в этой сверке не
запускались. Новый код, сборка, установка или релиз не выполнялись. Совпадение
файла не означает приёмку внешнего вида, слышимости или полного боевого FPS.

Обозначения: **П** — сообщение игрока; **К** — установленный по коду путь;
**Ф** — ранее сохранённая изолированная проверка; **Д** — доставка подтверждена;
**И** — приёмка в нужной игровой сцене. Отсутствующая **И** не превращается в
«готово» из-за **К/Ф/Д**. Приоритеты ниже относятся к игровому представлению,
не к реальной технике или изменению боевой модели.

| Приоритет / ID | Что остаётся довести | Фактическое состояние / следующий результат | Будущий владелец |
| --- | --- | --- | --- |
| P0 / CV-01 | Пропавшие открытия и контакты; в одной сессии новый, старый или отсутствующий эффект | П; К разделяет event/receipt/cull/fallback. Ф проверила эти ветви, но не объяснила конкретный пропуск. Получить связанный witness одного существующего события от producer до видимого кадра. | Event → VFX bridge, затем renderer |
| P1 / CV-02 | Огонь на воде/берегу: низкая детализация вблизи, полосы, огромные оранжевые лопасти, несовместимый вид путей | П; Ф/Д последнего компактного огня есть. И открыта. Сравнить основной, compatibility и particle пути с одним входом, не перерисовывать уже принятый дым. | VFX/material |
| P1 / CV-03 | Дым после контакта, отдельный крупный plume, водяная пелена и затяжной декоративный след | Дым и большой подъём ранее понравились игроку; Ф/Д сокращения водяной оптики есть. Проверить сохранение этого вида, overlap, нормальную/замедленную жизнь и конец эффекта. | Тот же VFX/material owner |
| P1 / CV-04 | Лишний летящий акцент у focused-контакта, светлая диагональ, разрыв/излом следа, неясный конец cluster-представления | П; часть presentation fixes установлена, часть source-only. И/атрибуция диагонали открыты. Разделить contact cue, существующий mesh, trail, expiry и camera; не менять путь/скорость/момент контакта. | Presentation bridge + camera; общий файл с CV-01 |
| P0 / CA-01 | Непоследовательная громкость, провал тела звука, маскировка одних событий другими | Новая П подтверждает незакрытую приёмку микса. Старые asset/PCM проверки не доказывают полный бой. Получить одинаковый postmix и прослушивание одиночной и плотной сцены, сохранив Shtorm. | Native audio/mix |
| P1 / CA-02 | Обрыв launch → motor, пропущенные/дублированные контакты, повторные хвосты, аудио не соответствует видимой фазе | К/Ф отдельных маршрутов есть; dedup `ship_sink` доставлен. Проверить timeline, очереди, admission, pause/scene exit и `interceptionFragment` отдельно. «Рассинхрон громкости» не считать измеренным A/V offset. | Тот же audio owner, контракт с event owner |
| P1 / CP-01 | Обугленный корпус, отсутствие видимого перехода в wreck/sink; повторные взрывы на уже тонущем корпусе | One-shot script Ф/Д; generic destroyed-hull fallback Ф/Д в предыдущем пакете. И остаётся открыта. Сравнить живой обугленный и уже уничтоженный незащищённый dummy; не выводить смерть из цвета. | Существующий ship state → presentation owner |
| P1 / CQ-01 | Просадки/фризы в бою и касании; качество зависит от масштаба/режима | П; маленький silent fixture не воспроизводит полный бой и получил ноль arcade damage callbacks. Нужны paired full-frame/CPU/GPU/audio наблюдения, не отключение деталей ради среднего FPS. | Performance/acceptance integrator |
| P2 / CU-01 | Реальная читаемость названия режима, возвращение follow-камеры, значение по умолчанию и настройки | Новое значение по умолчанию `1` и пять локализованных receivers уже вошли в пакет; не повторять старое «всё ещё 10» как доказанный дефект. И на свежем профиле/сохранённом явном выборе и нужном HUD ещё нужна. | UI/camera owner; без изменения сохранённых предпочтений |

**Порядок:** CV-01 и CA-01 дают два независимых диагностических результата.
Затем CV-02/03 одним владельцем общего shader, CV-04 после атрибуции,
CA-02 тем же владельцем микса, CP-01 после события состояния. CQ-01 собирает
сопоставимый baseline и принимает полный пакет; CU-01 проверяется на том же
разрешённом входе. Сейчас это будущие назначения, не запущенные дополнительные
агенты. Ни одна строка не закрыта этим документальным аудитом.

Соседние жалобы на траекторию/скорость, физику столкновений, защиту/управление,
разрушение/водоприток, небо и острова остаются у прежних задач ниже. В этой
передаче сохраняются их зависимости и входы, но косметические исполнители не
получают разрешения менять эти механики. Статус исходников, установки и реальной
приёмки вести отдельно. Единственный текущий результат этой задачи — обновлённые
`TASKS.md` и существующая передача; никаких новых веток, worktree или релиза.

### 27 Nov · verified local install, remaining work still active

Resume gate: a previously open game later exited naturally and the focused package below installed in that window. A fresh instrumented two-ship diagnostic refused to start before allocating scene resources; do not close the game or install over it. On the same Mac, after natural exit and normal kernel pressure with at least 60% reported free headroom, run the prepared quiet eligibility trace. The isolated runner stops on a game launch, warning, swap rise, timeout or excess RSS. The purpose is to explain zero arcade damage callbacks, not to change gameplay until the owner/rule is shown wrong.

Follow-up native fixture: three actual high-speed rebounds in ordinary and arcade modes; white-box contact cost and full frame times [retained separately](docs/evidence/player-feedback-20261127/README.md#hidden-collision-fixture). No multi-second hitch on contact in this silent two-ship proxy. Ordinary damage event checks passed; arcade had zero damage callbacks despite physical rebound, and its damage assertion failed. Next: verify arcade eligibility and add full script/audio dispatch, then run a representative battle before changing physics or closing.

Single owner: Astra. Latest signed Mac engine `f89c5ad07af21263ac4c67a8456975fec0e6f76c106c819d89c045558cf7d62f` contains one coherent local patch for oversized ordinary fire and lingering decorative optics over water. Actual compiled Native/Performance receivers and the strict on-disk signature were verified without launching the game. The existing soot, large plume, focused/other styles and splash fallback are unchanged in their checked paths. [Verification and rollback](docs/evidence/player-feedback-20261127/README.md#compact-fire-and-water-optics-installed-together). Immediate engine-only rollback is `4794fac1…`. The player's missing opening, apparent old/new/no fire attribution, the pale diagonal and actual battle frame rate remain open.

Previous signed Mac engine `4794fac174161052bfcafe3b8d04a1e2740bf452224b28298f1c12493eed9039` is the prior coherent local patch for redesigned ordinary surface fire/smoke and a water-specific fallback. The fallback script is installed in both app and dev (`1eb1610451d4524b35b52c831d587c9674c852fda0c01afac815211c857a3121`); no other scripts or assets changed. [New art, exact visual receiver and delivery evidence](docs/evidence/player-feedback-20261127/README.md#ordinary-surface-art-and-water-fallback-installed-together). The player’s exact shoreline shot and individual missing-water events still require in-battle acceptance. Immediate rollback is `0be5882c…` with the prior script; the earlier `ca287bd5…` rollback is retained too.

Previous signed Mac engine `0be5882cad8fe3f6ce5049bdd5fbbacf0966f7c2777ec1009a4032fdf5dc7e95` is the prior coherent local package of close ordinary fire, motion-aligned post-impact smoke, separate grounded large effects, nonblocking sea-load preparation and the destroyed-hull fallback. [Exact combined receiver and delivery evidence](docs/evidence/player-feedback-20261127/README.md#coherent-effects-and-wreck-local-install). Immediate rollback `ca287bd5da222a67e44c6cf95ce683eeb4100097cbf3b83ed080ae8ca7f7d8c6`. The selected fresh menu default, existing camera/zoom, five localized receivers, raw volume files, ordinary trail, and one-shot wreck script `b33162eb` are unchanged. Only the app engine changed; dev inputs, played settings and saves untouched. The real battle, user's actual camera/LowRes and large overlap or generic sinking cases other than the reproduced failure remain open.

Latest same-build QA: the console was locked and its display inactive, though no game was running and native memory admission passed. The shipped launcher staged a private throwaway profile with an empty SAVE, independent settings/userdata, only read links to shared assets, and all five exact installed resources. It did not run the actual selector, HUD, or battle. Recheck an unlocked idle desktop and the same resource/ownership gate; start only under the disposable profile, generate the test encounter there, and compare the selected cue with the ordinary cue without using a player save. See the [ordinary-effect intake](docs/evidence/player-feedback-20261127/README.md#ordinary-contact-replay-intake) for separate producers, exact trail vs impact dependencies, and frame witnesses.

### Latest owner reports · sinking wreck, follow-camera keys and hit art


- **Played `4794fac1`: preserve current smoke and the large rising volume; flame and water-tail follow-up** (`Sentinel_1dbc7f36b2a88191864d84b12347ee8b`). The owner likes the smoke and the large rising volume. Some contacts show no flame, and some close flames look low-res or pasted in steps; neither UI selection nor that perception identifies a route, output raster, scale or missed receiver. Compare the same already-reported decorative event by style/surface, near and wide, normal/slow, separating live native front, older volume/particle fallback, proper scene occlusion/admission, and genuine lack of a contact. Water splash-only is valid on the existing fallback; do not force universal flame or change contact mechanics. Separately trace the visually lingering wave: distinguish local impact accent, large-effect scene-only optics and ordinary water wakes/reflection, measure the observable decay and cost on the matching owner, and change only a proven cosmetic tail. Keep accepted smoke, large volume, trails and unrelated marks unchanged. No sample from the player's current run or new release claimed; wait for a natural idle Mac before windowless comparisons. `Sentinel_afbaddfb9c2481919cf23eabafc40c02` confirms old-looking, new-looking and absent fire in the same session, not random execution. Separately a projectile-looking cue appears near the focused contact. Compare the known depth-clipped glint, legacy visual, and existing mesh/trail render gates in isolation before suppressing any presentation. The next screenshot (`Sentinel_9c9de2b979808191a936c9f7a438be54`) separately shows a huge orange group crossing the waterline behind the ship and a broad pale diagonal with a teardrop on its left end. HUD selected «Кинжал (Кумулятивная)» and lists x0.1, not the event identity or render mode. Neither this capture nor the speed report proves which cue, actor or path produced either mark. No flight, targeting, damage or contact rules are part of this work. [CPU-only fire-footprint rehearsal](docs/evidence/player-feedback-20261127/ordinary-flame-footprint/README.md) exercised the exact installed material and a separate visual footprint candidate. It preserved ordinary-size and settled-smoke output exactly (108 of 180 cases) and kept oversized contact fire visible without the same coverage. Follow-up installed as `f89c5ad0`: the real renderer reproduced the oversized shape without a sprite, and compact fire reduced visible coverage in both modes. Settled smoke and all 136 neighbor frames matched exactly. Decorative water optics alone were still visible late; checked and shortened only that color/refraction tail. No change to the shared water-height sampler or original fallback. The disposable native fixture distinguishes receipt, cull, and existing fallback, but cannot attribute the player’s absent opening or pale streak.

- **Actual low shoreline view after the combined package; ordinary fire/smoke art rejected again** (`Sentinel_d7c462721834819188eea177fc78cf44`, `Sentinel_68d910b546788191918383633ce23570`; capture checksum and crop coordinates in [art intake](docs/evidence/player-feedback-20261127/README.md#fourth-played-shoreline-rejection)). In this played view the yellow/orange light spreads into one translucent smear across the shore and water; it has no distinct short flame edge, overlap/occlusion structure or clear gap from the peripheral haze. Separately the owner says the subsequent cloud does not read as smoke; this single fire frame does not show or attribute the later phase. The time HUD lists x0.1; HUD selection and one FPS number do not establish actual FX event or chosen graphics preset. Prior signed package is the comparison, not acceptance. `Sentinel_0e24fd0d58f88191a5a14633c0c47163`: the current effect is not recognizable as fire or smoke at all, regardless of blur. Change source representation and phase forms if needed; 64³ is an old format, not an art constraint. No magnification of the same shape as a substitute. Keep ordinary trail, focus art and world timing unchanged. Compare the same shallow shoreline composition with actual scene depth, isolated emission versus cinematic glow, rooted water silhouette, ordinary rise and settled smoke, near and wide, Normal and Performance, with continuous normal/slow playback. Do not treat another luminance/threshold adjustment as redesign. `b0acf89` is now installed: separate continuously evolving fire tongues, separately shaded soot, no dependence on the 64³ keys for this ordinary shader. Existing older volume remains the compatibility path. Windowless Normal/actual Performance comparison passed with no fallback, sampled slow and normal motion, and 136 neighboring frames retained bit-exact pixels. The real battle remains open.
- **Rising smoke looks like a crossfade and close fire appears one-pixel** (`Sentinel_878f7dc4920881919a44a61976cace88`): two independent failures. Smoke is the rising after-contact cloud, not the accepted trail; compare its actual medium/FX owner, stable anatomy and local motion at ordinary and slowed playback rather than relying on non-identical frames. Fire: isolate coarse RG8 temperature or source sampling from the reduced render raster, final upscale, lighting saturation and legacy fallback; test the same near shot at Normal and actual Performance. No trail changes or closure based on scene brightness. Both are in the next coherent bundle, with the large effect visually distinct from ordinary. Installed as part of the combined package: `8a26341` corrects demonstrable highlight clipping and adds bounded close-volume detail; actual 2048×1284 Normal and MetalFX are compared, but very close fire still has coarse volume texture. The ordinary rising-volume centroid-warp experiment increased the measured post-alignment residual and was removed. The subsequent offline local-motion bake is better on all 32 rendered withheld-key comparisons (21–43% less absolute RGB error); the exact combined installed receiver also proves correct data enables alignment without fallback, and real gameplay perception still needs acceptance. `5b3f5c7` changes the separate large procedural surface effect from global ball→cap shape blend to continuous connected footprint, rise and soot roll; user-specific replay still open. Unknown/air remains unchanged.
- **Ordinary water/shore torch and inward image pull:** the owner rejected the actual played silhouette, pale haze between overlapping actors, and ambient scene pulling inward (`ad39b6c0d2608191b5d03b9846f4b686`). Artwork now has a low expanding and asymmetrically crowned fire body, more localized base, and a brief optically local accent rather than resampling the shore/ocean image. Exact installed candidate and controlled normal/Performance GPU outcomes above. White trail/cloud overlap was not attributed from captures, so no unrelated flight art changed. Actual in-battle acceptance, player LowRes, the separately requested large effect and other producers remain open.
- **Fresh menu value and destroyed-but-afloat hull** (`a0182136577c8191b293dd346f5e0e61`): a fresh selector must show `1`, not `10`, while an explicit saved value remains unchanged. Installed in `ca287bd5` with native and script defaults matching. Exact installed shipping script, actual Script VM and native configuration receiver test cover new value `1` and preservation of explicit `7`. Independently verify the reported already-destroyed regular hull in the actual game. Installed Script VM sent one message with a positive existing sink rate after zeroing HP, and rejected protected targets; the exact old native object was reproduced from the corrected 20:47 tree and already contains malformed-rate recovery from `41e4ca7`. No duplicate fix or balance change. The ordinary aftershock fix is separate. A separate conditional failure is reproduced and installed in the combined patch: an already-dead hull with a retained rigid/flight owner can stay frozen on any rejected rigid step, because the held owner gates the main native sink out. The candidate retires only that failed **destroyed** rigid state and returns the last pose to the ordinary wreck sink; living retry and natural water handoff pass the same test. The windowless test linked the actual staged ship archive and passed both the defeated fallback and living retry. This is not yet proof of the owner’s specific battle scenario.

- **Wrecks repeatedly explode while sinking.** The previous installed `Ship_DetonateSmall` callback posts itself again while the wreck is above the existing depth cutoff. Source preserves the initial burst and one eligible delayed accent per sinking hull; the pending callback consumes its local allowance even if already submerged, and the ordinary ship mount clears the containing sink state. Live hull slot reuse cannot fire a delayed effect. Separate wrecks, the real sinking transition, other bursts and audio stay unchanged. The actual Script VM reproduced the recurring callback on installed bytes and passed the candidate. Installed in the played app and main dev as script `b33162eb` with no native change in that transaction; the later camera update retained it. [Exact delivery and VM evidence](docs/evidence/player-feedback-20261127/README.md#repeat-wreck-bursts). Actual battle replay remains open.
- **Following-camera zoom: specifically Z and X.** The exact native file linked into signed `4b0d0746` lacks a Z/X spectator consumer even though the wider checkout has one. Its wheel also ignores successive active frames, and the inherited 45-unit floor swallows both first wheel directions in the default close view. The scoped candidate takes tap/hold for both keys and counts accumulated wheel movement, on the displayed pose only; the covered deck holds its prior lift while the spectator owns those keys, then automatically yields to its existing bindings. Plain hull orbit, deck walking, menus and manual-control ray remain independent. Installed with narrow two-member native package and companion control bindings after Script VM and C++ input-sampler coverage. Actual in-game physical inputs and A/B remain open.
- **Recent live feedback: keep the follow-camera distance between views.** `16e7a71465e081919ce1d028a9cff8af` says Z/X moves the view but a new viewed object makes him tap again. The exact installed camera zeroed both target and displayed zoom on each new sequence; exit clears the sequence and therefore also caused the reset on re-entry. Only the spectator now retains its selected relative zoom on the same sea camera, without persistence to disk or modifying ship/deck/manual lens behavior. On the headless input-state fixture, a second object while smoothing and explicit exit/re-entry both retain the chosen distance, Z/X and accumulated wheel input still work, and independent neutral framing remains. Installed as `9471703c`; verify actual next object, explicit exit/re-entry, opposite adjustment and adjacent boat camera in a live run.
- **Recent live feedback: fire or smoke looks like a stepped, pixelated sprite in LowRes.** `16e7a71465e081919ce1d028a9cff8af`, `81aefa1df61081919297c0e765ae0c61`. Compare actual selected mode and surface for the same hit with the validated native branch, stock fallback, and matched-resolution render (internal scale versus small output). Separate elapsed-time/shape change from upscaler artifacts. Preserve the shockwave, art of the ordinary trail, and true failure fallback. No brightness-only acceptance. Runtime trace of that played scene is absent; the currently observed symptom does not identify a route.
- **Actual shoreline screenshot (owner's LowRes/style follow-up):** repeated horizontal orange slices above/below the center; flat, blurred orange core; broad pale veil across foreground water. HUD family selection and 78 FPS were only in-frame labels, not effect identity, running build, exact raster mode or performance sampling. Don't commit the player's capture. At matched shallow close framing, the existing GPU volume reproduces the same kind of striping in native and MetalFX Performance without a sprite, so correct that proven alias first. Keep the shared GPU path and existing visual IDs; water and shore have distinct authored profiles, air retains its existing voxel material. Keep pressure, control zoom, accepted trail art/continuity and true fallback untouched. Signed local build `8d60281c` carries the art correction. The foreground veil may be a separate emitter in the real shot; don't mark it fixed without route evidence. [Close shoreline proof](docs/evidence/player-feedback-20261127/README.md#close-shoreline-fire-banding-on-the-genuine-gpu-path).
- **Owner rejected the art again in three played captures:** wide shore shows a faint upright orange column and a separate-looking pale cloud attached visually to a narrow white line; near shore shows an overlong blurry torch and bright columns; water low-angle shows an orange surface smear and several unrelated-looking white/orange arcs. No capture source file in Git. The line/cloud ownership is not established by shape or HUD selection alone. Need a compact first accent, outward articulated fire lobes instead of a sustained torch, rapid handoff to proportionate smoke anchored at the actual event, and a non-smeared water base. Compare close rock, wide shore, low water and motion at normal and game-style slowed playback. Keep existing accepted trail art/continuity, pressure wave and gameplay. Do not close on a crop or an offscreen brightness metric.
- **Scene seems to pull inward during the impact animation.** `ad39b6c0d2608191b5d03b9846f4b686`. The installed ordinary surface refraction can pull scene features toward the viewer-facing ring by sampling a shifted outward coordinate. Isolate the exact branch with the same camera, geometry, phase and authored art; distinguish it from cloud silhouette and actual camera motion. Candidate takes no scene-colour sample for that grounded preset and retains a separate depth-tested expanding optical accent. Other effect families retain their routes. Verify Normal/Performance and slow moving capture before delivery; do not infer route from a still.
- **Unexpected separate visible object on flight.** `415b95edb4fc8191b9f268058d056234` is a report, not an identified lane. Match the actual mode and moment; compare the already-suppressed focused companion with the intentionally separate native visuals, residual existing trails, and legacy fallback. Do not change movement, event/damage scheduling, or remove an independent intentional effect. Keep the accepted ordinary trail appearance.
- **Cold first use versus warmed FX cost (owner follow-up):** `prepareClusterImpacts()` first use synchronously maps two authored sequences, uploads 38 grids and builds the Metal library/target-format PSO. Find the actual sea loading/pre-ready boundary and prewarm exactly that live renderer and sea attachment format once, off the first interactive draw; no exhaustive shader permutation pass, preserve failure fallback and resource protections. Measure cold and warmed battle stages separately (CPU attach/compile/upload and GPU frame time), not from tiny fixture numbers.
- **FX look weak even outside LowRes.** Treat separately from the already-installed repeat-burst fix. Compare an ordinary contact, water contact, the «Кумулятивная» visual, and a sinking wreck in the same scene, camera, lighting and seed: Native/normal and the owner's exact LowRes mode, with the last comparable accepted capture/build as control. Reproduce where visuals turn flat/small, lose silhouette/edge detail, or smoke emerges away from its source. Direct clip: grounded entry, distinct brief light phase, legible spread or rising mass, and graceful loss of opacity; no smoke from nowhere, no unrelated actor/damage changes, no quality cuts to win FPS. Compare frame-time medians/p95/p99, GPU cost and appearance in matched actual scenes. A genuinely windowless matching Metal fixture reproduced thin ordinary smoke in both modes, then verified a brighter contact core and cooler grounded mid-life plume without changing the isolated cue or the end of the envelope. The exact visual patch is installed in the signed Mac app; actual battle validation remains separate. [Headless art evidence](docs/evidence/player-feedback-20261127/README.md#ordinary-grounded-smoke-art). Current MetalFX modes are Off/Quality/Balanced/Performance (1×/⅔/0.58×/½ scene scale); do not assume the owner meant Performance rather than lower window/output resolution. Existing whole-scene scaling places deferred effects before the upscale. Compare exact raster dimensions and paths, and keep art/scale and measured cost unaccepted until the actual receiving stages are seen.

- **Repeated rejection on installed `21ffaad0`:** «Кумулятивная» still shows a separate shaky flying visual, and the ordinary fire cloud and smoke still look old, not merely dim. In the focused lane, suppress the inherited companion only at its mesh/glow/trail presentation owners; the leading actor’s existing visual, both gameplay actors, and their contact/damage/timing remain unchanged. The already-confirmed focused contact draws one connected warm short flame, capped in visual extent, fading fully by 0.22 s; no free-flying prop is created. In the ordinary water/shore style, shorten the initial white flare, let the existing authored volumetric fire actually open in the middle of the event, then resolve into directionally shaded smoke with visible interior structure, source attachment and graceful tail. Keep one-shot wreck, adjacent styles and the accepted general trail art unchanged. Render normal and Performance at matching output; compare real close/medium/wide game scenes and the owner's exact LowRes and FPS before closing. The updated `534a6592` signed app is installed; actual gameplay art acceptance and FPS remain open. [Exact visual package and rollback](docs/evidence/player-feedback-20261127/README.md#repaint-and-trail-local-install). Independent source fix: the modern renderer no longer requires three unsampled sprite sheets or the separately owned trail atlas to avoid legacy fallback. Proved missing irrelevant art alone used to reject a valid volume; current no-atlas comparison is pixel-identical and still rejects invalid real inputs. Installed as part of `9471703c`; not an attribution of the player’s low-resolution incident.

- **Trail continuity, not a redesign.** The owner likes the current colors, dimensions, material and style, and asks only to avoid occasional visual breaks. Distinguish skipped simulation-time observations, visual segment sample cadence, finite per-cohort/presentation caps, fixed-slot far thinning, depth/camera route rejection and buffer/encoder failure. Verify sparse and busy same-run cases before changing only the evidenced break; no global cap increase, no changes to settings, exhaust styling or the simulated path. The earlier recess/source experiment remains uninstalled; do not substitute it for continuity. The existing emitter reproduced a separate clock error even at 28 samples, well below the pool cap: a synthetic visible path divided into four substeps had a 19.43-unit hole vs 5.70 unsplit, because all substeps were stamped at the frame end. The corrected source uses each observed end time (four-step hole 5.05) without changing pool size, trail art or gameplay. Exact native build/delivery and live matches remain separate.

### 26 Nov follow-up · large effect, hull state, and gameplay settings

- **Large effect over water and land** (`dde04ab56e048191bb228b7f822a9c64`, `47bd259a9a808191a4108e5b9af73660`): the ordinary shoreline art in signed `8d60281c` is a different effect. Large-smoke contact anchoring `6ca8751` is source-only. Compare the existing decorative layers on water, solid ground and unknown/air receiving paths; check contact attachment, rise, readable local wave/smoke and natural fade. No change to the underlying event or game rules. This is not closed by the ordinary contact patch or a shader-source check.
- **Hull visibly charred but not sinking** (`47bd259a9a808191a4108e5b9af73660`): test the generic preserve-versus-sink distinction using a living charred hull and a separate already-destroyed unprotected dummy. Follow the latter through the existing `ShipDead` signal and visible sinking transition, then compare the normal exception. The installed one-shot fix (`ed8c484`, script SHA `b33162eb`) only stops repeated bursts on wrecks already sinking; it does not fix or prove this transition. No game-rule or damage changes.
- **Control does not return after a water brush** (`0a750407e3248191a1959fb6d0d2dff3`): `fcb98e3` is a source-only correction for the evidenced generic player-hull input latch; standalone control-state check passed. The observed controllable entity and real-session result remain unverified. Test brief contact then new deliberate input against a sustained landing/control restore. No collision, movement-path or settings changes.
- **Game settings / mode parity** (`47bd259a9a808191a4108e5b9af73660`, `a62e8cbec0f0819199e6830588921d20`): the missing-value menu-default change is source-only; explicit existing choices were not read or modified. `c1e6d28` verifies slider-to-setting wiring and a generic visual receiver offscreen, not actual combat delivery or player/NPC parity. Keep generic setup, rendering, and actual gameplay behavior separate. No tuning or new balance shipped in the current visual/camera chain.

### Live play readback · naming, visual acceptance and outstanding lanes

`a07fce1dc6ac81918f2edf1bced84959`: still saw «тандемная». Verified separately from the observed running session: the signed predecessor on disk (`5882e485`) still supplied that wording in five paths (selector row, help text, NPC setup, battle HUD and hotkey notification). Prior `80c0de…` and `1b31cf…` specify replacement by «кумулятивная» **and** a new readable effect. The UI candidate reads one `PhonkFocusedImpact` value from the existing `RESOURCE/INI/texts/russian/common.ini` catalog in `PROGRAM/scripts/sea_phonk.c`; all five surfaces display the same localized mode name. It does not change the game’s saved/native ID, existing behavior, or locale loading. Both label and the distinct contact style are installed as one unit now; the real scenario and broader visual requests remain open.

`5f6e074a9c788191812edc00a1af066c`: keep the ordinary in-game visual in flight, then show a short, smoothly interpolated stylized fire/energy accent immediately before a contact already known to the game. No frame-to-frame twitch, lingering second actor or abrupt visual cuts. Presentation only: no new trajectory, targeting, contact prediction, physics or real-world design. Separately compare the abstract hull HP actually read by playable ships against working sources, without inventing numbers or tuning them. For exhaust artwork, inspect the hollow opening from a rear camera angle, the trail's connection and visible kinks at close and wide zoom, and whether budget/LOD/fallback/render scale causes the reported truncation. Do not deliver the wording alone or close on a static check; after a normal exit and safe resources, verify the actual selector, battle HUD and short frame sequence in a disposable game, then verify the signed local package and rollback.

The `619fc15` water/foam/lighting/material/sails/particle graphics checkpoint is in local source, not the latest signed app. Impact smoke/flame/trail acceptance and crowd/zoom/fallback reproduction are still open. The original camera/flag/audio overlay does not deliver this visual change, Harpoon accept/release, fort restoration, sail-indicator stability, or the reported full-battle frame stalls. Do not replace the player's broader files with an unqualified working tree.

`6611787afb1481919a05b620b59b735a`, `9477370b6bf0819197003cb1c5c4ffb0`, `64541d7f669c8191b3259ad08286da73`: in the shipped game the object appears to slow abruptly before contact and to arrive only from above. The owner explicitly means world-space movement, not the spectator camera, and wants to preserve the existing arc. The actual trajectory has not been captured independently. The signed patch retained the underlying native flight object; pinned and working renderer sample/presentation-axis helpers match. Verify with timestamped read-only world-space pose alongside independent camera and effect render in a disposable scene, not a change to camera, the object's path, contact timing or targeting. Do not infer one landing path from one play report.

The inspected installed launch defaults still enable modern effects. Existing renderer-level reasons for missing/reduced visuals are catalogued in the [local evidence](docs/evidence/player-feedback-20261127/README.md#27-nov-live-play-follow-up-source-only); these are source facts, not attribution of the user's specific missing shots. Base hull HP for 56 ship entries plus the fort is byte-identical between installed, dev and frozen catalogs; no evidence the latest install changed combat balance. Don't use the hull roster to infer hits-to-sink or read private saves.

Rear opening source candidate: replace the original flat colored cap with shaded recess facets at the same rear rim; unchanged outer outline, exhaust attachment and triangle budget. Standalone geometry check passed on four visual profiles; no engine build or in-game visual yet. This is the cavity appearance only, not a remedy for the reported bend. For that, compare the already interpolated body sample, the existing plume's aged history and the sprite-only fallback in the same footage. Preserve the attached first portion and verify a smooth silhouette during a turn rather than hiding the effect at distance.

`51a5aa2175148191b80552d6160a818d`, clarified by `d2ef6dfda2808191abef0717cf307c9c`: observed colored projectile apparently meet the water before its typical visual reveal, then vanish. For both affected variants, if the game registers contact before the colored sequence opens, show only the ordinary existing surface-appropriate cue (water splash vs hard-surface accent); never start the midair sequence on contact. Genuine expiry without contact is separate and should fade without a false strike. In a disposable scene, correlate actual water/solid contact or expiry with draw/LOD and frame history, and check the nearest normally opened case. No new deployment, damage, gameplay timing or extra actor. Keep open until filmed with the event/visibility witness. Fresh recurrence `Sentinel_e9eed5c51a3c81918d9217b47a75bf44`: some visibly water-bound pods disappear with no burst. Separate this from the rejected artwork. Follow the already-emitted contact notification through the visual bridge, format/depth, queue, culling and fallback; distinguish no incoming contact from a dropped visual. Changes may restore only presentation for an existing notification, never infer a contact from a visual position or manufacture one. Owner recurrence `Sentinel_1f3b3ee5efcc8191977e4b9a6672f7e1`: visual opening appears absent across the variants tried, not only water. Exact diff since `0be5882c` changed ordinary contact art and the water fallback receiver, not opening mesh or dispatch. Match separately known received/rendered/culled/fallback visual events in a disposable run; absent event remains an open upstream boundary, not a reason to change gameplay, flight or release. `Sentinel_7aae2a19b7e48191b650ecfbd720dc7a`: the fallback is not a solution or acceptance for the opening/impact main path; do not stack extra fallbacks, and keep the existing confirmed-water cue until the normal path is proven. One confirmed fallback receiver gap reproduced: the actual script used a generic blast for the water tag and no ordinary splash. Candidate reuses the existing surface particle once at the same position; Script VM installed-before/candidate-after and other three tags checked. Installed jointly with the ordinary art in `4794fac1`; exact live missing events still open. [Separate fallback evidence](docs/evidence/player-feedback-20261127/README.md#confirmed-water-visual-fallback-separate-from-artwork).


**Fresh in-game observations (Sentinel_0eeab3133478819198e31734dd5408d4; build not independently confirmed):** visible cues missing intermittently over water and land; in some water cases the model vanishes below the surface without a visible effect. The player saw missing opening most often on Shturm, a visible but slow-looking animation on Kalibr, and an overly bright flash without the expected stylized streak on the focused effect. New smoke looks better but coarse close up. Kinzhal movement slowdown was separately reported; gameplay is outside the renderer task. For the visual lane use only already-emitted game visual events and the signed cosmetic receiver: distinguish missing input from a dropped draw, then compare the ordinary opening / contact cue and accepted smoke within the same presentation path. Do not synthesize missing events, investigate weapon behavior or add another fallback. Keep these cases open; prior install did not validate them in live play.

`0a750407e3248191a1959fb6d0d2dff3`: manual flight appears to switch mode after a water brush/collision and cannot be resumed. The controllable entity was not named. In the exact installed-family **player hull** input owner, a brief synthetic water capture followed by 30 dry frames still suppressed thrust even on a new press. Ordinary fully settled landing did rearm after release. The source candidate releases only the stale hull input latch after continuous dry support; preserving resolved pose, rigid owner and sustained landing. A pre-contact held key does not restart thrust; an explicit release and new press do. The standalone input probe passes. Don't claim this fixes an observed real session or another actor's input. Next: disposable ordinary flight → single brush/dry return → deliberate activation; separate sustained wet → sailing controls/HUD → next deliberate takeoff; unrelated actor terminal exit should leave no stuck capture; no changes to collision or its trajectory.

`dde04ab56e048191bb228b7f822a9c64`, `47bd259a9a808191a4108e5b9af73660`: large fictional smoke looks thin/disconnected over water and the effect is unconvincing on land too. Existing event stores the registered world point; the surface classification was used by other consumers but was discarded at the large smoke renderer boundary. Source candidate passes that already known water/solid/unconfirmed label only to a soft decorative contact veil at the same point. No change to physical/contact, damage, timing, simulation or other event consumers. The shader bridge compiles on the Objective-C++ side and the extracted fade/footprint checks pass. Full Metal frame sequence and actual-game depth/compositing are not yet verified. Check flat water and a land slope from first visible event through rise and fade, each apart from airborne/unknown (must render unchanged) and existing lightweight overlap branch. No art closure on shape math alone.

Same live report, distinct acceptance: (1) small ordinary effects look like a tiny low-res sprite. Reproduce the exact effect with route, scene depth, native vs fallback, texture/runtime raster sizes and near/wide frames before changing material. (2) Game menu missing-value defaults in the predecessor script and native family were both `10`; both are now installed as `1` from `6efe321`. An explicit selection is preserved, and the player profile was not accessed. Do not conflate this UI provenance with calibration of the visual or damage. (3) Charred hulls staying afloat: only the generic lifecycle is in scope. Verify a synthetic living charred hull vs a synthetic zero-HP, non-protected NPC hull dispatching `ShipDead` to the AI/native sink state with visible descent, then repeat the nearest normal exception. Black coloring alone is not terminal state. No changes to damage or forcing surviving ships to sink.

`a62e8cbec0f0819199e6830588921d20` reconfirms the ordinary effect quality and distinct stylized focused-contact work above. The predecessor event caller mapped the old focused option to the ordinary appearance at contact, before the current focused package replaced that route. The separate historical two-pulse visual (`ed5fd3c`) is not connected by that call and is not acceptance for the newly requested aesthetic. UI/config check for the requested 16 and 1.0 s: on copies of both installed and local scripts, actual slider events keep the count and gap separate, display both expected labels, enable the explicit preset and copy both values to a dummy character record; the random mode does not consume that preset. A standalone visual receiver admitted 16 generic dummy flashes at both sample times with the previous batch expired; zero GPU/weapon execution. This does not prove that the real encounter produces/draws all cues. Player and NPC forms use separate settings; explicitly matching type and slider index give equal displayed configuration, but defaults differ and NPC can roll a random preset. Config equivalence does not establish effective behavior under the same equipment/difficulty. No changes to gameplay settings, weapon ranges or scheduling. Reuse the existing resume guard and capture only ordinary cue events/visibility when a disposable renderer session is safe.

`f6d49e9f80348191857c90341810707e`: not a name-only job. Source now routes a distinct warm-white contact glint and violet-edged amber streak into the real deferred Metal effect at the **confirmed visible contact point**, not the old generic blast. It fades and retracts within one short graphics record; no actor, additional flash, damage event, or movement change. Use the leading existing visual member only; early contact before reveal, later legacy contacts, ordinary effects and missing GPU support retain the old paths. This is event-bound presentation, not a change to what or when the game hits. Source routing, CPU raster, and actual deferred Metal/HUD A/B pass for water, land, and ship. Ordinary frames are pixel-identical before and after the focused cue; invalid camera invokes one existing fallback. Exact signed engine and five label resources are installed together. The real combat sequence and representative frame time are not yet verified; this does not deliver or close the larger in-flight/ordinary-explosion art pass.

`4b261ebba16c8191b9759e7823d5a52d`: aim for visibly rich, readable effects at a low shared frame cost for ordinary flashes, focused contact, smoke, water accents and fallback. Measure the same representative battle, camera/view, resolution and settings; record interval/FPS and median/p95/p99/worst frame time separately from GPU duration, queue/route counters and image comparison. No speedup claim from a tiny fixture, reduced-quality effect or CPU stack sampler. Prior player FPS remains unknown: the process closed naturally between a process check and telemetry attach; it produced no trace and no figures were inferred. In an intentionally opened game, the built-in lower-right `show_fps=1` HUD is enabled, and `metalperftrace listen --pid <game PID> --interval 1` is a read-only option for live system data. Preserve settings and saves; individual renderer acceptance does not close representative FPS or author visual quality.

## Nov 26 playable battle feedback (open)

Mikhail's `80c0de464fac8191b8e01b93e102702d`: perceived slow cluster effects
and repeated narrow RMB spread; gold stays bright against changing light; no
visible end when actors expire before contact; follow camera snaps/spins.
Tandem's extra tiny actor persists too long; want a brief abstract impact
effect with bounded lifetime and no invalid actor tracking. Check Harpoon in
live play, manual vs automatic fictional PVO/Patriot difficulty and bounded
loss/reacquisition. Preserve verified Shtorm sound; audition repeated sinking,
explosion levels/tails, and unexpectedly stacked/looped cues in-game.

Source candidate only: camera follows rendered centroid and blends spectator
handoff, not manual controls; cluster faces use scene light; no-contact
expiry emits a visual-only cue (at most one per shot per update, no new
impact/damage/audio/retarget); own squad retains the Russian tile, other
friendly ships use fictional Harbor Union. Focused native syntax and sampling
checks passed; no game/saves/installed runtime modified. Current distinct
staged Kinzhal hunks and retained evidence files remain untouched.

Tandem minimum child timeout is tracked in `307f1cef`, generic coast in
`de717f67`; separate from staged Kinzhal implementation. Existing two-contact
lifetime behavior remains unchanged pending isolated gameplay reproduction
and preserving both visible contacts. Verify RMB, cluster grouping/dynamics,
Harpoon, and manual-vs-auto actor invalidation in an isolated disposable scene
before install. Only then consider the separately requested near-water
arcade accuracy bias (monotonic, neutral outside its low game-world band);
do not use it to hide an existing manual defense regression. No tuning moved
in this slice. Offline recorded sound checker passed 32 aliases / 51 WAV references.

Subsequent candidate checks: Harpoon direct aim and flying contact now share
the nearest valid mounted receiver, with deterministic ties and safe model
retirement; helper CPU case and configured native syntax pass. No active
camera/boat scene has been operated. Manual flight remains eligible in
source for existing arcade defense; exact identity match is shot + variant,
and the generic tandem drift can admit an expired prop as a new candidate.
The current manual/auto baseline still needs a real disposable scene; no
defense bias, timing, or behavior was tuned.

Actual no-device SoundService replay with native MSG_SOUND_PLAY and existing
assets: identical sink inputs previously queued/played two voices; now
one, identical PCM to one ordinary cue and no loops. Distinct positions
0.125 game units apart and same position after 130 ms still produce two.
Shtorm's existing aggregation and audible PCM still pass, its alias/gain
and package receipts untouched. No claim that the reported battle emitted
duplicate script callbacks.


Installed as an exact, audio-only engine update on Nov 26 EST. The played app
engine matches `6a7b5c060ccd00fa2b3b5c6cea5384d9e6428410d52db288b833a3e6e8330bbc`
and its installed ownership receipt; the prior
`6bc34cf8bc7e2eec01567d520d5cc2de4912edd45045adbdfc3cf2d440018261`
remains available as the verified rollback. Strict/deep bundle verification and
unchanged audio alias hashes passed. The sequential compile/link peaked at
241/274 MiB RSS. The played game was not launched and saves/settings were not
changed. This is only the duplicate `ship_sink` report fix, not the coupled
wreck-aftershock, spectator camera, faction visual, or further playback/FPS
acceptance.

Mikhail's `6d9db84a95d8819180cbf23cbba8f2e4` follow-up: review weak bass and
inconsistent event gain via genuine postmix without changing accepted Shtorm;
plan distinct fictional path silhouettes without assuming asset changes affect
the Kinzhal turn or changing manual steering; diagnose uncertain distant boat
pop by checking actor creation vs visibility/LOD vs camera handoff; align
visible impact/smoke/fire with abstract game radius; reproduce detached/kinked
trail length and curvature. Both missing-value owners (native state and menu)
now initialize effect-strength control to 1, not 10; preserve explicit saved
settings and hand-tuned value range. Existing impact renderer deliberately
bounds its visible volume and shifts some hull effects while collision uses
the original contact, so footprint parity needs per-surface captures. Native
trail segment uses step direction for most actors while its body/motor uses
render-time axis; compare same scene frames before changing artistic width or
life. No boat lifecycle defect yet confirmed.

Mikhail's `a45c67f7f080819190b854576f6def49` fort follow-up: several
visually distinct fictional launch-effect anchors instead of one; distinguish
the fort visual/object marker from its launch effects; requests a 30/70 arcade
archetype mix. The two native fort paths currently both reuse the first
undamaged cannon position. The previous selector targeted roughly 10/90. The local source now targets
30/70 when both choices are available, retaining its previous substitute when
the preferred choice is unavailable and counting only actual launches. No proof yet
that incoming actors use that same position as their target. Keep presentation
and anchoring separate from gameplay trajectory/range and validate in the
isolated actual fort scene before claiming done.

Mikhail's `1b31cffef6e08191b710e4bde4f902ab`: verify wreck pass-by does
not repeat explosions (separate from concurrent `ship_sink`); PC RMB cluster
activation across supported variants, staggered visible expiry and no lingering
actors; tandem needs an unmistakable short contact cue; trail needs visual
continuity; verify Harpoon through actual tow/attach/release. Keep ship HP
and secondary effects a proposed abstract game-only tier matrix with default
special effect 1; no real-equipment capabilities or physics. Fort recovery
acceptance: an unoccupied destroyed fort waits about five minutes, then
recovers one visual emplacement at a time; boarded/captured cancels, no stale
timer or duplicate events. Optional ordinary NPC animation is not required.
Native partial-repair owner currently ignores non-normal/fully destroyed
forts, and legacy script separately gates recapture/restoration in game days;
do not revive fort mode by only extending the native timer.

Queued small wreck detonation was scheduling conditionally but still emitting
one full effect/sound below its own cutoff. The local script now exits before
either; also exits for missing position or inactive/reloading sea. Intentional
above-cutoff chain and initial detonation are unchanged. Does not establish
that the user's entire recurring pass-by sound came from this callback.

Mikhail's `4c095ae478f881919f5151c33ff62455` Corsairs-only note: most
impact smoke/flame looks low-res. Audit visual acceptance separately from
audio, gameplay and exhaust. Current Metal impact path uses premultiplied
1024x1024 atlases: roughly 205x205 per 5x5 flash frame; 128x128 per 8x8 wispy
frame. Atlas loader has no mipmaps, not a reason by itself for blurry closeups.
Main impact body is 64³ RG8 frames and 16-step linear-filtered volume
integration; native path rejects unsupported scene/depth targets (including
multisample) and can use a legacy effect. All seven prepared asset manifest
hashes match. Existing offscreen probe is the cheapest renderer proof after
resource clearance, then actual game route. Compare close/wide crops from
first flash through settling for planar/oversized layers, edge softness,
coarse volume bands, repetition and actual native vs fallback path before
changing source assets or the render budget. Preserve accepted audio.

Mikhail's `45b2a0107d548191977bb55db8307d98`: economical volumetric/stylized
impact look, large fictional effect warped, repeated loud wreck pass-by,
unexpected close-impact gain, and close click on a secondary ship sometimes
appears to choose another object or mountain. Distinct measurements, not one
global effect rewrite. Source: small wreck callbacks feed `ship_explosion`
(not `ship_sink`); the asset's existing game-distance curve has a broad
near end. Retained solo-voice PCM shows only ~0.8 dB attack difference
between 65 and 1050 for all three variants; no proof yet for stacked voices
in the reported scene. Wreck-only alias now uses the existing recordings,
shared group and sea-combat bus with a shorter 120–1700 distance curve. In
retained no-device solo A/B, 65 peaks were unchanged; at 1050 the three
voices dropped ~8 dB. New alias/far and shared-voice playback await fresh
no-device proof. Verify source event count, relative listener position
and final peak at the same captured instant before touching alias gain.
Manual game input acceptance must record the selected ship ID and clicked
screen position, separately from obstruction and emitted animation; test a
nearby secondary ship with scenery behind, an actual blocked click and no
valid ship. No change to profiles or flight behavior. Verify split native
volume, sprite accents and legacy branch by actual render capture, including
the larger fictional visual mode; retained captures alone are not current.

Mikhail's `8e477804834081919e42c92331d74bad` acceptance: no visible low-res
flipbook or morph; do not solve by upscaling. Compare continuous stylized
flash/flame/smoke, readable near volume and parallax, and simpler distant
procedural LOD against the same frames at the same distances. Match GPU time,
memory and deterministic caps before admitting a new renderer path.

Mikhail's `1842917516108191918dc2d9fad8afca`: «Ещё КП по Русов почему-то
при повреждении постоянно скачет вверх и вниз, блин.» Likely sail HP, exact
indicator not yet confirmed. In-battle ship icon and world-space ship marker
both read Ship.SP directly; script damage/repair writes the saved per-sail
total while native SAIL::Execute overwrites the same value each update from
mounted mesh weights and max(mask loss, saved fractional damage). These can
disagree even without repair, e.g. a legacy whole-hole mask not matching
saved fractional damage or a layout change after mast loss. Trace selected
ship, native and script SP immediately before hit, just after event, and
following frames (no repair and explicit repair separately), then choose one
condition owner without bypassing saved or mast damage. Do not smooth the
indicator to hide a data change. No actual runtime reproduction yet.

Mikhail's `b601f1cd95188191b74988e73b61e663` (likely «ядер»):
separate (1) ordinary cannonball trails weak/flat; (2) bomb trail not
visible; (3) shrapnel may contain surplus/repeated particles. Ordinary
cannonballs use Balls_Tracer.xps; ordinary bombs use Bomb_Smoke.xps. The
prepared runtime contains both, and Bomb_Smoke is a different two-layer
authoring file, not the same tracer with a color tweak. Shrapnel parent
uses Bomb_Smoke through its own admission category, shards use Grapes_Tracer
through another, and detonation fans four authored directional blast_inv
instances plus a separately rendered wave. Parent projectile emitter
is stopped on removal; no duplicate parent emitter found from source.
Compare a single ordinary ball, ordinary bomb and isolated shrapnel across
the same flight/detonation frames, next test a dense scene for admission
limits and leftovers. Record each emitter spawn/stop and distinguish parent
trail, fragments, and intentional directional accents before removing layers.
No trajectory, timing, gameplay or VFX tuning yet.

Offscreen fixture blocked deliberately: APFS clone capability verified,
but retained release receipts differ from current source in 101–122 files
including renderer/input owners. Relinking a few updated objects over that base
would not prove this candidate. No clone of game asset tree, game launch,
installed/development stage, save writes or staged index changes occurred.


Installed 24 Nov 20:13 local: `0fb4edf`, menu `8f51a21af62f`.
Balance by source and distance: one sound for ordinary water detonation;
soft splash for duds; shorter water reports for fragments; separate
heavy tails. Fixed duplicated thunder, cached re-entry routing and
deck-creak gain before playback. VM: no script errors, water event
classification passed. PCM at FX .23: ordinary bomb water report
-11.7 dB at 400m and -33.1 dB at 1500m relative to 15m. Inventory:
99 sea/UI/crew aliases and 258 package samples. Native mix scenarios
passed for cannon/launch/flyby/laser/weather/contacts/crew/UI and dense
salvos. Reactive ship jet has no dedicated sound emitter. No live
audition, launch, save or player settings changes. Five installed and
four dev receipt files and deep signature matched.

Installed 24 Nov 19:54 local: `dcf6959`, menu `6faaf8674b53`.
Follow-view publishes the camera seen by the player for both the mixer and
flyby admission; impact audio registers before synchronous destruction.
Both impact recordings now hit at 10ms instead of 70/610ms from playback.
Fixed local grouping by hearing direction; two impacts 8m to either side
separate at ~25:1 stereo. In-game message path, actual audio files and
mixer verified for own/enemy/fort cannon, rocket launches and passing,
contacts on varied surfaces, far heavy tail, laser, ambient rain,
crew/UI, and 100 duplicate vs opposite-bearing arrivals. Test listener
at 30m: 87ms; at 1500m: 4373ms. No live gameplay or device audition.
Signed install and selected delivered inputs verified. Saves untouched.

Installed 24 Nov 19:36 local: `834c086`, menu `f612d6e4ff09`.
World combat arrivals queue source coordinates without reserving voices;
the moving world-camera listener crosses the wavefront before playback.
Cannon reports, fort/air defense shots, missile launches, impact families
and conventional impacts use it; stereo UI/charge announcements are separate.
Same-type close simultaneous impacts coalesce; other bearing remains audible.
Signed install has 4 app and 3 dev receipt matches. Device-free playback via
the installed aliases at FX .23 confirmed close cannon, delayed fort
shot, two independent 2 km impact directions from 101 cues, 20 km heavy
tail, original laser cue. Live battle not auditioned. Laser uses in-game
rocket range, stronger cutting, and plays one original positioned discharge
on start. Removed brown land stamps and accidental launch-like sprays from
terminal flashes while retaining actual water effects. No saves/settings changed.

Installed 24 Nov evening / 25 Nov UTC: `3f66af5`, menu `64a4e601c9a7`.
Unified game air arrival timing (near-field onset, 343 scene units/s
outside near-field), per-family impact ranges/levels, recognizable midrange
attack, delayed directional far rumble, and audible swept pass after the
observer plane for a supersonic object. Kept cannon report; isolated
player launch voices from hostile launch admissions and offset long, weak
WAV lead-ins. Extended flyby using source pitch, end-only fade and no
hard reaping of an established passing voice. Native production-linked
test with the actual installed INI at FX .23: own launch in first 120ms,
midrange 1500m / 4.271s, heavy 20km / 58.207s, five overlapping flyby
tails after 1.5s, cannon still audible. Real battle not auditioned.
Deep signature and receipts matched. Save and auto-update untouched.

Latest local installation: `1d8d4ce` (menu `d2d95ad0117d`).
Swept trigger + moving stereo glide with tapered decay for game flybys,
continuous impact handoff, bounded strongest-arrival tail queue, fort
ignition/sonic cooldowns now tick and per-owner impact suppression removed.
Key bug reproduced on real production-linked miniaudio: with no voices
playing, graph frame counter stalled at 71520 and two delayed impacts
waited forever. Monotonic arrival clock keeps pause/revision guards and
starts previously silent graph; shipped alias config tested. Stereo
energy switched sign during flyby, end energy < .001% of peak, two
opposite-side distant impacts emitted together, player cannon retained.
Installed and deep signature verified; 2 app/1 dev witness matches.
No gameplay audition, saves, or auto-update changes.

24 Nov combat sound follow-up installed `7263bce` (menu `966cc85b5f7f`).
Muzzle report before native projectile/particles, fallback for unknown
calibre, close combat temporarily ducks looping FX, fixed complex-wrapper
argument order. Real Storm VM replay of CANNON_FIRE (48 lb player, NPC,
fort and land) passed. Production-linked SOUND bridge, installed asset INI,
and miniaudio PCM check passed for 14 isolated cues at FX .23; nearby
shot reduced water bed to 48%, FX=0 remained silent. Prior exact live
absence not captured; the previous binary also produces isolated PCM.
Verified signed one-build install, 3 app and 2 dev receipts. No game
launch, user saves, volume, or auto-update changes.

Later 24 Nov audio update installed: `4ce99ee` (menu `7d83bc55478b`),
full SHA-256 `7d83bc55478bd4c87a04237a125c0d3e911b617f89b2b735fbc685e43a12979e`.
Use renderer world camera for the miniaudio listener; wire independent
solid-terrain and fort impact cue; nearby launch/impact admission.
Native syntax, VM land+fort coordinate forwarding, 32 aliases/94 WAVs,
voice policy and offline miniaudio near/origin comparisons passed using
installed recordings (cannon, missile launch/impact, terrain, splash).
Prior runtime origin error was not captured live. One signed incremental
install; 3 app and 2 dev receipts, strict deep signature matched. No live
audition, launch, save or auto-update changes.

Installed 24 Nov: `b88c57a` (menu `c7bf2441918d9`), SHA-256
`c7bf2441918d92a289604c1d7cc81042189cb20ef171f75523972211d300419d`.
One signed incremental production build and transactional install; strict
deep signature passed, 5 selected installed files and 4 dev files matched
their delivery receipts. Includes hull-crash guard, weather controls,
player broadside/sailing mix and interior exposure. No game launch or save
changes; runtime play acceptance stays open. Prior app was `a5cec8fc0854`.

24 Nov 18:31 crash report, installed `a5cec8fc0854`: exact binary UUID
matches. Collision avoidance requested position from the other AI actor
whose hull entity lookup returned null. `b88c57a` skips missing hulls
and removes an unused position lookup. Extracted exact method replay
reproduces SIGSEGV before; after, rejects null/self/unavailable hulls and
retains prediction and all 75 ray/edge checks for a live obstacle.
Native syntax passed. Cause of the lost hull entity itself is not proven.
Installed in the update above.

24 Nov reports, included in the installed update above:
- `b0dfe03`: own ship gun reports keep the existing 3D calibre recordings
  but have two protected slots and a wider close-camera reference distance.
  Removed duplicate local rigging/wood detail requests from the legacy
  emitter when the sailing mix owns them; reduced persistent sail-motion
  and turn loop gain and bounded their fade. Splash and impact routes unchanged.
  Installed alias assets present (65/65), script VM dispatch passes own/AI/fort/
  default alias, native sound service syntax and bounded voice policy pass.
  Cause of the exact reported repeating clip is not identified without playback.
- `4edf023`: manual storm/rain strength and wind now reach the weather engine
  on ordinary return from Effects, including a close before the queued slide
  notification. VM replay: old handler failed, new passes; native inputs
  independently verified at 82% storm and 37% wind, and clear/100% wind.
  Auto, map, boardings, quest locks and explicit tsunami unchanged.
  No game launch, install or save modifications in this pass.


24 Nov, San Juan prison screenshot: washed interior on installed `a5cec8fc0854`.
Saved user color sliders read neutral (gamma/contrast 1, brightness 0),
Cinematic Interior on. `c0e6ad6` removes the stacked interior exposure gain
and contrast pedestal and limits the existing LUT shadow lift. Existing
CPU policy probe passed; neutral diffuse input .18 maps to .189 instead
of .283 at settled dark exposure, black stays black, and the 256-code
grayscale curve stays monotone. Retains light-source bloom and leaves
the outdoor/sea bypass. Included in the installed update above.
Visual check next on the same San Juan prison angle, and an exterior
control if a representative exterior is available.

Installed `2ae8a8d` (`a5cec8fc0854` in menu) with deck, rain, ship-wave,
cannon mix and the prior payload, exhaust, and splash fixes. One signed
incremental production build and local installation, app 3/dev 2 matches.
Predecessor `dd9662a9eafb`. No game launch or save modification.
Manowar specifically: the exact observed central stair leads from the
upper walking deck to the lower modelled deck. The lowest face in the
ship's authored collision navigation belongs to that lower deck; there is
no authored path for a further interior descent on the sea model. The
actual prisoner room is in separate `My_Deck` via Cabin reload. If the
player means other visible steps or a particular hatch, identify it first;
do not widen walk bounds through hulls, rails, or unmodelled interiors.
- Installed Manowar1 BSP: two directions, 122 steps each; 6/4 old rejections
  vs zero new, maximum support jump 1.77 m → 0.44 m (actual tread).
  Mid-stair acquisition and Galeon_l1 probe passed. Modelled openings only.
- Wet timber uses nonuniform hit timing/size, respects roof and camera distance;
  the same recorded deck splashes no longer use identical bright crowns.
  Metal compile/sampled function and renderer weather probe passed, no ship scene.
- Existing wave solver gets a hull-side pair of crests, trough and travelling
  field; bound crest difference ~34.5 cm vs ~0.5 cm in one CPU comparison,
  peak amplitude near prior. Preserve the separate foam/wake and check at speed.
- Ordinary cannonballs and chain shot share the same caliber-dependent muzzle
  route. Cannon headroom now weights voices by level at listener, not raw count.
  Native syntax and voice policy pass. No in-battle audition; no projectile changes.
- Prior exhaust Metal library compiled directly without rendering this turn.

Prepared, not installed: `a6e9052` plus `ee9f1f8` and `4d6b691`.
- Game cluster cases: low/slow intact contact, short camera follow, no
  coasting after an automatic miss, vertical fan instead of ineffective
  duration jitter. Native syntax passed; CPU fall checks show 0.14–0.36 s
  arrival spread across sampled scenarios. No in-battle view.
- Motor art follows visible speed and ignition age; pressure cones capped
  separately with capacity reserved for powered exhaust. Backend and
  pinned caller syntax passed, no runtime Metal render acceptance.
- Localized splash alias for negative-owner actual falling fragments and
  mast-fall cue, independent cannon mix. Audio policy CPU checks and
  samples validated; native/package preflight admitted 5 native and 2
  managed inputs. Current app still `dd9662a9eafb`.

Installed follow-up: `a9fc673` (`dd9662a9eafb` in menu). The game-only
early rising carrier may enter the candidate list for player, AI ship,
or fort when both local range and aim-point coverage pass. Existing
hostility, reachability, and sector gates remain; landing/debris and
ordinary approaches are unchanged. Extracted eligibility cases and
production compile passed; in-battle outcome remains unverified.

Collision audio: `9c9190e` removes the grounding loop and coalesces
sliding contact reports while retaining a first audible impact. Offline
rock peak reduced about 9 dB; unrelated battle FX were not changed. The
signed installed engine and both managed inputs matched their receipts
(app 3, dev 2). No live audition or changes to saved games.

Open screenshot follow-up (captures precede `280c39ee72dc`): check the
same narrow strip under the island in pre-water color/depth, post-water
color, and final composite; compare actual far plane with covered Sea
blocks. Do not infer missing geometry from RGB. If white pickups are
identified as floating cargo, resolve their SwimGoods model/material and
texture before attributing the color to lighting. No global mitigation.

## Corsairs Ultra: integrated player-visible upgrade

Open. The 23 Nov local sea-light patch below is the starting point, not
acceptance. Prioritize transformations a player can see without a comparison
cursor: atmosphere and sky, water and wakes, weather effects, ship and rigging
motion, and sea camera feel. A single integrator owns the combined native build.

### Current delivery gate, 24 Nov

Previous local installation: `2ae8a8d` (`a5cec8fc0854` in the menu). Prior `a9fc673` (`dd9662a9eafb`).
Engine SHA-256 `280c39ee72dc8088f7bd8d3a9ba3c89d5adb8f375902f20f3abd42e535924228`.
One ordinary incremental build and transactional installation passed, with
strict deep signature, engine, and two debugger runtime inputs verified
in the played app and two inputs in dev. Game was not launched and saves
were not changed. Playback acceptance, distant island edge, and white
props remain open.


Previous local installation: `66fa5d9` (`ea402a8f3d20` in the menu).
Engine SHA-256 `ea402a8f3d208414a0b3d958e291feb533e8eea39bc4227203520cee02e00eb8`.
One ordinary incremental build, transactional installation, and strict
deep signature passed. App: engine plus two selected audio inputs; dev:
both inputs. Only the reviewed committed hunk of the mixed source was
built; unrelated staged work remains staged. The game was not launched,
and saves were not changed. Live visual, audio and motion acceptance
remains open.

New live 08:25/08:40 storm captures: washed world, blue/grey floating
ship markers, flat cut beneath a distant island, long repetitive wake,
and persistent banking/bouncing at extreme speed. Treat the depth/water
silhouette separately from exposure and preserve meaningful storm haze.
Developer controls: `c9d9e91` adds independent wind and strength in Manual
and leaves Auto unchanged. Actual extracted Storm script VM cases passed
(37% wind with 82% storm/rain, plus restoration, clamps and inactive
contexts); both managed targets preflighted. `1dc9b00` retains trail
distance remainder and exact sub-frame age; 30/60/120 Hz results matched
at three speeds and separate foam patterns passed. `fce6e34` makes the
interior grade interior-only, and keeps implicit local weather out of
depth-tested stage overlays without disabling world fog. The current
graphics file was consistent with the grade being enabled, but it does
not prove the settings for either screenshot. The ruler-straight gap under
the island was measured separately in both captures; no depth evidence
yet to distinguish surface coverage from atmosphere. White props remain
unverified. `a0361da` removes the duplicated small-fragment glint only.
`cfcaad5` reduces pinned bank and second-step heave on extreme sailing;
component tests preserve low speed and actual departure and measured
18.5 to 1.31 cm per step at a synthetic 500 knots. `3cc9f77` corrects the
sign for moving tsunami front at water entry. Scoped candidate preflight
at `3cc9f77` passed for nine native and two managed gameplay inputs.
Installed as recorded above. Clarify the player's ambiguous
“Попул” before classifying it as a specific flight failure.

Previous local installation: `aff8022` (`23074aacc561` in the menu).
One incremental production engine build, transactional app installation
and strict deep signature verification passed. Full engine SHA-256
`23074aacc56157109eee1736b20d85de99d34dce9ad635f81027e5c0933ec0e5`.
The installed engine's hash plus nine selected runtime inputs matched
their receipts, and the nine development inputs matched as well.
User told it is safe to launch; no game process was launched and saves
were not changed. No public release, distinct from gameplay acceptance.

Player replay at 15:25 Boston confirms the actual build tag and menu
showing 125 FPS in that frame, not a benchmark. The menu still has flat
interior lighting: camera-relative mesh coordinates were being compared
with authored room coordinates. Continue at the window/aperture owner.
Subsequent replay: shoreline surf or another water emitter still masks
the mix independently of the lowered ship-water loop. Reactive flight
behavior and odd attitude can persist after touching down. Investigate
handoff as its own state; Shift in flight requests deliberate boost.
High-altitude dynamic-sky screenshot: distinguish a broad dark strip and
low-detail colored patches below it from an exact panorama join and from
nearby sea reflections. Active on the new installed version; do not close
with last package. Screenshot is ordinary game footage, not a runtime trace.
Open separately: visible hollow game meshes, and remaining water
interaction/wave review. Source only after the live replay: `66fa5d9`
uses authored window coordinates and aperture visibility without changing the
menu camera; `eedf7cc` removes the inverted-cloud color under the horizon;
`74919ad` + `d15cdbf` separate maritime wash, shore, and takeoff/landing
sound; `a74e565` ends flight authority on confirmed wet reentry and adds
deliberate airborne boost; `f5938d2` closes four visual model rims;
`e417493` suppresses slow game-only secondary objects on an early impact
while preserving the existing single impact. Direct UI selection/model
paths for the two air-defense appearances are distinct; no attribution of
the intermittent observed launch without the source/witness. Separately
staged inputs in the same source file remain staged, not part of that
commit. Read-only release preflight at `66fa5d9` passed (14 native and two
gameplay inputs); subsequently installed as recorded above.

Confirmed installed AIFort.c bytes match the
tracked durability adjustment; the native one-per-minute repair is
in the installed code history. No real-game acceptance for those yet.



18:38 UTC delivery update: installed local `2603d5b` in the actual Mac
app after one ordinary production build and atomic verified delivery.
Engine SHA-256 `ad7140d6916f2f839f8bf8535e8b8fd3bd883864af119f9752b52222b3cca9bc`;
strict deep app signature passed. Selected receipts and bytes matched
12 played-app and 10 dev inputs. The app was not launched, saves/settings
were not changed, and unrelated staged/working files stayed intact.
Everything below that describes `da459e8` as installed refers to the
predecessor during investigation. The reported live symptoms still need
playback evidence on `2603d5b`, not another game copy or rollback.

Live `2603d5b` follow-up, 13:39–13:45 Boston: menu screenshot confirms
the yellow utility-box leak is gone, but deep-room fill still looks heavy.
The player requests portfolio site in the top button, short Remaster build
identity bottom right, graphics defaults and visible slider detents. At sea,
bow/side water masks other sound, port/impact cues were inaudible, one
ship-to-ship contact fell to ~10 FPS, and inverted landing could retain
surface drive. Flight is otherwise working. Dynamic-sky screenshot shows
a red jump exactly at the horizon waterline plus separate near-water dirt.
No live hitch timing was captured. User also reported a separate in-game
airborne launch presentation problem; leave that open, not bundled with
the hull mechanic verification or the dirty ordnance checkout.

Source-only after this install: `fe4b240` opens iddictive.us from the top
button and displays the cached short hash of the actual Mac executable;
`8e8b66b` reduces deep-room light, `f847ba8` lowers only the bow transient
12 dB and lets its own ramp reach zero, `bbdfa4e` skips rejected Phonk mast
witnesses and adds bounded contact timing, `ae4683f` restores smooth
righting after wet inverted landings, and `3efe749` joins sea fog to sky
as far surface visibility vanishes. Do not claim the player's 10 FPS,
near-water dirt, or all combat audio fixed. Save only source while playing.
`7cb11c5` routes nonneutral gamma, contrast, and brightness through the
last Metal presentation pass; defaults bypass it. `3de4019` adds an
opt-in smooth per-alias distance curve and enables it on bow splash.
Authored asset levels and shared mixer headroom are separate; this is
not automatic normalization of all sound recordings or a global radius.
`85da8d5` keeps presenting via the original blit when the optional color
pass cannot acquire an encoder; the actual native translation unit passed
syntax checking. No graphics device probe or build.
`8ca7350` adds explicit, cancelable graphics defaults and detents without
resetting screen mode, VSync, controls, audio, or camera. Native syntax
and the real Storm VM replay passed: reset, queued events, Cancel restores
custom settings, rejected save does not apply native options, OK saves
defaults, and reopening reads the saved values. Not installed or visually
verified in the live game.

Continuation after owner request: retain one real install, no intermediate
build. Read-only installation preflight verified the installed 2603d5b
predecessor and admitted all eight changed gameplay inputs in the installed
and development targets, plus 17 native inputs, against the retained
production cache. Independent follow-through: water/dynamic-sky visual
artifacts, fort/ship-water sound paths, and ship contact frame time. Do not
interpret this preflight as a build or installation.

Integrated source included in the aff8022 install:
- `f85b588`: select the five real fort cue recordings using the fort's
  native ship type, plus distinct ship-water mix trim / range and nearby
  impact admission. The actual Storm VM preserved coordinates and ship
  routing; the offline audio graph on installed WAV measured about -15 dB
  for the looping hull-water cue without changing the shared FX control.
- `9a33ae3`: clear sea reflection cubemap gaps to weather color and keep
  near-water haze from taking mirrored photographic cloud color. CPU
  checks on four real sky sets preserved the terminal horizon; the
  reported visible panorama seam in motion remains unverified.
- `ddf6b41` and `aff8022`: skip redundant persistent mast work, prove
  common grazing release without vertex-pair roots, and retain neighbor
  collision geometry over unrelated child-node animation. Old/new frame
  outputs matched for 240 frames and 198 contacts; a 120-frame animation
  case rebuilt the neighbor shape once instead of 120 times. This is not
  a live FPS measurement. No broader combat/gameplay claims.

The player explicitly corrected delivery order: finish the full remaining
review before a single further installation. No intermediate install or
rollback. The previously played app in the observations below was
`da459e8` (engine `2ed7f2b8…`, sound script `0d42c9da…`); the latest
installed build is recorded above.
The player confirmed a successful first takeoff and no FPS collapse
during the subsequent interruption. The 12:19 local flight log confirms
`phase=flight reason=nearby ship collision material unavailable` repeatedly
after that takeoff, not the preceding own-hull preparation failure.

New live feedback: strengthen composition of the menu's actual ship scene;
chase orbit can pass through port geometry; Q/E does not visibly rotate
the flying ship, no usable pitch reversal, rotation should be hull-owned;
check fall scale and water-entry oscillation. Keep verified FPS behavior and
launch from water. Do not move the camera target or change gravity blindly.

Menu correction: the player explicitly rejected framing as the issue.
Keep the original camera/lens. In the actual `MainMenu/MainMenu` mesh the
27 materials have zero authored self-illumination and there are no embedded
lights. The inherited renderer cuts off directional light at z=22 (outside
the room), leaving diffuse fill unrelated to the visible harbor opening.
Treat the visible window as daylight key, with soft reflected bounce and
real shadow separation; preserve the existing visible night lantern and
the exterior harbor, menu text/layout and all other scenes. No separate
install or game launch.
Player screenshot at 12:43:58 local on the installed version: bright
daylight behind the table, but bright near vertical table apron facing
the camera and two hard-edged yellow-white quads visible below it.
Verify both at the same menu daylight and original lens. The window
relight `e686294` is not installed. The separate quad fix `808a728`
suppresses a solid checker utility box in the room, identified by rays
from the actual screenshot and validated against the geometry behind
it. Both source fixes need the same live daylight comparison; keep the
original camera.

Track follow-up separately from live acceptance: wake cross-flow placement
and thin keel fade; authored cloud join (measured source and actual MSL);
calm-water fine slopes (actual Metal gate); ordinary spray dust; generic
water landing/contact ripple; horizontal towing/cable; real-sea neighbor
flight collision; wetness receiver and deck treads; weather controls;
menu framing and port camera. The water halo and contact now sample the
same world XZ as the projected hull after coordinate recentering. The
weather terrain grid gains an empty border for a continuous storm-fog
height field; the existing 30–40 km island fade and draw range stay intact.
Remaining visibly unresolved: exact colored glints/halo appearance,
fire/smoke pixel quality and heavy effect dropout,
rigging without MSAA, coastal foliage with water visibility and far island
continuity, actual contact jitter/timing, ship/actor wetness and wind,
complete positional mix, and all untouched balance points. A source fix
or test fixture does not establish that the player's scene is fixed.
Follow-up source-only checkpoints: `782b054` avoids duplicate ordinary
contact broadphase; the capped fixture did not reproduce persistent jitter.
`63a00a5` prevents delayed environmental audio from becoming an immediate
cue on queue saturation, and retains authored time if filtering fails;
this is neither a complete mix pass nor a microphone feature. `5998045`
smooths both the face join transition and the bound/unbound horizon fog;
actual shader device validation for that commit was not run. `531bf2f`
keeps distant foliage color and depth coverage in sync, and `7485d77`
retires spent ship smoke/fire emitters. `9c33e9b` reaches the existing
K2 magnification path for the actual ship emitter; all three 64×64
atlas frames match the shader guards. In-game plume quality and broader
effect dropout remain open.
Source-only `7ff34e1` feathers distant thin rigging, `9d2198a` lets
wind strength shape flags, `41eb76d` keeps wholly off-range fire
volumes out of the shared smoke backing budget, and `d4c6b66`
restores formerly muted positional bow/landing water cues. Packaging
preflight admits the four owned scripts/INI and two new audio assets in
both targets without writes. `3f89e75` adds exact pre/post verification
for selected built shared headers and techniques in the same install.
`9e0acd8` reduces over-saturated small crests in calm and restricts storm
foam to higher ridges. `d91286a` enables existing rain-film receivers in
Legacy Lighting without changing dry legacy defaults. `e16a817` separates
airborne spray tint from water tint. `f144cbb` aligns the storm terrain
field with island atlas placement, but does not establish the cause of
individual distant geometry popping.
`88a93d5` reuses the first successful hull prediction on shore-clear
frames, after restoring transient ship flags. A wide synthetic sweep
used 216,000 frames at production solver limits and did not reproduce
the persistent player stall; still needs the real scenario after install.
The fog/water tree conflict comes from translucent distant terrain writing
opaque depth before sea refraction; keep it open for a separate late fade
pass rather than removing depth for all coasts. Thin rope coverage needs
near/far geometry separation, not global forced MSAA. Smoke quality is
constrained by one shared backing scale; increasing the cap blindly isn't
acceptance. All of these remain release-gated by the player's directive.

### Installed 53ff303: 24 Nov player follow-up

Played build `53ff303`, engine receipt `09444eca…`, with the camera script
installed. Preserve the lighting the player liked, everyday ship rocking, and
the improved character of small water ripples; tune amplitude/coverage rather
than removing the ripples. This is live player evidence, not a controlled
reproduction or an FPS measurement.

- **Water and effects:** too many repeated emerald/azure luminous points on
  calm water and too much fine ripple; storm water too white/muddy. A dark
  dust-like bow/side fringe can appear or vanish at wave crests, distinct from
  the usual wake. The ship's Phonk halo flickers, follows the water poorly
  and sometimes shows polygon edges. Rain is improved but its trace on the
  water is hard to see. General effects still don't feel substantially better.
- **Sky and range:** a 360° cloud join still reads despite the previous
  numeric fix. Islands now appear in chunks; player suspects weather-dependent
  cutoff and a hard end to storm fog. Consider long visibility (around 40 km
  as a player preference), with continuous blending and bounded draw cost.
- **Wet materials:** ordinary play did not show visible rain tracks or clear
  deck wetness; characters remain visibly dry. Verify real receiver admission
  and legibility at normal view before simply increasing material gain.
- **Maritime motion:** oblique ship contact can still feel like a whole-frame
  stall; separate collision/damage cost from expected speed loss. Shore
  impact can cause a delayed snap-back. Extreme-wave launch can instantly
  zero a large roll. Preserve continuous airborne attitude and distinguish a
  transient extreme heel from sustained broadside heel/recovery leading to
  game capsize. The local glancing-contact patch was not in the shipped build.
- **Input and audio:** Enter on the highlighted debug menu row teleports;
  trackpad scroll is over-sensitive; Ctrl flight can fail after loading a
  Phonk save. Microphone did not feel substantially improved, but the exact
  remaining input/audio failure is unconfirmed. Source audit found no
  player microphone capture or voice-chat consumer in the Mac game. Keep
  actual voice input separate from the confirmed playback-mix complaint;
  do not treat playback changes as a microphone fix.

Keep each item open until verified in the installed game or explicitly
narrowed. The prior archive and source probes do not substitute for this
review. This pass starts in source; do not launch, install, or benchmark
against the player's active session.

### Follow-up delivery: 0d2f4d2 installed 24 Nov

Played engine `2f1a0d0c…` and five selected gameplay files verified in both
runtime roots; camera and 1,294 unrelated receipt entries stayed unchanged.
The exact previous engine `09444eca…` is retained for rollback. No game run.
On-device acceptance remains open for the cloud seam, water/spray, receiver
wetness, draw distance, navigation input and extreme-wave motion. The
whole-frame ship collision hitch and Ctrl failure in the player's identified
save are still open. Source diagnosis and installation are not play proof.

### Second player pass on installed 0d2f4d2

Preserve the working debug Enter, smoother chase-camera moves, continued
angular momentum in flight, and improved shore-slide response. Player closed
the game. These notes are observations, not spoilers for root cause.

- Wake/spray: in lateral travel a narrow streak appears ahead of the hull;
  distinguish actual wake from dark, repeated bow/side spray on a large
  cross-wave. Drive footprint/orientation from measured movement and
  real water contact, preserve straight sailing. Calm micro-ripples still
  look like uniform frog skin; leave genuinely quiet patches. Preserve
  the useful close detail, reduce visible repetition and dead wind feel.
- Weather debug: replace repeated clicks with Auto/Manual and a direct
  strength control for tsunami, whirlpool and storm, plus explicit tornado
  preview where supported. Keep old Auto defaults and menu input fixes.
- Motion: airborne rotation now felt correct; keep it. Review differing
  nose, stern and side water landings. Strong lateral event at 49/82 levels
  can under-heel, tip on entry, or fail to capsize in Phonk; establish mode
  and trajectory without an arbitrary universal instant sink. Ctrl can
  still freezes the hull while it is ON THE WATER, without liftoff, in the
  latest reported sea save. Distinguish first launch admission from an
  already-airborne hold; the latter was not the player report. Read the
  most recent sea save and no older surrogate; do not change it.
- Deck/visual: player can pop up or fail to step down where sailors do
  not. Wetness and visible wind remain unconvincing; drops repeat and hair
  looks flat. Chase transitions are good, add usable zoom range without
  undoing them. Some shoreline tree angles hide water behind foliage.
  Distant island noise grid persists with MSAA off; fine rigging aliases.
  FPS capture is optional, helpful only for measured frame-time complaints.
- Separate fictional fort balance: durability and at most one restored
  emplacement per minute requested, and a capped fraction per invented
  hit tier; do not derive gameplay from real weapon models, performance
  or guidance. Water reactions, if any, should consume a generic game
  visual event and remain cosmetic. Keep audio work separate.

Source-only follow-up (not built or installed): the wake cross-section and
water-displacement emitter follow true motion; the leading wet edge owns
modern spray; old duplicate cross-wave spray is gated; calm short waves have
quiet patches. Weather debug has shared Auto/Manual strength and a safe
visual tornado preview. Deck grounding rejects overhead supports and applies
the final lower tread; outer chase zoom extends 25%. Tsunami slope load is
continuous, contact can retain rigid-body buoyancy through landing, and
failed takeoff admission does not swallow normal movement. Shore tree masks
use authored alpha with corrected binary atlases; far island fade no longer
uses the raster Bayer grid. Living forts recover at most one emplacement
per minute; ordinary fort hull damage is reduced, no per-weapon mapping.
Keep live acceptance, rigging aliasing, player hair/wind/wetness legibility,
the exact problematic launch save and collision frame pacing open.

Newest sea save checked read-only: Puerto Rico at sea, Manowar1, on the
water, no restored active flight, valid Ctrl and Phonk state, intact masts,
finite state, positive mass, all twenty authored hull fingerprints match.
No nearby ship enters the first-step neighbor radius. Installed code skips
ordinary movement on either inactive preparation/first solver failure and
does not log that first refusal. Candidate preserves ordinary sailing and
logs a reason; the exact runtime refusal and actual takeoff remain open.

### Second follow-up delivery: d78cfb4 installed 24 Nov

Played engine `28e20be2…` and nine selected managed files verified in both
runtime roots; camera and 1,286 unrelated receipt records unchanged.
Previous engine `2f1a0d0c…` retained and verified for rollback. One ordinary
84-step incremental build; no game run. Includes the source-only follow-up
above and first opt-in positional audio slice (two ordinary hull-contact
aliases and filter-only thunder, no replacement samples or HRTF).
The specific Ctrl takeoff is not proven: retry on the water in Puerto Rico
in ordinary play, and if refusal recurs inspect `Logs/phonk-flight.log`.
The active game is now the acceptance target for the visual/audio review.

After the water hotfix, the actual player's Ctrl retry wrote repeated
`phase=takeoff reason=retained hull material not ready solver_bits=0`.
This is before stepping the physics solver. The saved Manowar1 hull
descriptors and all 20 authored fingerprints previously verified; trace
why collision material is unavailable at runtime, repair the owner,
preserve solid coast/island checks, and do not change the save.
The fallback now proposed in source uses the published retained collision
mesh when the optional fine projection is absent; loading/terrain/neighbor
validation remains, and diagnostics split missing publication from rejected
rigid construction. Never assume actual Ctrl success before play.
Latest playtest corrects the earlier nose/stern landing request: at high
speed do not inject repeated fore/aft pitch as contact toggles. Forward
travel should retain natural swell without artificial bobbing. Give fast
side slip a small damped roll toward actual travel, without adding pitch;
preserve previously approved airborne inertia. Validate repeated crest
contacts and straight high-speed travel rather than a single landing.

Source candidate: removed the ordinary air-to-wet pitch-rate kick, reduced
the high-speed wave-pitch target with a damped follower, and added at most
6 degrees of heel from measured signed lateral slip. Low-speed swell, air
carry, and rigid-to-ordinary handoff are preserved. No launch or install.
Spectator-camera follow-up (visual only): Z/X smoothly dolly at a constant
moderate lens, close framing starts farther back, overview begins at 63
degrees, existing wheel/ordinary ship camera unchanged. A reported wrong
view subject has no confirmed reproduction; selection was not changed.
The player clarified acceleration trouble: towing a small enemy hull lifts
it into the air on white straight tethers, and the Manowar cannot gain speed.
A separate exact source proposal removes vertical pulling, limits planar
mass-weighted resistance, and keeps the tether non-additive. Its native
owner shares a prior excluded staged file; do not bundle that file or claim
the proposal shipped. Actual navigation/obstacles still need validation.
Cosmetic ring admission now has an initial ship-emergence path only; it is
not a fix for weapon events or splash damage. Keep those claims separate.

### d78cfb4 production regression: hotfix, no rollback

Player reported an unusable title and missing ocean in the normal played
game. The Metal HUD showed 1.01 FPS / 987.50 ms frame interval / 0.61 ms GPU
in the menu and 26.20 FPS / 38.16 ms / 1.81 ms GPU at sea. Background
snapshots captured normal SDL inactivity and are not the diagnosis.
A three-second foreground process sample (frontmost both before and after)
caught 255/256 main-thread samples in the realize loop, most blocked in
synchronous Metal source compilation for the sea library, including cube
reflection and three Sea draw consumers. The new foam-stage `if(native)`
uses an undeclared symbol in the shared sea MSL payload. Compile failure
can leave the cache empty and retry every pass; a native C++ build is
not an MSL acceptance test. Verify exact concatenated library via the
real Metal compiler before shipping the minimal fix, and make rejection
non-retrying for the same device/source/options. No user-approved rollback;
preserve the installed package until the hotfix is ready, and preserve saves.

Live compiler confirmation: the exact old assembled MSL failed on undeclared
`native`; the repaired MSL compiled on this Mac and exported the sea, sun,
foam, aim, fog and reflection functions. A future water release must run
that exact Metal library gate, because host language syntax checks do not
parse embedded MSL. The same device now makes one sea library attempt, with
an independent color-only reflection fallback if depth compute is unavailable.

Separate next issue: the player sees fake-looking shoreline foam strips and
wants the shore, ship contacts and track to read as part of the same sea.
Audit actual CoastFoam source geometry and inputs against water/wake
ownership before adding effects; this is explicitly not in the crash/FPS
hotfix scope.

Installed hotfix `2d86c99` (signed engine `5a78e00…`) at 16:40 UTC.
Verified exact engine, old engine backup, and unchanged non-engine receipt
records/guarded managed resources. No rollback, save or settings write, or
post-install game launch. Actual frame pacing is still player-unverified.
Shore audit: `CoastFoam` uses authored location strips and `WaveXZ` to move
vertices, but its ordinary path ignores whether sea drawing is enabled or
whether a point has shore contact. Existing tsunami-only shore tracing is a
useful distinct path. Cache depth at strip/region granularity, distinguish
unknown depth from dry land, and preserve authored fallback where metadata
is absent but water actually draws; avoid per-vertex region scans.

### Fire, collision and lighting follow-up

Player intent for fictional gameplay: even ineffective crews must face
finite fires; a clustered 5–6 fires over roughly a minute should not
guarantee sinking an otherwise intact hull, but a later repeated outbreak
can. Recently burned surfaces should not ignite as readily. Sail scorch
and holes persist and progress; exhausted cloth should not burn forever.
Preserve liked smoke/afterglow where appropriate. Assess settled wrecks
through generic state only, not real weapon-specific effects.
Resolve oblique hull-on-hull jitter and distinguish loss of speed from
frame-time stall. Review lighting with real Metal source validation and
preserve the atmosphere the player liked.

Source evidence: zero, negative or invalid wreck sink rates could bypass the
default through incomplete attributes or be restored over it from old saves.
The ordinary wreck path now uses the configured positive rate or the existing
default and retains valid saved progress. A normal wreck can still take nearly
three simulation minutes to disappear at depth 50; the reported hull and its
actual sink state were not observed.

Local checkpoint `41e4ca7`: a dry unstaffed Frigate1 fireplace fixture
lost 17.9% HP at minute one and 27.0% in total after six ignitions ten
seconds apart; the last active fire went out at 98s. Sustained repeat
ignitions can cumulatively exhaust hull HP before script armour. Restored
cloth state matched the uninterrupted model; full-game load, repair and
appearance are open. The same checkpoint retains airborne rotation and
damps the high-speed pitch kick when a hull re-enters the water.
On oblique contact, the separate source candidate skips CCD work that
cannot beat an already-selected zero-time event, but the player's jitter
and any frame-time regression remain open. No lighting change from the
infinite-viewer hypothesis: the installed source already supplies that
direction. None of these follow-ups has been installed.

### Audio follow-up (initial diagnosis and remaining scope)

Player report: the mix feels nearly silent at times; some prominent effects
can drop out even close up, while distance, event differences and missing
cues make the scene inconsistent. Trace ordinary in-game sound events from
asset binding to listener, attenuation and voice admission before changing
overall gain. Compare near, mid and far mix, and a single cue versus a busy
scene. Include missing or undecodable assets and channel priorities as
separate hypotheses. Keep the currently approved graphics delivery pinned;
audio changes go in a separate checkpoint. Do not use the microphone or
launch the installed game to do the initial diagnostics.

Player direction: give generic game effects a convincing sense of depth, not
more overall volume. Use separate authored near/mid/far presentation for
opted-in fictional and environmental one-shots: direction, short bounded
arrival delay, less high-frequency detail and a diffuse tail where useful.
Consider distinct wind and sea layers. Keep music, dialogue, UI and existing
loops unchanged. No real-world weapon-specific distance or acoustics
calibration. Check timing, filtering, headroom and voice budget separately.

24 Nov player clarification: a very distant, large in-game impact should
read as a faint delayed low thump rather than silence. Audited installed
`da459e8`: its shared impact alias hard-culls at 1,400 game units and
has no distant profile. Do not widen the existing close cue. Introduce
an optional separate distant cue with an authored low tail, a quiet
crossfade from the local layer, and bounded game-tuned delay. Bound and
coalesce pending events separately from near voices; verify scene unload
and pause, and avoid duplicate near/far transients as the camera moves.
The environment queue fix alone is not this feature.

Headphone-mix acceptance: one coherent scene, not a global gain change.
Compare the same cue close, in the transition, and far at fixed camera
distance; turn the camera through 180° and check that the direct sound
moves to the correct side without making the entire ambient bed rotate.
Audit hard-cull aliases for intentional local-only behavior versus an
authored distant layer. Compare exposed deck, sheltered interior/port,
and underwater transition: direct cue stays legible, reflections differ
without washing out rain or speech. Repeat one cue rapidly and sparsely:
vary actual takes where available and add small event-only gain/pitch
variation where not, never pitch-shift voices/music/UI. Check scene exit
and a dense mix against displaced near cues, runaway allocations, and
clipping. Distinguish stereo positional audio from binaural HRTF; don't
claim the latter without a real renderer and explicit playback proof.

Source checkpoint `b34da93`: shared fictional impact has two authored
procedural low tails, bounded delayed admission, and guaranteed handoff
by the local cue's 1,400-unit cutoff. At 20,000 scene units the authored
value is ~.026 gain before asset peak, user FX volume and variation; the
delay is ~817 ms by game curve, not a physical propagation claim. The
tail does not preallocate a sound voice. Thunder, hull contacts and sea
creaks opt into repeat-safe take/pitch variation; hull contact uses
three additional recordings already shipped. Interior/coastal-town
reflections are scoped to selected spatial footsteps, not open sea or
the master output. Policy probe, actual native syntax, asset hashes and
offline miniaudio wet/dry impulse passed; no full game audio audition,
installation, or additional downloaded source recording in this pass.

CC0 audition candidates (not downloaded or admitted): [loose sail cloth](https://freesound.org/people/GeorgeHopkins/sounds/448975/), [hull creaks](https://freesound.org/people/kyles/sounds/452104/), [coastal wind/sea](https://freesound.org/people/Tom_Kaszuba/sounds/659004/), and [natural
thunderstorm](https://freesound.org/people/Borgory/sounds/870414/). Keep short
selected takes rather than bulk archives; separately evaluate physical
emission placement, authored licensing and loop transitions.

- 24 Nov owner delivery decision: no test builds, no pre-install game launches
  or GPU/benchmark runs. Continue source work and bounded static/numeric
  checks. Once the coupled visual package and its played-engine predecessor
  are accounted for, allow **one ordinary local install** with the game
  closed, not a release. The replay/capture ideas below are acceptance
  scenarios for the actual installed game later, not test-build instructions.
  Do not stage this whole checkout: its installer builds every native
  module and ordinary staging also syncs every managed script. The active
  tree contains a staged unrelated native change, and there is no verified
  matching source baseline for the played engine here yet. Do not stash,
  overwrite, or silently include that work to make delivery pass.
  Two additional source fixes: the distant three-row triangular sail now
  reaches its full attachment edge (rows 0/8/16 at 0/50/100%, previously
  0/25/50%); the hourly sky blend uses all 256 alpha codes in order without
  changing the authored tint. Check the ship at a distance and the sky
  through the second half of an hour after installation. No live frame yet.
  Merge recovery metadata (24 Nov): prior HEAD and ORIG_HEAD
  `307f1cef25ca17548fadb07d286dfe5e58af5f6f`, pending parent
  `c8b239c8eb1da53e7c67f21cde52d1982932e1af`. Zero unmerged entries and
  no autostash. Prior stage-0 changes, in order: two added evidence files
  `960e71f02d7a8955a10f4839bc5d179b493092d6` and
  `60bbf0d38e4b0e2316e4b662655035694c99a801`, one modified engine file
  `64f2bd6aa1e0feb532ee9e6acbee199e1c7ddd4e` (all mode 100644).
  The local graphics checkpoint is separate from this merge; the Git
  recovery does not recover the source for installed `07431960` or
  isolate the ordinary build inputs.
  `git merge --quit` cleared only the merge marker; the index hash stayed
  identical before the graphics commits. `0fbeb73` records sail motion/LOD
  and chase camera; `f6f0fbd` records the installed weather and island-light
  scripts (all six projections match the app and dev runtime byte for byte).
  `619fc15` checkpoints the integrated graphics and ordinary sailing
  response, including the native sky blend fix and all seven new headers.
  The prior three entries remain staged unchanged; contact, HUD, world map
  and the evidence directory are separate. This is a source checkpoint,
  not a build or an installation.
- Compare actual game footage on matching saves and viewpoints: open sea by
  day, poor weather or dusk, and a busy harbor or fleet. Review moving water,
  ship motion and transitions in motion, not only still frames.
- 24 Nov owner review: the first combined water/spray/lighting look does not
  meet the visual brief. Keep the working controls and physical improvements,
  but judge the next pass by the entire gameplay shot at normal size: coherent
  terrain/light/material depth and near-to-far water, not a grading tweak.
- First visual slice: a playable deck in raking light. Preserve existing
  recognizable ship silhouettes; light timber, rope and cloth differently.
  Wave contact should leave local darkening and a material-specific sheen,
  with runoff and gradual drying. Unhit surfaces stay dry; wet cloth is not
  lacquer. Judge from normal gameplay camera in motion; source-only work
  during the Mac pause does not count as visual acceptance.
  Source candidate: SEAFOAM's existing stem/shoulder water intersections now
  drive four hull-local timber patches on admitted decks. Surface film drains
  downslope; retained moisture darkens wood after the sheen fades. The lit
  hull pass preserves its original fog, coverage and shadow routing. Unlisted
  materials, sails and ropes keep their authored response. Verify in a normal
  playable Manowar1 or Galeon_l1 deck view (both present in the dawn replay):
  lock the view and light through dry boards, fresh splash, drained but
  still-dark timber, and near-dry recovery. The opposite side should stay
  dry. Compare the identical candidate and movement with only
  `STORM_METAL_DECK_SURFACE=0` vs unset. If an apparent hit stays dry, check
  the four traced contact heights before changing the shader.
  Foreground material follow-up: admitted deck timber now has hull-anchored
  grain with a broad dry sheen, tighter grooves of fresh film, then retained
  dark wood after the shine drains. Fine detail attenuates by pixel footprint
  and keeps the original timber albedo; rails, cloth and local lamps remain
  outside the change. At normal deck height compare readable sheen and
  drying through a wave; check high-frequency detail only at close range.
- 24 Nov sea/foam candidate: crossed ~1.2–1.6 m waves add actual near-water
  slope to specular, reflection and refraction in modern Sea2/Sea3 and the
  SunRoad normal consumer. Fade across 45–105 m and as the footprint loses
  detail; no new pass, texture or large-wave geometry. While the low solid
  bow sheet still reads in front light, its detached fine spray now catches
  more directional light in backlight. Existing near/far draw bounds,
  packet budget, density and the waterline anchors remain in place.
  Check water sheen, low bow sheet and detached crest fringe from normal
  deck gameplay, turning into and across the light during waves. On a dark
  or diffuse-light scene the fringe must not glow by itself. Numeric and
  route checks passed; visible impact and actual GPU time are unverified.
  A zero-time view redraw no longer clears the spray simulation if the
  observer moves outside its range; verify by returning to a close view.
- Source candidate: the five authored sky faces now supply a world-oriented
  diffuse field to lit sailing geometry (hull, cloth, island and foliage),
  within WEATHER's ambient budget. Local lamps, direct sun, sea v3 and HUD
  stay on their existing paths. No build, installation or frame-time result.
  First proof after the Mac pause: one A/B pair in the same isolated runtime
  with the same verified candidate executable and the same Puerto Rico dawn
  save. Launch with `STORM_METAL_SEA_FILL=0` for A; unset only that variable
  for B. Keep `STORM_METAL_MODERN_LIGHTING=1` and `STORM_METAL_DYNAMIC_SKY=0`.
  At the same loaded sea frame look for distinct rail/deck, cloth folds, slope
  orientations and fort faces at normal play size, without raised seams or
  dropped shadow contact. No benchmark sweep or gameplay resource copies.
- 24 Nov materials candidate: the ordinary two-sided `ShipSail` mesh has a
  single authored normal per grid vertex. Previously its direct sunlight
  used that normal regardless of the side the camera saw. The modern sea
  path now gives the sun-facing side its diffuse light and transmits a
  fraction (at most 26% at normal incidence) through the backlit side.
  Uses the real world-space camera, including when legacy specular uses
  its infinite-viewer mode; the two responses blend at grazing view angles.
  Transmission follows the existing direct-sun shadow term, not ambient.
  Texture, cutouts/heraldry, specular, sky fill and wet-deck logic unchanged.
  Source/layout and scalar checks only: all 40 host/shader uniform fields
  match; reversing both normal-facing light/view hemispheres is symmetric.
  After the pause orbit both sides of the same intact and holed sail, with
  folds and a mast shadow visible, in full deck/ship view. Use the same
  modern-lighting executable, time and camera route; change only
  `STORM_METAL_SAIL_TRANSMISSION=0` vs unset. Watch for a moving contour
  at silhouette crossings and compare the adjoining wet deck and rigging.
- Open cosmetic VFX defect (owner): soft/pixelated smoke and ugly dirt/spray
  details, especially noticed under zoom; visible effects also drop out in
  dense scenes. Source candidate targets the installed K2 compact billboard
  route (not the legacy programmable-particle shaders). Under magnification,
  sample each authored frame within its own atlas rectangle and premultiply
  before interpolation; retain the authored mip path during minification and
  fade continuously between. This removes one source of blur/fringes; it
  cannot restore detail that isn't in the source art. Preserve order, blend and
  bright/additive or full-size in-frame billboards. Cull only wholly offscreen
  quads, and fade only faint subpixel source-over details when the visible
  batch is dense. Upload in bounded chunks with transient overflow, without
  allocating unused legacy expanded buffers on Metal. This bounds retained
  K2 upload contribution, not all transient GPU memory or particle CPU state.
  The separate 8192 mesh-particle creation limit and unclassified dirt/spray
  presentation remain unchanged. The [Oct 29 K2 capacity fixture](docs/evidence/particle-tracer-capacity-20261029/README.md)
  proved shared 4096-slot admission loss in the older path; native Metal
  replaced it with reusable deque storage, not a higher fixed global quota.
  The [Nov 5 follow-up](docs/evidence/particle-tracer-capacity-20261029/field-cache-20261105/README.md)
  checked counts and descriptor lifecycle, not this visual defect.
  24 Nov zoom diagnosis (staged data, not the player's live frame): the K2
  default project binds `particles_list.tga`. Its 512×512 atlas has three
  mips; the two `SmallSmoke` and three `large_smoke` frame rectangles are
  each 1/8 of the atlas along both axes: **64×64 source texels per frame**.
  The checked runtime INI has texture degradation off. No confirmed larger
  authored equivalent in the tracked asset sources. The source candidate adds
  stable billows and fine wisps *inside* those frames' alpha, not a larger
  image or a global sharpen. Requires exact default system name, shared atlas
  binding and dimensions, one of the three measured rectangles and near
  source-over blending; ordinary atlas and other particles are unchanged.
  The extra detail fades in with raster size (roughly 100–190 px) and is
  excluded at the fully clear/opaque endpoints. Retained upload budget is
  still 544 KiB; one 32-bit flag in the compact record. For a face-on frame at 80 output
  pixels across, MetalFX at 1/2–2/3 scale rasterizes only 40–53 pixels;
  at 160 output pixels even half scale exceeds the 64-texel frame.
  Capture the identified player's emitter at both sizes, lock distance and
  lens within each native/upscaled pair, and record actual internal and
  output dimensions. If base-level native smoke with the candidate still lacks detail, remake
  those confirmed cosmetic frames instead of tuning the shared filter.
  After the pause, reproduce the reported effect near and far at matched
  camera distance with normal lens and zoom; repeat crowded views with the
  same settings/save using only `STORM_METAL_PARTICLE_PRESENTATION=0` versus
  unset (`STORM_METAL_MODERN_EFFECTS=1` in both). Log upload bytes and check
  nearby flashes/smoke remain readable without a sudden cutoff. For the same
  effect track emitter admission, alive records and submitted billboards
  separately from shader/fade output. Identify K2 atlas, legacy sprite or
  true mesh; compare native resolution vs current upscaling separately. No
  installed build, art replacement, or frame-time result yet.
- Separate open horizon defect (owner reproduction): the distant cloud
  background sometimes rises above the sea line, producing a dark wedge.
  With camera rotation and weather time fixed, moving either the ship or
  the camera (including its height) must not move the distant cloud layer.
  The current authored-sky and SkyFog geometry cancel camera translation.
  In a targeted installed-vs-Nov-23 replay executable comparison the two
  SKY routines (Realize and PublishFogEnvironment) matched after linker
  address normalization; the installed fragment has a hard sky/fog handoff,
  while that replay already includes the small angular blend. Neither proves
  which pass painted the wedge. The old RGB captures hold XYZ fixed and
  change yaw, not altitude. At their 15.1 height / 32000 far plane, a level
  sea's cutoff is only 0.027 degrees below the horizon. Two older controls
  are distinct: the [Nov 14 warm Sea2 stripe](docs/evidence/horizon-band-20261114/README.md)
  survived omitting SKY but not SEA; identity local transport removed it
  at the cost of atmosphere, not a fix. The [Oct 21 downward Sea2 wedge](docs/evidence/sea-dawn-contact-20261021/rays/README.md)
  came from clamped negative ray elevation, confirmed by height sweeps at
  fixed overhead pitch on synthetic faces. Neither fixture identifies the
  current player's wedge. After the Mac pause lock time, yaw/pitch/roll and
  lens; compare the same painted cloud feature at two camera XYZ incl.
  height, then move only the ship. Inspect before/after SkyFog and SEA. If
  the mark survives without SKY but not SEA, isolate local transport on the
  sea as a diagnostic rather than moving or masking the sky.
- For that isolated proof, run the matching dev executable directly from a
  disposable runtime with independent INI, options, save and `STORM_USERDATA`;
  reuse the matching resource tree read-only. Launch wrappers may stage files
  or rewrite settings. This Metal target uses miniaudio, not FMOD: when silence
  is needed, reuse the existing replay-only `MSG_SOUND_SET_ENABLED` call with
  value `0`, after Sound initializes, in both runs (mutes output, does not
  skip audio initialization). Renderer trace, only if useful:
  `STORM_METAL_PROFILE=1 STORM_METAL_FRAME_TRACE=/absolute/new.csv`; records
  stay buffered until graceful exit. Point the path at existing RAM-backed
  scratch if available. Trace GPU times do not establish player FPS; leave
  frame-pacing acceptance to the separate controlled comparison below.
- Measure frame-time tails and mean FPS before and after on the same heavy
  scene with identical graphics settings. Record multiple quiet runs and do
  not count benchmark-only work, reduced quality, or a tiny change as a win.
  Target a repeatable double-digit FPS improvement in a genuinely heavy scene;
  if unmet, leave the performance goal open and report the measured limit.
- Exercise ordinary input, a ship/camera transition, and save reload. Resolve
  provenance of the installed native engine before replacing it; preserve the
  separate player changes and validate the normal local delivery path.

Scoped native source handoff: `git show --name-only 619fc15` gives the 31
reviewed renderer, weather, foam, material, particle and hull source files,
with no new runtime art. Targeted static sky, atmosphere, ship reflection
and particle checks pass. The older waterline/system/rigging/postprocess
source checks already fail on the parent and do not validate this package.
`engine/src/libs/touch/src/ship_contact_frame.hpp` is still outside the
graphics checkpoint. Select a verified installed predecessor and compatible
sources, not a raw list of dirty files or a checkout-only compile receipt.

Installed-source preflight: the played receipt still records `07431960…`
(16 Nov 16:43 ET executable, 21,795,968 bytes). Local HEAD then was
`f8a7c3b`; its reflog does not prove the working files used by that build.
The Nov 19 portable archive retains the same installed binary, not its
compiler inputs. The Nov 23 compiler receipt (`6ea8de48…` source,
`0a666068…` unsigned executable, 21,921,416 bytes) is for a later binary.
The separate Nov 23 Ultra replay uses CMake inputs from the live checkout,
not a historical input snapshot. Recover the original tracked base and local
native patch or an archived matching source manifest before building this
package for the played app. Keep the installed binary unchanged meanwhile.

## Stable performance in gameplay

Goal: reduce measured stutters while preserving hit behaviour, visual effects,
controls and saves. Final acceptance is the installed game in comparable player
scenes; component timings and CPU samples are not FPS measurements.

- 23 Nov: [Local sea-light and pacing patch](docs/evidence/sea-light-frame-pacing-20261123/README.md)
  delivered via selective sync without replacing the separately verified played
  executable. On the fixed-weather dawn save median stayed 11 ms; p95 improved
  from 21 to 19 ms. Further fleet/combat stalls below remain open. Do not use
  the divergent checkout's full engine installer as a substitute for resolving
  the installed native-source provenance.

- 24 Nov, reported oblique ship-to-ship contact: in the continuous collision
  search, when two turning hulls were separating and the advance budget ran
  out, both poses stopped at the *start* of the last already-proved safe
  interval. The source candidate stops at its far safe edge instead. The
  solver still considers all other pairs first; it does not skip a third
  ship's earlier contact or allow motion through an uncertified interval.
  It also computes rotations/radii once per live vertex, rather than per
  vertex pair and candidate plane. Budgets and actual impact response
  unchanged. Formula-level checks matched the old interval results on 352
  cases (including triangular and 128-vertex hulls). An illustrative rotating
  side-slip recovered 0.70 ms of *simulated travel*, not measured CPU time.
  Runtime acceptance is open: on the same save/helm input, record frame
  intervals **and** both ships' pose/velocity through the approach, contact
  and release; check an oblique scrape, parallel near miss, bow-on impact
  and third-hull interruption. A normally timed frame with a stationary
  ship is not evidence of a frame stall, and loss of closing speed on impact
  is not by itself a defect.
- Grapeshot: investigate the 2026-11-05 10:13 sample's projectile/mast
  collision and particle load. Preserve the number and behaviour of shots.
- Flight: the duplicate target prediction was removed and installed at
  `0da6d8a`. Measure the complete AI salvo and flight in the player scene;
  re-entry freeze and water/air state transitions remain unresolved.
- Transitions: investigate cold map-to-sea returns and compare the complete
  transition, including restoration and correctness.
- GPU: assess independent visual particle computation against the existing
  Metal path and measure the complete consumer before changing ownership.
- Extend profiling to other observed heavy scenes; compare frame-time tails,
  not just average FPS, and preserve quality and gameplay.

Related player-reported defects remain open: island polygon flicker, unrealistic
mast and ship motion, and nuclear-wave shape and abrupt attenuation. Mast
gravity cannot be accelerated safely until moving-mast collision is verified.

## 27 November: install the next verified local player patch

Owner `Sentinel_337b8b1b98ac81918a97fc870c4ac603` explicitly requests installation of the changed, verified local patch and a dedicated owner. Existing signed Nov25 app/media receipt remains the starting point; do not reinstall older Nov23/24 artifacts or sweep the mixed source tree. Defer launch and preserve saves/profile. Verify exact candidate/predecessor, version/bytes/signature, resource manifest and isolated staging before installing. Restrict this task to fictional presentation/UI/audio where currently approved. Root owns communication; no other app builds during sole Mac delivery slot.

Owner `Sentinel_18b5439f30008191b2dfed605e5dc50e` rejects serial micro-installs. Keep separate focused source commits, but next delivery must be a single coherent, fully qualified local package. Preserve `ca287bd5` as the signed rollback while developing, include only proven end-to-end fixes, and perform one staging, signing and readback. Do not install shader prewarm, a narrow art tweak or lifecycle experiments individually. No played profile, game settings or save access; no window/focus interference.

Owner reiterated in `Sentinel_01483225532c8191bfd38211211a864a`: Corsairs local installation has first priority. One dedicated install owner; do not substitute a Formatry status or an old binary reinstall. Confirm the exact installed build and separately whether in-game acceptance was run.
