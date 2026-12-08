# Ритмический анализ: офлайн-рецепты

Требования, текущий этап, проверки и handoff разработки ведутся в
[workspace issue #28](https://github.com/ArthurKoba/ai-science/issues/28).
Эта страница описывает реализованный тракт; актуальный исследовательский план
нужно читать в issue.
Инженерный контракт corrected timing находится в
[issue52](https://github.com/KobaProduction/Barelief/issues/52#issuecomment-7327078442),
полная исследовательская цель — в [issue45](https://github.com/KobaProduction/Barelief/issues/45).
Дополнения schema2 ниже описывают source-контракт: whole CODE, сборка и runtime
ещё требуют независимой приёмки. Перечень проверок не является отчётом об их выполнении.

## Потоковый анализ PCM

`rhythm_replay --graph streaming-rhythm --streaming-timing corrected-paced --input input.wav --out evidence --packet-samples 4096`
исполняет общий входной тракт и потоковый `RhythmAnalyzer` по профилю
`streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2`. Decoder явно усредняет
каналы в mono Float32; исходный Fs должен быть48000Гц, длительность — не более24с.
Пакеты1…4096 проходят через общий PreparedGraph и завершающее EOF-drain без
дополнения неполного окна нулями. Тракт: Speex Q15 quality5 →36000Гц →4096/H600
→периодическое Hann →один RFFT →калиброванные peak amplitudes →96 Float32-признаков
→`RhythmAnalyzer` с `refine-when-needed` и бюджетом 30000. Матрица истории для этого входа не требуется.

Для ограниченного просмотра исходного WAV есть явный режим
`--graph streaming-rhythm --streaming-timing diagnostic-unpaced --streaming-source-prefix-samples N`.
Он читает первые N исходных PCM-кадров с усреднением каналов и передаёт их
через тот же граф с фактической частотой входа. Префикс ограничен длиной файла
и 24 секундами по его частоте. Отчёт сохраняет SHA256 полного исходного файла,
его исходное число кадров, обработанное число кадров и границы принятого PCM
в исходных отсчётах и секундах. Этот профиль имеет собственный идентификатор
и номинальные координаты медиа. Для corrected-paced и сравнения политик
действует прежний 48-кГц контракт.

Corrected-профиль задаёт **объявленные часы replay**, а не синхронизацию внешнего ADC
или UTC. Один pinned provider и неизменяемая affine mapping получают integer-ns origin
до подготовки графа. Пакет выпускается не раньше
`origin_ns + ceil(source_packet_end * 1e9 / source_rate)`; вычисление целочисленное,
а actual offer-entry receipt снимается после выпуска. Опоздания подготовки, decode,
workers и retries не скрываются переносом origin. Ожидание принадлежит приложению,
не DSP-ядру. Rate1/error0 определяют этот общий replay clock; они не являются
измерением внешней синхронизации, earliest decoded-data-ready или точности ADC.
Без явного corrected-профиля source-stamp kind1 с ID
`streaming-r4.shared-peak96.36k4096h600.v1` остаётся диагностикой;
его unpaced media timestamps нельзя молча связать с physical clock через rate1.
Measurement timing hook не заменяет functional ClockSource: отключение runtime stats
не отключает corrected clock binding.

Флаг `--runtime-stats` добавляет отдельный `streaming-runtime-stats.json` после
конечного EOF-drain. Он читает существующие счётчики scheduler и всех исполняемых
узлов, включая вставленные converters; raw evidence связывается SHA256.
Счётчики UInt64 записаны десятичными строками. `self_elapsed_ns` и
`max_self_elapsed_ns` — длительности по монотонным часам, не CPU-время потоков
и не разложение CPU процесса. Сборка этого JSON не выполняется на processing path
и не меняет PCM, параметры графа, worker budget или основной raw-отчёт.

При этом флаге каждый фактический отказ входного пакета дополнительно наблюдается
через существующий retry query до следующего owner service/retry, включая
отказы внутри fallback submit. `source_retry` содержит фиксированные счётчики
состояний, первый отказ с primitive input stamp и отдельным scheduler snapshot,
а также один первый value-only witness для TaskCredit. Эти два примера независимы;
snapshot счётчиков и retry state не объявляется атомарным. Без флага новый query
и его heap storage не создаются. Это `post_refusal_snapshot`, а не сохранённая
причина admission: worker state может измениться, а TerminalCredit имеет приоритет
над TaskCredit. Witness не заполняется для других состояний. Максимум сохраняется
8 занятых records и24 links с существующим scan limit64; усечение и переполнение
счётчиков указаны явно. JSON строится после drain, содержит стабильные ID вместо
адресов и сверяет число наблюдений с scheduler.not_accepted. Observer overhead
входит в диагностический запуск; эти данные не являются разложением CPU.

`graph.json` содержит фактическую композицию. Неизменяемый после исполнения
`streaming-pcm-evidence.json` (`rhythm-streaming-pcm-evidence.v2`) различает исходный интервал
окна и его content-координаты, принятый ingress, owner linearization и
первый/последний callback восьми выбранных выходов. Content-центр равен N/2,
конец исключающий, номинальная задержка SRC вычитается рационально заданным
значением. При frequency-dependent latency исправленные координаты недоступны,
а отчёт incomplete, поскольку эта координатная запись обязательна; исходный
интервал остаётся доступным. Отсутствующий raw interval получает reason и null
для begin/count; ошибочный присутствующий интервал сохраняет свои raw значения.
Старый reference CSV сохраняет свой центр(N−1)/2 и включающий конец через тот же
helper с другой явной convention. В kind2 `Evidence.t_obs` и события уже используют
исправленный content-центр; `corrected_t_obs_s == raw_t_obs_s`, повторно прибавлять
N/2 или вычитать SRC delay нельзя. В kind1 SourceStampProjection времена остаются
диагностическими, а не физической готовностью ядра.
Файл `summary.json` потока использует `rhythm-streaming-pcm-run.v2` и связывает фактические
input/graph hashes, профиль, packet size, число кадров и exact replay origin.

Source-offer receipt не заменяет квитанцию материализации входа после чтения
и материализации входа. Post-stage completion снимается после реально выполненной
работы; у cached результата остаётся исходная готовность. Owner publication receipt
относится к linearization всего cohort. Callback clocks — последующие диагностические
границы, не новое время готовности и не доказательство задержки внешнего consumer.
ClockUnavailable остаётся неизвестным значением, а не timestamp0. Доказанное убывание
**новых причинно упорядоченных** samples или известная смена provider epoch инвалидирует
конкретный prepared context/pinned binding до reprepare. Старый cached receipt и
поздний приход сообщения с меньшим ns не являются таким доказательством.

Session владеет единственным функциональным журналом ingress с ёмкостью подготовленного
scheduler и записью≤32Б; evidence использует его, не создавая второй источник lineage.
Deferred submit сначала возвращает Accepted ticket, затем запись связывается
до owner commit. NotAccepted/Rejected не меняют принятый счётчик или frontier.
Реальный aggregate terminal освобождает запись после всех потомков графа;
frontier — конец последнего принятого интервала, отдельно от суммы отсчётов.
Контекст нельзя заменить до drain; его поколение не переполняется циклически.
Owner разрешает dependency до dispatch в ограниченную владеющую запись;
worker не читает живой ledger или уже переиспользованный slot.

Наблюдатель подготавливает1456 основных записей `StreamingFrameRecord` по≤512Б,
отдельный массив1456 `StreamingTimingFrameRecord` по≤320Б и буфер23624Б для восьми
выходов12…19. Дополнительный timing-массив оплачивается отдельно, а не прячется
в прежний лимит записи. Это source bounds, не выполненная компиляционная проверка sizeof.
JSON, строки отчёта и оценки формируются после обработки. Таблицы
не сохраняются полной историей: запись содержит top1, максимум одно событие
фиксированного single-channel observer и SHA256 всех восьми полных payloads.
Неожиданное второе событие, неполный/повторный cohort, несогласованные stamps,
исчерпание ёмкости или потерянный terminal делают отчёт incomplete без truncation.
Raw availability и status хранятся раздельно, а actual event count сохраняется
даже при отказе от ограниченного event-summary. События и их UInt64-последовательности
требуют одинаковых status/availability/count. Отсутствующий producer invocation
получает null с reason вместо придуманной идентичности0.
Дайджест `rhythm-projection-parity.v2` использует явный little-endian порядок,
status/availability/actual shape и логические значения; не читает stale payload
недоступного кадра и не зависит от порядка callback. Он служит byte fingerprint,
а не математическим доказательством отсутствия коллизий. Physical ready/publication
различаются между запусками; равенство этого полного digest при разных packet/clock
запусках не требуется. Отдельный `rhythm-musical-candidates-events.v1` охватывает
Alternatives, EventSequence, Octave и Events без physical ready. Сравнение допустимо
только при `musical_payload_available`; этот subset не доказывает hidden full RAW state.
Реальные sizeof и
резервы указаны отдельно от неизвестных opaque/stack/process peak RAM.
Known observer object/arrays — owner, Impl и раздельные массивы основных записей,
timing supplements и failure receipts. Функциональный Session ledger учитывается
у своего владельца; повторно в observer total он не добавляется. Поля cohort —
разложение уже включённого Impl и повторно
не складываются. Capacity строки настроек показана отдельно: её дополнительный
heap/SBO и allocator overhead не объявляются известным расходом.

Стенд `tests/platform/streaming_rhythm_pcm_tests.py` получает только готовый EXE;
он генерирует WAV существующим генератором, а target BPM/phase/метки остаются
во внешнем evaluator. Raw artifact содержит unavailable/no_reference_labels.
CTest отдельно запускает 90 BPM, 150 BPM, тишину, короткий вход и сверку
разбиений на пакеты. В сверке четырёх размеров пакета три процесса могут
работать одновременно. Прогон с пакетом 4096 служит эталоном сверки и
проверяет 120 BPM. Режим `--case all` формирует общий отчёт вручную.
Отдельный validation.json связывает результаты с SHA256 исходного WAV, graph.json,
EXE и raw artifact. Положительные90/120/150BPM проверяются по последним трём
реальным кадрам с допуском4% и ненулевыми IOI/ACF support. Акустические события
сопоставляются атакам один к одному с допуском70мс; проверяются silence, короткий
EOF и доступная musical-subset parity при пакетах1/97/600/4096. Полный RAW и
future-prefix invariant проверяются отдельно на API Analyzer. Артефакт различает
полный K, все20 наблюдаемых выходов, actual offer→owner→callbacks и реальные source
frontiers. Hash не заменяет отсутствующие в JSON per-role materialization receipts.
Все восемь primitive leases, required lead и visibility bound в bridge-профиле
остаются Unknown: тест не требует Timely, Determined или публичный nextbeat.
Это границы функциональной проверки
моста; perceived A3, полный J, физические deadline, полный cost и MCU RAM
относятся к следующим этапам [issue45](https://github.com/KobaProduction/Barelief/issues/45).

## Калиброванные и reference-fixtures

Приложение запускается со схемой `basic-signal`, в которой генератор подаёт сигнал через Window
на линейный график. В меню примеров доступны `reference-beat` и
`compact-spectrogram`. Для [compact-reference-beat](#compact-reference-beat)
используйте `rhythm_replay --graph compact-reference-beat`.
Таблица ниже перечисляет отдельные офлайн-рецепты из
`numeric_fixture_examples()`. Прежний fixture `startup` сохраняет
спектральный тракт и базовый RhythmAnalyzer.

| ID примера | Направление | Основные графики |
| --- | --- | --- |
| `rhythm-research` | Базовый 96-полосный Analyzer | История признаков, метрики и BPM |
| `rhythm-fourier-short` | Fourier, 512 кадров | #1206 |
| `rhythm-fourier-long` | Fourier, 4096 кадров | #1216 |
| `rhythm-acf-short` | ACF, 512 кадров | #1209 |
| `rhythm-acf-long` | ACF, 4096 кадров | #1219 |
| `rhythm-tempo-evidence` | Два масштаба Fourier и ACF | Кандидаты #1221, count/maturity/ambiguity #1222 |
| `rhythm-onset-strength` | Log-Mel onset strength | #1305 и Mel-история #1306 |
| `rhythm-onset-max-filter` | Log-Mel, lag2/max-size3 | #1361 и Mel-история #1306 |
| `rhythm-spectral-flux` | Spectral flux | #1322 |
| `rhythm-complex-difference` | Комплексная спектральная разность | #1332 |
| `rhythm-phase-deviation` | Phase deviation | #1342 |
| `rhythm-high-frequency-content` | High frequency content | #1352 |

Только TempoEvidence требует обе длины истории и обе разновидности периодичности
как явные входы своего прежнего алгоритма. Остальные восемь существующих
примеров, включая `music-research` и `temporal-fft`, сохраняют свои рецепты.
При60 кадрах/с полные512/4096 кадров соответствуют8,53/68,27с наблюдения.
Это отдельно от public maturity TempoEvidence: по умолчанию минимальное
наблюдение4с, зрелое8с. Нулевые дополненные строки таблицы не объявляются
кандидатами без соответствующего count. Частота обработки, темп анализа и
GUI FPS — разные показатели; разделение рецептов само по себе не измеряет FPS.

Прежний калиброванный fixture использует **Loopback**. Его аудиотракт:
SpeexDSP (32768 Гц) → окно Hann (4096) → RealFourier → AmplitudePhase →
ArrayMultiply (линейная амплитудная коррекция).

В **ArrayFill #1005** уже включены 2048 измеренных линейных коэффициентов
из сохранённого проекта пользователя (профиль: 32768 Гц, FFT 4096,
Hann, SpeexDSP). При формировании примера исходный пользовательский
config.json не изменялся. Множители применяются до анализа признаков.
Штатный AudioLineView #1110 отображает кривую коэффициентов по частоте,
а график спектра #10 — скорректированные амплитуды.

Спектральные признаки формируются из обычных, уже существовавших узлов:
**BroadbandRow #6**: 24 низкочастотных, 8 среднечастотных и
16 высокочастотных полос (48);
**NoteSpectrum #1006**: 48 нот, MIDI 36–83.
**ArrayConcat #1007** формирует строго 96 частотных/нотных признаков.
**Spectrogram #7** сохраняет исходные 512 кадров ×96 полос Float32.
Эту же историю получают просмотр #8 и Analyzer #1102. Квантования и
восстановления UInt8 в аналитическом тракте нет. History сохраняет значения
выше единицы; только вход Analyzer явно ограничивает их единицей и учитывает
clipped_frames/clipped_values/maximum_before_clamp. Значения0…1, включая слабые
уровни, не меняются; отрицательные и неконечные значения отвергаются.
Выбор хранения для MCU относится к последующему профилю переноса.

Каждая схема переиспользует builder селектора #200 и подключает только нужный
тракт. Калиброванный тракт #332/#2/#3/#4 использует32768 Гц и FFT4096.
Явная кадровая частота перед окном задана только в офлайн-стенде
`numeric_rhythm_replay_graph()` (описан ниже). Остальные калиброванные fixtures
сохраняют rolling Window: публикация следует поступлению пакетов;
объявленная частота схемы сама по себе не ограничивает её60 кадрами/с.

Отдельные reference-onset fixtures используют PcmResampler #1313 (44100 Гц) →
Window #1314 (2048) → периодическое Hann #1310 → ArrayMultiply #1311 → RFFT #1312.
Их rolling Window также публикует результат на каждый пакет. Только офлайн-replay
заменяет #1314 на FrameBuffer2048 с постоянным `hop_samples=512`: первая полная
STFT-рамка начинается с отсчёта0 и выходит после2048 реальных отсчётов,
последующие начинаются с512,1024… Частота этой отдельной ветви44100/512≈86,13
кадра/с не зависит от частоты калиброванного анализа/GUI. Это причинный
`center=false` frontend. Данное правило полных окон не распространяется
на остальные rolling Window fixtures. Исходные методы с иными FFT/hop/centering
требуют своих явных настроек, а не автоматически считаются эквивалентными.
Re/Im эталонной ветви до пользовательской коррекции поступают в:
**SpectrumProjection #1300** (`normalize=false`, линейная raw power) → **Mel #1301** (128 Slaney-полос,
area normalization, явные Fs44100/bin44100÷2048Hz/first_bin0) → **Spectrogram #1302**
(до512 линейных Float32-кадров, `filled_only=true`) → **PowerToDb #1303** → **OnsetStrength #1304**
(center=false, n_fft2048, hop_length512) → **VectorLineView #1305**. Просмотр #1306 показывает линейную
Mel-историю. Эта ветвь наблюдает интенсивность атак; отдельного трекера долей
после неё пока нет. Полная цепочка от записанного post-SRC PCM до признаков
проверяется `tools/rhythm/librosa_pcm_parity.py` против закреплённого librosa1.0.0.
Это не проверка численного соответствия самого ресэмплера.

Комплексный RFFT (`[bin][Re,Im]`, включая DC и Nyquist) используется четырьмя
отдельными пресетами, каждый с одним блоком: **SpectralFlux #1320**, **ComplexSpectralDifference
#1330**, **PhaseDeviation #1340**, **HighFrequencyContent #1350**. Следующие за
каждым NumberAccumulator и VectorLineView сохраняют только реальные значения.
Все сигналы и вычисления — Float32; выходы не ограничены диапазоном 0…1.
Flux суммирует положительные либо абсолютные разности амплитуд; комплексный
метод — расстояния от прогноза с предыдущей амплитудой и фазой
`2φ[n−1]−φ[n−2]`. Half-wave у комплексного метода явно подавляет убывающие
амплитуды. PhaseDeviation усредняет абсолютную обёрнутую вторую разность фазы
по всем переданным bins, с явным амплитудным порогом и опциональным весом.
Это математический mean-вариант, без гистограммной обработки Aubio.
В отдельном max-filter пресете **OnsetStrength #1360** использует log-Mel историю с `lag=2`,
`max_size=3`, `center=false`; #1361 показывает отдельную огибающую с max-фильтром.
Это наблюдаемый вариант подавления спектральных сдвигов, проверяемый через
`librosa.onset.onset_strength(S=…,lag=2,max_size=3)`. Он сохраняет общую
геометрию2048/512/Mel128 и не объявляется точным воспроизведением всей
конфигурации SuperFlux из статьи (иная спектральная сетка/FFT/hop).
HFC суммирует `(k+1)*magnitude[k]`, опционально квадрат амплитуды.
Переносимое ядро: [spectral_descriptors.h](../../libs/dsp_kernels/include/dsp_kernels/spectral_descriptors.h).
Комплексная формула соответствует [Duxbury et al., DAFx03, eq.8–11](https://www.dafx.de/paper-archive/2003/pdfs/dafx81.pdf);
код реализован самостоятельно, GPL-исходники библиотек не включены.
Истории начинаются с нулей и сбрасываются при discontinuity; первые значения
могут содержать переходный процесс. Пики/доли эти блоки не подтверждают.

Переносимое ядро DP-трекера доступно отдельно через
[PreparedBeatTracker](../../libs/dsp_kernels/include/dsp_kernels/beat_tracker.h):
огибающая атак и явный BPM (одно значение или кривая длины истории) → локальная
оценка → накопленная DP-оценка/backlinks → маска долей с trimming. Все рабочие
вычисления Float32, память готовится до вызова; диагностика доступна без копирования.
Это пересчитываемая оценка всего окна, не поток подтверждённых событий: будущий
контекст способен менять прошлые доли. Приём одной рамки/тишины не создаёт долей.
Округлённый период ограничен явным maximum_period_frames и должен быть не менее2;
вырожденный исходный случай с self-link отвергается. Общий GUI/runtime-узел после
OnsetStrength пока не подключён. Проверка
`tools/rhythm/librosa_beat_parity.py` сравнивает исходный метод и Float32-реализацию;
равные в пределах округления DP-оценки могут дать разные пути. Это проверка
математики, отдельно от качества распознавания по человеческой разметке.

В офлайн-replay калиброванная ветвь при60 кадрах/с чередует шаг546/547;
у отдельной эталонной ветви шаг512 постоянен. Ветки сравниваются по исходному
времени; номера кадров и512-строчные истории имеют разную длительность.

По умолчанию офлайн-стенд задаёт ритмическому анализу60 кадров/с.
Стандартный ScalarMetricsView #1103 показывает
текущие ритмические величины; **NumberAccumulator #1105** сохраняет
историю кандидата BPM, **VectorLineView #1106** отображает эту историю
на шкале времени. Runtime готовит геометрию детектора из объявленного
контракта входа: 64 либо 96 линейных значений Float32. Межкадровые положительные
изменения обрабатывает переносимый [PreparedOnsets](../../libs/dsp_kernels/include/dsp_kernels/onsets.h).
Он выделяет причинные пики с адаптивным порогом и исходным временем;
подтверждение пика требует последующего снижения. Его сила — нормированный
контраст, а не вероятность музыкальной доли.

Отдельный диагностический узел `RhythmFeatures` принимает явно выбранный
`input_representation=complex` (RFFT4096, 2049×2 Re/Im) либо `peak_amplitude`
(2048 положительных амплитуд, без DC). Он выдаёт64/96 Float32 полос:
сумма квадратов через общий численный projection, корень и прежний масштаб R4,
с ограничением0…1. Округления до256 уровней в этом пути нет. Формат входа
проверяется против настройки, а не выбирается по длине массива.
Это отдельная проекция; стандартный составной ряд #1007 проходит напрямую.

Положительный спектральный flux (выход7 #1102) поступает в выбранную отдельным
пресетом цепочку. Общие builders сохраняют прежние операции:
**Spectrogram #1200 / #1210** (512 /4096 scalar-кадров) → MatrixTranspose →
MatrixCenter (вычитание среднего) → включённый MatrixWindowFunction (Hann) →
**MatrixFFT #1204 / #1214** → MatrixRow → VectorLineView. Используется
существующая общая FFT, вычисления остаются частью PreparedGraph. При60 кадрах/с
полные истории охватывают8,53 /68,27с, шаг частотной сетки равен0,1171875 /
0,0146484375Гц (7,03125 /0,87890625BPM). Графики показывают частоты модуляции
в герцах; умножение на60 даёт темп периодичности, но гармоники и кратные темпы
ещё не разрешаются в подтверждённую метрическую сетку.

До заполнения история содержит старые нули; реальное число кадров выдаётся
отдельным выходом1 накопителя. Более мелкая FFT-сетка сама по себе не означает
такую же точность оценки при коротком наблюдении. В выбранном пресете
вычисляется только его цепочка; у TempoEvidence нужны оба масштаба.
Обновление с меньшей частотой и MCU-бюджеты ещё не приняты.

В отдельных ACF-пресетах от `MatrixCenter` отходит **MatrixAutocorrelation #1207 /
#1217** → MatrixRow → VectorLineView. Общий переносимый kernel вычисляет
линейную ACF, без циклического FFT-переноса и без повторного накопления внутри
Analyzer. Максимальная задержка120кадров и Fr60 заданы в настройках узла.
Графики показывают signed коэффициент−1…1 по задержке в секундах; темп
периодичности равен60/lag_seconds при положительной задержке. Fourier и ACF
пока являются диагностическими выходами; подтверждение темпа/сетки использует
прежний трекер и этим добавлением не объявляется исправленным.

## Публичный контракт RhythmAnalyzer

Встроенный спектральный observer выдаёт события с неизвестным типом:
позиция полосы в составном массиве не задаёт Bass/Snare/Clap/Hat.
Разные спектральные диапазоны не становятся независимыми свидетельствами
метрического уровня. Ядро позволяет явно задать несколько диапазонов через
`rhythm::Config::onset_channels`; штатный runtime сейчас анализирует один
полный ряд. Подтверждённые атаки диапазонов перед IOI объединяет причинная
fusion с исходными временами и маской каналов. Её ожидание включает
незавершённые пики; один ряд дополнительного окна ожидания не получает.
Подробные поканальные наблюдения доступны в kernel Output. Runtime сохраняет
порты0–11 как прежние Float32 scalar diagnostics и передаёт минимальную
required-J projection на отдельных портах12–19. Полный внутренний debug Output
в граф не копируется.

| Порт | Primitive dtype и форма | Содержимое |
| --- | --- | --- |
| 12 Estimates | Float64[6,21] | Прежний восьмиколоночный prefix; support/source/input/ready/age/expiry bounds, timing_status, timing_reason, expiry_scope |
| 13 Alternatives | Float64[0…42,9] | mask, bpm, period_s, raw_score, ioi_support, acf_support, phase_support, phase_penalty, t_obs |
| 14 Events | Float64[0…256,8] | t_obs, strength, kind, provenance, group, evidence_omitted, t_ready, source_channels |
| 15 EventSequence | UInt64[0…256] | Точные номера событий без преобразования в Double |
| 16 State | Float64[26] | Прежние12 колонок; forecast target/previous nominals, publication/target/previous bounds, required/actual lead, visibility bound и mapping error |
| 17 Changes | Float64[2,9] | present, acoustic_only, from_bpm, to_bpm, point_s, confirm_s, spread, group, intervals |
| 18 Diagnostics | UInt64[95] | Прежние14 колонок; schema/K/provider/mapping/boundary/forecast metadata14…34, затем6 role blocks по10 полей35…94 |
| 19 Octave | Float64[6] | mask, status, reason, chosen_bpm, gap, groups |

Projection schema version равна2. Стабильные IDs, порядок колонок и их единицы заданы в
[rhythm_projection.h](../../domain/include/domain/music/rhythm_projection.h).
Строки Estimates: accent_events, tempo, rhythm_grid, tempo_dynamics, evidence,
diagnostics. Строки Changes: change, previous_episode; отсутствующая строка
равна нулю целиком. Alternatives сохраняют порядок кандидатов анализатора.
Events и EventSequence имеют одинаковые row count, порядок и FrameStamp
одного принятого Output. Доступный пустой массив отличается от недоступного.

Биты mask следуют порядку optional колонок: Estimates — score/t_obs/t_ready/age_s,
затем `t_pub` bit4 и appended timing bounds bits5…14;
Alternatives — t_obs; State — первые девять optional значений после mask,
затем forecast/time поля bits9…22;
Octave — chosen_bpm/gap. Отсутствие передаётся нулём с очищенным битом;
присутствующий ноль сохраняет установленный бит. `Some(0)` отличается от `None`;
в JSON exact optional UInt64 передаётся строкой либо null по presence mask.
NaN не кодирует отсутствие.
Float32 оценки расширяются до Double без дополнительного округления.
Десятичные UInt64 identity/sequence/ns нельзя проводить через Float32/Double:
значения выше2^53 теряют точность. Старые Unit IDs0…8 сохраняются;
`Nanoseconds=9`, `Identity=10` добавлены отдельно. За reason IDs0…14
следуют `TimingUncertified=15` и `TimingUnavailable=16`. В оценках темпа
и сетки `EnergyPhase=17` обозначает новый расчёт по энергии PCM,
`EnergyPhaseHeld=18` — использование ранее опубликованной фазы с исходной
опорой. Mapped source seconds и интервалы
в Float64 не являются абсолютными integer-ns receipts: преобразование сначала
вычитает integer origin с проверкой диапазона, затем учитывает outward rounding.

Времена и периоды заданы в source-clock seconds, age_s — длительность,
bpm — beats/min, bpm_per_s — beats/min/sec. Остальные scores/support/penalty,
activity/contrast/spread безразмерны и не являются вероятностями.
source_channels — маска коррелированных наблюдателей, не независимые голоса.
Octave.groups — битовая маска provenance-групп, а не число групп.
acf_pair_units считает пары overlap текущей ACF и не равен полной цене CPU.
Диагностический kind1 проецирует source stamp в t_obs/t_ready/t_pub;
Diagnostics.timing_kind=1 (SourceStampProjection), schema при этом уже2.
Его appended physical facts отсутствуют, timing status — Unavailable с reason
DiagnosticProjection; это не физическая готовность или deadline certificate.
Corrected kind2 использует независимые observation, materialization, stage-completion
и owner-publication facts, описанные ниже. Octave/Changes не доказывают
физического изменения темпа при переключении октавы.

Все выходные буферы готовятся заранее, включая неподключённые порты.
Максимальный numeric payload выбранных восьми выходов равен23624B;
двенадцать Float32 scalar outputs добавляют48B, полный набор20 —23672B.
Это ёмкости payload без metadata/alignment/arenas/retention,
а не измеренный peak RAM и не число копируемых байтов каждого кадра.
Codec сначала проверяет все активные projected поля, counts, enums и полную
ёмкость восьми targets, затем пишет только реальные строки. Отказ не меняет
payload/actual. Сброс/недоступность/выключение не оставляют прежних строк.
Чтение generic runtime buffer/admission queries позволяет отдельно наблюдать
подготовленную память; удержание кадра внешним consumer остаётся явным копированием.

### Corrected observation и публикация

Публичные source API находятся в
[rhythm.h](../../libs/dsp_kernels/include/dsp_kernels/rhythm.h) и
[rhythm_timing.h](../../libs/dsp_kernels/include/dsp_kernels/rhythm_timing.h).
`prepare(Config, Mode, TimingPreparation)` закрепляет policy, immutable mapping
и владение clock implementation. Provider вызывается конкурентно, должен быть
coherent/noexcept/no-growth; const pointer сам по себе этого не доказывает.
Clock fixture подключается до prepare и заменяет только clock/mapping, не Session
ledger или owner resolver. После prepare замена pinned implementation не допускается.

`analyze_observation(Frame, AnalysisTimingInput, CompletionPort)` принимает музыкальное
наблюдение без выдуманных `Frame.t_ready/t_pub`. Owner передаёт ограниченный immutable
dependency receipt; input-ready фиксируется после materialization. Callback
CompletionPort возвращает physical receipts только реально выполненных стадий.
Caller-owned acceptance выставляется на границе принятия; invalid observation
возвращает RefusedBeforeUpdate без изменения RAW, версии и продолжения.
Наличие acceptance к первому completion callback само по себе не доказывает порядок
всех внутренних writes — это отдельный CODE invariant.

Для явного `Frame.accents` флаг `explicit_accents_share_dependency` подтверждает,
что тот же принятый dependency и input-ready receipt покрывают весь batch.
Потоковый анализатор устанавливает его после материализации акцентов из тех же
владеющих features. Отдельный источник этот флаг не удостоверяет. Без него
явные события и пустой batch сохраняют RAW-смысл, а готовность и срок действия
акцентного наблюдения остаются неизвестными.

Отдельная перегрузка SDK `prepare(..., AccentSourceBindings)` закрепляет двух
владельцев источников. В `analyze_observation` нужны оба `AccentSourceReceipt`
с точной привязкой к текущему окну, реальными source/dependency, materialized и
complete receipts и числом переданных событий. Каждый источник должен подтвердить
покрытие до `t_obs`, в том числе при нуле событий. До готовности обоих источников
анализ отклоняется без новой версии. События сохраняют время фактической выдачи
своим источником, а срок действия совокупного наблюдения ограничен самым ранним
сроком его доказательств. Пресет потокового анализа этот вход пока не использует.

Raw musical update принимается ровно один раз. Неизвестный completion не отменяет
его и не заменяется нулём: corrected publication становится typed unavailable.
`publication(PublicationInput, PublicationPatch&)` — чистое представление над sealed
версией. При одинаковых observations и stage receipts изменение или повторение
publication delay не меняет RAW ranking, candidates, события/IDs, episodes,
analysis_version и future-prefix state. G не выполняет callback, не пересчитывает
тяжёлую стадию или slope и не переиздаёт event delta. Compatible state copy разрешён
в fresh cold target с той же policy/mapping и тем же pinned clock owner/implementation;
processed target не становится fresh после reset.

Attack `t_obs`, информативное `t_support` и physical `t_ready` — разные величины.
У детектора support включает falling-frame observation, у fusion — реально
использованные подтверждения; unknown support одного участника не становится known
из позднего now. Closure включает noise/threshold и сравниваемые/отрицательные
свидетельства. Cached result сохраняет исходные ready, identity и expiry использованных
primitive versions. Historical previous-tempo datum имеет явно заданную own lease
от первоначального support; это не переименование устаревшего current answer.

Восемь категорий primitive leases заданы в TimingPolicy. `None` означает Unknown,
а не бесконечный срок. TemporalStatus: Unavailable0, CertifiedFresh1, ProvedStale2,
Uncertified3, NoFreshnessRequirement4; последнее допустимо только для Evidence/Diagnostics.
Fresh требует всех необходимых известных фактов и `P.upper <= min(expiry.lower)`.
Valid violating witness с `P.lower > expiry.upper` доказывает stale даже при других
unknown фактах. Пересечение границы даёт Uncertified. Invalid/expired mapping нельзя
превратить в доказательство только наличием конечного nominal Double.
Публичные status/reason/presence согласуются с timing по таблице
[принятого контракта](https://github.com/KobaProduction/Barelief/issues/52#issuecomment-7327078442);
G может скрыть public value, сохраняя исходную музыкальную квалификацию внутри RAW.

Forecast оценивает реально выбранную immutable grid version. NominalStrictFuture
описывает выбор следующего тика по nominal-координате, а не сертификат горизонта.
У границы выбор проверяется по двум соседним тикам и при необходимости
исправляется на один порядковый номер без расширения временного допуска.
Interval/certified horizon требует `previous.upper <= P.lower` и `P.upper < target.lower`.
Timely дополнительно требует certified dependencies, mapping и visibility/lead bound;
`lead.upper < required_lead` доказывает Late, straddle остаётся Uncertified.
Сам nominal nextbeat, новая дата callback или прошлый удачный прогноз этим
сертификатом не являются. Default bridge оставляет leases/lead/visibility Unknown.

### Cohort identity, отказы и стоимость

Четыре точных K поля — prepared_context_generation, producer_invocation,
analysis_version, kernel_profile. Вызов потокового производителя — execution ticket,
не root ingress ticket. ABI задаёт header48B, outer Frame/Delivery/endpoint identity80B
и копируемый receipt128B. Frame epoch, Delivery epoch и provider epoch — отдельные
пространства. `RuntimeContext::streaming_publication_receipt` доступен только в своём
publication/outcome callback через действующий opaque token; сохранённый/reused token
после callback недействителен. Это value-copy query, не новая durable history.

В corrected kind2 потоковый исполнитель оставляет private Pending и не публикует промежуточный RAW. Owner под
зарезервированной публикацией выполняет G и preflight обоих заранее подготовленных
наборов targets:20 live и20 owning captures. Общий reader/codec сохраняет actual
row counts/order; после полного preflight apply/capture/metadata должны быть no-fail
до первого callback. Ни функция codec отдельно, ни список тестов не доказывают эту
whole transaction/lifetime гарантию; её независимая приёмка ведётся в issue52.

| Исход | Аналитическое состояние | Публичная доставка |
| --- | --- | --- |
| RefusedBeforeUpdate | RAW/version/IDs не изменены | Нет принятой analysis version; её отсутствие не кодируется known0 |
| Accepted + unavailable timing | RAW/version/IDs сохранены | При valid credits согласованные20 typed-unavailable outputs |
| Accepted + NoDeliveryMiss | RAW/version/IDs сохранены, без recovery reset/rollback | Весь cohort отбрасывается без partial routes/retain/history; инвалидируется только PUBLIC-live view этого context |

NoDelivery outcome остаётся диагностикой **старого** context и не маршрутизирует его
значения в новый и не инвалидирует replacement/new live context. Отключённый observer означает неизвестную полноту внешнего журнала,
не придуманную запись. Реальный source-reset/disabled control — отдельный переход,
не clock/codec failure и не новая анализируемая версия. Его нельзя применять посреди
affected pending work. Reset истории не разрешает ABA reuse версии/событий в прежнем
namespace; неизвестная готовность не является поводом откатить принятый update.
Доступный типизированный нулевой кадр остаётся обычным наблюдением, не control marker.

Source census дополнительного timing payload даёт194352B для configured c=1/g=8
и225712B для c=8/g=8 (c — ёмкость onset channels, g — provenance groups).
Это payload baselines; фактический admission конкретного профиля ещё проверяется.
Это **не** sizeof Analyzer, workspace всей схемы, процессная RAM
или результат компиляции/измерения. Live/capture storage, frontend/FFT/SRC, workers,
ledger, observer arrays/supplements и required consumers имеют собственных владельцев
и lifetime. Physical unique regions, overhead, stack и process peak проверяются
отдельно; неизвестный расход не равен0, process RSS не равен graph hard-Mmax.

Oracles `rhythm_output_projection_tests` задают фиксированный экземпляр `Output`,
optional masks, точные UInt64, атомарный отказ и реальные связи графа;
`rhythm_runtime_tests` проверяет ёмкости и admission неподключённых выходов.
Эта проекция сохраняет наблюдаемость существующей математики; полный PCM→J,
качество perceived tempo и физические временные гарантии проверяются отдельно.
`rhythm_kernel_tests` отдельно сопоставляет повторный G с действительно NO-G
continuation control, acceptance/refusal и cold-copy; allocation observer покрывает
ordinary/array/aligned operator new, не malloc/OS/всю физическую память.
Эти source regression cases ещё не являются whole CODE/build/runtime PASS.

Исследовательский Python oracle остаётся проверкой неизменённой typed-event
машины. Новый spectral observer проверяется отдельными временными,
геометрическими и allocation регрессиями. Неопределённая сетка остаётся
неопределённой до достаточных музыкальных свидетельств.

Дополнительные истории широкополосного и нотного рядов (#1008 и #1010)
остаются доступны для отдельных спектрограмм. Пользовательский файл
проекта не изменяется; обновлённый пример нужно открыть явно.

Коэффициенты усиления могут быть больше единицы и не конвертируются в dB.
Mel остаётся линейным; логарифм мощности вычисляет только явная ветвь атак.

Для воспроизводимых измерений WAV через этот же frontend доступен
[офлайн-стенд rhythm_replay](../../apps/rhythm_replay/). Его явный
`numeric_rhythm_replay_graph()` содержит обе periodicity-ветви и все шесть
reference-огибающих. Эта fixture не входит в интерактивный каталог и не
подключается скрыто через startup. Стенд сохраняет полный/сокращённый Float32,
поканальные наблюдения и штатные статусы анализатора; разметка читается только
отдельным evaluator. Реализация подачи WAV и часов находится в
[replay.cpp](../../apps/rhythm_replay/src/replay.cpp), композиция — в
[numeric_rhythm_graph.cpp](../../apps/default_graphs/src/numeric_rhythm_graph.cpp).

Только в этом replay калиброванный маршрут проходит через
PcmResampler #332 → одновходовый Mixer #333 (`ClockedFifo`, вес1) → Window #2
(4096). Отдельный SampleClock #334 явно задаёт32768 Гц; прежние часы #16
и генератор #1 сохраняются. Частота анализа `Fr` выбирается CLI:30,45 или60 Гц.
Существующий `SampleCadence` задаёт рациональные шаги выходного PCM:
при Fr60 средний шаг32768/60=8192/15, то есть546/547 отсчётов, а не постоянный546.
FFT и анализ запускаются после выдачи очередного PCM-интервала перед Window;
удержание спектра после FFT не используется для формирования этой частоты.

Для кадра k стенд ждёт одновременно фактический входной конец не раньше
`ceil(k*Fsin/Fr)` и достаточное число реальных отсчётов в FIFO после ресэмплера.
Номинальный выходной конец `floor(k*32768/Fr)` сам по себе не разрешает тик.
Часы обслуживаются последовательно после завершения подачи входного пакета,
без повторного входа в исполнитель из callback. Ёмкость FIFO и выходной
контракт проверяются при подготовке; потеря отсчётов, underrun и неверное
число потреблённых отсчётов отвергаются. Дедлайн кадра, готовность данных
текущего пакета и задержка SRC — разные величины.

Window #2 сохраняет прежний startup с нулями слева: первый кадр не ждёт
полного4096-отсчётного окна. Это отличается от полной первой рамки2048/512
эталонной ветви. На EOF стенд не добавляет будущих тиков, нулевого хвоста
или flush ресэмплера. Неполный период остаётся в FIFO; если физический дедлайн
уже наступил, но реальных PCM для него недостаточно, replay возвращает ошибку.
Эти правила относятся к offline replay; остальные rolling Window fixtures
не получают такую кадровую частоту автоматически.

`reference_envelopes.csv` отдельно сохраняет шесть raw Float32-огибающих
эталонной44100Гц ветви. Для каждого значения есть начало, центр и конец
STFT-окна в исходных отсчётах/секундах, готовность текущего пакета и nominal SRC
latency. Эти величины не смешиваются с60Гц кадрами калиброванной ветви.
Строки идут по исходным окнам и в порядке методов каталога. Экспорт собирает
строки завершённого пакета из фактических публикаций и сохраняет время
готовности каждого метода.
Опция CLI `--reference-trace` дополнительно выгружает Float32 LE:
`reference_pcm.f32` (выход штатного SRC), `reference_fft.f32` (Re/Im),
`reference_power.f32`, `reference_mel.f32`, `reference_db.f32` (последняя строка
текущей истории). Размеры и параметры записаны в `summary.json/reference`.
Стенд объявляет ёмкость PCM-пакета как у источника, так и на селекторе;
пакеты больше256 не обходят проверку совместимости.

[librosa_pcm_parity.py](../../tools/rhythm/librosa_pcm_parity.py) сравнивает
этот фактический PCM→STFT→Mel→dB→onset путь с закреплённой librosa1.0.0.
Для dB/onset используется только доступный prefix истории (до512 кадров):
будущий максимум всего файла не подменяет причинный `top_db`.
Математика четырёх комплексных descriptor-вариантов проверяется на записанных
Re/Im отдельно, чтобы фаза численного шума разных FFT backend не выдавала
ложное расхождение метода. SRC-фильтр этим сравнением не проверяется.

### Эталонные схемы в локальном GUI

Пресет librosa находится в разделе «Эталонные алгоритмы ритма». В локальном
клиенте с `BARELIEF_RHYTHM_REFERENCE_GUI=ON` в этот же раздел добавляются Aubio,
BTrack, madmom и Essentia. Все схемы применяются через общий исполнитель графов.
Графики выходов открываются из узлов схемы.

У адаптированного Aubio есть экспериментальный параметр
`aubio_adapted::Config::due_only_autocorrelation` для окна 480 и шага обновления
12. `ContextBeatSequence` получает текущую историю, историю с весами и признак
тишины на том же кадре. Он вычисляет обычную несмещённую автокорреляцию при
обновлении и при подготовке любого кадра за пределами проверенной границы
Float32. В этом режиме отдельный узел `DirectCorrelation` отсутствует. Остальные
пресеты используют обычный вход автокорреляции на каждом кадре.

`aubio_adapted::Config::progressive_autocorrelation` выбирает другой
экспериментальный режим для той же геометрии. В непрерывной серии из 12
кадров он обрабатывает 9620 пар отсчётов за кадр и передаёт готовый результат
трекеру в конце серии. Пропущенный кадр, неподтверждённое перекрытие или
недопустимая для накопления арифметика переводят серию на расчёт по запросу.
Накопление допускается в проверенной сборке MinGW x64 SSE2 без FMA и
переупорядочивания операций Float32.

В madmom одна цепочка PCM → SuperFlux → снимок ODF питает три ветки Fixed,
Local и CRF. Каждая ветка сохраняет свою оценку темпа и способ поиска долей.
В Essentia общий PCM, оконные коэффициенты, комплексный ODF и первый трекер
обслуживают оба выхода. Результат первого трекера виден как Degara и поступает
в согласование кандидатов MultiFeature. Для MultiFeature используются и его
дополнительные признаки.

`rhythm_reference_runner --export <directory>` сохраняет те же пять схем в общем формате проекта.
Отдельные варианты для сравнения с эталонами и полновходные WAV-режимы доступны
через `rhythm_reference_runner`.

Этот профиль явно связывает GUI с исследовательскими GPL/AGPL-компонентами.
Обычная конфигурация GUI и переносимый SDK собираются без этого профиля.



## compact-reference-beat

Пресет «Ритмический анализ: компактная спектрограмма» использует тот же PCM и
спектральный frontend, что и [компактная спектрограмма](compact-spectrogram.md).
SpeexDSP Q15 (качество 5) выдаёт 36 кГц. Периодическое окно Hann и RFFT4096
обновляются с шагом 600 отсчётов. Компенсация Billboard применяется перед
извлечением 48 широкополосных максимумов и 48 нотных амплитуд MIDI 48–95.
Квантование сохраняет линейную шкалу 0…255 и порядок каналов.

В узле `PowerToDb` выбран режим `linear_u8_amplitude`. Один кадр превращается
в Float32 dB по формуле `10·log10(max(1e-10, (code/255)^2))` с фиксированной
единичной опорой. Нулевой код даёт −100 dB. `OnsetStrength` берёт
положительную разность с предыдущим кадром отдельно по каждому каналу.
`max_size=1` сохраняет независимость каналов. `FeatureAggregate` берёт
медиану. Для ритма хранятся один предыдущий вектор и скалярная огибающая.
История 512×96 UInt8 (49 152 байта) обслуживает компактное представление.

`AutocorrelationTempogram`, `TempoEstimate` и `DynamicBeatPath` получают
снимок 481 кадра огибающей раз в 13 спектральных кадров, около 217 мс.
Это восемь секунд между первым и последним отсчётом снимка при 60 кадрах/с.
BPM и маска долей доступны на отдельных узлах. Исходный `reference-beat`
при 48 кГц использует FFT2048/hop512, 751 значение огибающей и снимок раз
в 20 кадров, около 213 мс.

### Сравнительный replay

`rhythm_replay --graph` принимает `reference-beat`, `compact-reference-beat`
или `matched-mel-beat`. Последний — контрольный граф с теми же Q15 SRC,
окном, FFT, шагом и ритмическими узлами, что и компактный вариант. Его
спектральные признаки получаются из мощности FFT через Mel128 Slaney.
Сравнение с `reference-beat` измеряет различие полных систем. Сравнение с
`matched-mel-beat` оставляет общим PCM/STFT и измеряет совместное влияние
компенсации, проекции признаков, квантования и шкалы dB.

Replay декодирует общий WAV и подаёт одинаковые полные пакеты по 512
нативных отсчётов. Остаток явно указан в `summary.json`. `--drop-sample`
пропускает один целый пакет по заданному смещению и отмечает разрыв.
`onsets.csv` хранит центр окна и отдельное время доступности. Центр
компактного и контрольного Mel-окон вычисляется по интервалу `FrameBuffer`
и корректируется на фиксированную задержку Speex. Для исходного графа
центр равен концу пакета минус 1024 отсчёта. `beats.csv` сопоставляет индексы
маски с наблюдавшимися центрами окон. Каждая сетка является снимком
скользящего контекста и может пересмотреть прежние доли.

### Воспроизведение эксперимента

```powershell
cmake --preset release -DBUILD_GUI=OFF
cmake --build --preset release --target rhythm_replay
python tools/rhythm/compare_beat_graphs.py --replay cmake-build-release/bin/rhythm_replay.exe --out cmake-build-release/beat-comparison
```

Стенд генерирует моно PCM16 48 кГц с восемью модулированными тонами и
независимым расписанием атак. Фикстуры включают 90, 120 и 150 BPM, переход
90 → 150 BPM на 12-й секунде, пропуск пакета на 8-й секунде и тишину.
Длительность составляет 12 секунд на сценарий и 24 секунды для перехода.

Для локального Groove MIDI Dataset v1.0.0 можно повторить `--gmd <root>`
для каталогов с `info.csv` и парами WAV/MIDI. Стенд читает доступные пары
4/4 из test split и использует сетку метронома из MIDI с постоянным
темпом и отдельно сгруппированные удары MIDI. Анализатор получает только
WAV. GMD предоставлен Google LLC по CC BY 4.0. [Данные и атрибуция](https://magenta.tensorflow.org/datasets/groove).

Стенд считает Acc1/Acc2 по каждому снимку, включая прогрев и отказ
(BPM=0). Допуск составляет 4%, для Acc2 также допустимы кратности
½, 2, ⅓ и 3. Первая устойчивая оценка — время третьего подряд верного
снимка. Для маски долей оценивается F1 последней сетки внутри её
временного покрытия с однозначным сопоставлением ±70 мс. Оценка атак
применяет одинаковое внешнее правило локальных максимумов с интервалом
100 мс. `comparison.json` содержит результаты по каждому сценарию, доли
решений, ошибки кратности, задержки, хеши входов и разбивку бюджета
узлов. Тайминги — измерения на ПК без GUI и без декодирования WAV.

### Перенос на ESP32

FFT, компактные спектральные признаки, dB и математические ядра
ритмических операций переносимы. Для запуска графа прошивке потребуются
совместимый Q15 backend и подключение фабрики `dsp_graph_adapters` к
профилю ESP-IDF. Desktop capture, Qt и replay остаются в PC-композиции.
Текущие desktop-обвязки Speex используют RTTI для переноса состояния.
Окно Hann, таблица Billboard, геометрия полос и нот и параметры DP
готовятся заранее. Float32 используется в FFT, проекции амплитуд,
векторах dB и атак, ACF и массивах баллов DP. Сетку можно строить по
огибающей из 481 значения Float32 (1924 байта полезной истории)
параллельно с существующими 49 152 байтами UInt8-спектрограммы.

Числа по рабочим областям desktop помогают установить состав памяти.
Для оценки общей RAM, стека и flash нужны сборка и map-файл целевой
композиции, а для бюджета 15 мс — аппаратное измерение худшего кадра,
где совпадают FFT, ACF и DP. Период 60 Гц составляет около 16,67 мс.
Ресурсные измерения компактной спектрограммы без ритмических стадий
описывают только её собственный тракт.


## Essentia на компактной спектрограмме

Опциональный профиль `BARELIEF_RHYTHM_REFERENCE_GUI=ON` добавляет
`essentia-compact-spectrogram` в раздел эталонных алгоритмов. Пресет использует
тот же frontend 36 кГц / FFT4096 / hop600 с 48 широкополосными и 48 нотными
каналами. Признаки UInt8 декодируются в линейные амплитуды. Essentia Flux
считает абсолютную разность соседних кадров отдельно по каждому каналу
и суммирует её в одно значение. Частотная сетка и фаза для Flux не нужны.

Degara получает завершённые блоки по 480 значений атаки (8 с при 60 Гц)
и выдаёт BPM и позиции долей в блоке. После разрыва отсчёт блока начинается
заново. При нулевой огибающей блок выдаёт нулевой BPM и пустую сетку.
История для отображения остаётся 512×96 UInt8. Для ритма граф
хранит историю скалярной огибающей (1 920 байт полезных значений) и
однокадровые спектральные буферы. Общий frontend по-прежнему вычисляет фазу
текущего FFT-кадра, а в компактной ветви Flux фазовый порт не подключён.

`rhythm_reference_runner --spectrum-beat` поддерживает контрольные варианты
`complex`, `full`, `compact-float`, `compact-u8` и `compact-aubio-flux`.
Окна STFT, частота кадров, компенсация и трекер Degara общие. В `complex`
детектору подаются амплитуда и фаза общих 2047 бинов. В `full` те же бины
обрабатывает амплитудный Essentia Flux. Сравнение `full` с `compact-float`
показывает эффект сокращения спектра, а `compact-float` с `compact-u8` —
эффект квантования. Последний контроль использует положительные разности
Aubio на тех же UInt8-каналах и тот же Degara. Он изолирует детектор атак.

```powershell
cmake --build --preset release --target rhythm_reference_runner
python tools/rhythm/compare_beat_graphs.py --essentia cmake-build-release/bin/rhythm_reference_runner.exe --out cmake-build-release/essentia-comparison
```

Можно добавить `--replay <rhythm_replay.exe>` для предыдущих графов
и `--gmd <root>` для локальных WAV/MIDI. Стенд проверяет совпадение
интервалов STFT между вариантами Essentia и соответствие долей полным
восьмисекундным блокам.

Для парного сравнения без фазы добавьте `--matched essentia` к запуску с
`--essentia`. Этот режим сравнивает один тракт Essentia Flux → Degara
на полном спектре (2049 Float32 амплитуд с DC и Найквистом) и на первых
48 широкополосных значениях компактной спектрограммы (UInt8). Обе ветки
используют 36 кГц, Hann, FFT 4096, шаг 600 отсчётов и ту же компенсацию.
Полосы берутся с исходными границами 40–16 000 Гц. Нотные значения
в ритмическом варианте не вычисляются. Обе ветки хранят восемь секунд
огибающей атак и обрабатывают спектральные кадры потоком.

`--matched aubio` меняет детектор на Aubio Flux в обеих ветках и оставляет
Degara. Это предварительный контроль с тем же трекером. В `comparison.json`
для каждой ветки записываются точность BPM, совпадения долей с допуском 70 мс,
размеры подготовленных областей и время обработки на ПК.

## Холодный выбор политики StreamingRhythm

`rhythm_replay --graph streaming-rhythm` принимает явные холодные настройки:

| Аргумент | Значение |
| --- | --- |
| `--streaming-policy-id ID` | Идентификатор выбранного кандидата; сохраняется в `profile.policy_id` |
| `--streaming-tempo-refinement preliminary-only`, `refine-when-ready` или `refine-when-needed` | Существующий режим Analyzer; default `refine-when-needed` |
| `--streaming-budget-ops N` | Бюджет существующей стадии уточнения; default `30000` |
| `--streaming-refinement-period-frames Q` | Период разрешений уточнения; положительное целое, default `1` |
| `--streaming-adaptive-refinement "[8,1]"` | Явная пара `[maximum_period_frames, stable_frames]` для адаптивного `refine-when-needed` |

Период больше единицы разрешён только для `refine-when-needed`. Разрешение не гарантирует
исполнение: существующие проверки истории, интервала, неоднозначности и бюджета
сохраняются. `preliminary-only` не исполняет ACF, а `refine-when-ready` не превращается в режим без
уточнений от нулевого бюджета. При допустимом кадре продолжаются обычные
наблюдения, обновления состояний и выдача; период не пропускает входные PCM.
В `refine-when-needed` при пропуске ACF итоговая выдача использует уже рассчитанный порядок
кандидатов и фиксирует фактическую готовность на итоговой стадии. Если ACF
был запущен, итоговый порядок вычисляется заново, включая отказ вычисления ACF.

В переносимом `Analyzer` с `TimingPreparation` доступен экспериментальный
`Config::adaptive_refinement`. Для `TempoRefinementMode::RefineWhenNeeded` с единичным обычным
периодом задаются `maximum_period_frames` (1, 2, 4 или 8) и
`stable_frames` (положительное число принятых кадров). Новый кадр с
атакой или положительной активностью возвращает разрешение к единичному
периоду. Дальнейший период опирается на свежесть кэша и итоговые численные
состояния текущего кадра. Явный `Frame::budget_ops`, включая ноль, имеет
приоритет над разрешением регулятора. Обычная диагностика с
`Frame::t_pub` использует прежний фиксированный период. В `rhythm_replay`
пара доступна для `streaming-rhythm`, `corrected-paced`, `refine-when-needed` и периода `1`
с полным наблюдателем. Принятая пара сохраняется типизированными полями
`adaptive_maximum_period_frames` и `adaptive_stable_frames` в графе, а также
в `profile.adaptive_refinement` отчёта, связанного с SHA-256 этого графа.
Без явной пары действует обычный фиксированный период.

`tools/rhythm/select_policy.py` выбирает целую конфигурацию вне горячего ядра.
Семейство `uniform_streaming.v1` отклоняет Adaptive в профиле, графе и доказательствах
вызова. `adaptive_streaming_diagnostic.v1` задаёт одну заранее объявленную политику
с полем `adaptive_refinement` той же формы, что в отчёте. Для повторного прогона
требуются `--run-diagnostic`, один полный исходный отчёт и связанный с ним граф.
Селектор передаёт ту же пару и проверяет её по графу и отчёту нового запуска.
Результат остаётся `Uncertified` с пустым `selected_policy`. Учёт четырёх
завершённых процессов связывает аргументы обоих запусков с наблюдёнными затратами.

Протокол
`rhythm-policy-protocol.v1` явно задаёт упорядоченный конечный список политик,
scope входа/профиля/release/потребителей/затрат, численные ограничения полного J
и ресурсов и идентификатор процедуры парных интервалов CPU. Отсутствующие
обязательства сохраняются как `Uncertified`. Доказанное нарушение даёт
`Infeasible`; `NoFeasibleCandidate` допустим только при нарушении у каждого
объявленного кандидата. Среди допустимых недоминируемых кандидатов используется
заранее заданный порядок; это не объявляет шумный минимум доказанным победителем.

Manifest кандидата `rhythm-policy-candidate.v1` содержит его `policy` и
`documents`: относительный путь `path`, фактический `sha256` и `run_id` документа
измерений. Численные результаты поступают через явный порт
`rhythm-policy-metrics.v1`, связанный с теми же измеренными документами,
конфигурацией и scope. Каждая метрика имеет значение, единицу, смысл,
идентификатор вычислителя и реальные run IDs; для качества требуется отдельный
reference ID. Этот порт не выполняет разметку и не доказывает её корректность
по одному наличию идентификаторов. Если reference ID метрики воспринимаемых
акцентов совпадает с SHA-256 приложенной разметки `midi_note_on`, значение
метрики остаётся неизвестным. Ручной Boolean `PASS` не заменяет численные
свидетельства. Legacy `rhythm-evaluation.v2` даёт только частичную оценку:
onset не заменяет phenomenal A3, а CPU от ingest до drain не заменяет стоимость
всех обязательных фаз и процессов.

`--emit-metrics DIR` автоматически создаёт существующий
`rhythm-policy-metrics.v1` из привязанных документов кандидата. Сохраняются
реальные численные границы обработанного входа и доступные измерения с их
областью действия; отсутствующие полный J, разметка и полная стоимость остаются
неизвестными. Оценка качества должна относиться к тому же запуску. Нельзя
соединять качество от тяжёлого observer с затратами запуска, где он выключен.
Дополнительный manifest кандидата или отдельный вычислительный pipeline
для этого не создаются.

При привязанном `rhythm-groundtruth.v1` тот же порт содержит доступные ошибку
темпа, precision/recall/F1 синтетических акустических атак и покрытие доступных
выходов именно этого запуска. Используются существующие oracle и matcher.
Синтетические атаки сопоставляются по времени события в полуоткрытом
`onsets_extent_s`. Событие внутри интервала учитывается и при более поздней
выдаче в той же эпохе. Оценка требует завершённого прогона и доступных проекций
во всех сохранённых кадрах от начала интервала до конца эпохи, где ещё может
быть выдано такое событие.
Эти частичные показатели не заменяют phenomenal A3 или полный J.

```powershell
python tools/rhythm/select_policy.py --protocol protocol.json --candidate candidate.json --emit-metrics metrics --out selection.json
```

Для применения результата тем же существующим PCM runner добавьте
`--runner cmake-build-release/bin/rhythm_replay.exe --input input.wav --run-out fresh-run`.
Без `Feasible` и непустого `selected_policy` запуск отклоняется. Диагностический
запуск требует отдельного `--run-diagnostic`. Если ID не задан, берётся первая
политика с реально привязанным измерением в объявленном порядке протокола;
`--diagnostic-policy-id ID` позволяет явно указать её. Её mode/budget/period
передаются тому же StreamingRhythm из результата выбора, без повторного ручного
задания параметров. Диагностический результат хранится отдельно и не становится
допустимым результатом полного J. При обычном отказе `Uncertified` сохраняются
результат оценки и численные документы, возвращается код2, дочерний runner
не запускается.

Текущий потребитель поддерживает только профиль
`streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2`: исходные 48 кГц,
целевые 36 кГц, FFT4096/H600, 60 кадров/с, 96 peak-amplitude признаков,
центр интервала periodic Hann и исключающий конец. Release policy —
`integer_ceil_source_packet_end_from_preparation_origin`. Другие профили или
геометрия отвергаются, а не запускаются молча с defaults.
Во время ожидания очередного срока выпуска владелец подтверждает уже принятую
работу через штатный исполнитель. По достижении срока следующий пакет проходит
обычный допуск по свободным слотам, даже если предыдущая работа продолжается.
После успешного дочернего запуска сверяются фактические профиль, release, геометрия, policy ID,
mode/budget/period, вход, бинарник, файл графа и завершение обработки до записи
итогового selection-артефакта. Контрольный режим Bass/Hat передаётся дочернему
runner, когда его подтверждают отчёт и конкретные маршруты в графе кандидата.
Для запуска подтверждается штатная политика часов corrected-paced с отдельной
точкой отсчёта каждого процесса. Сроки свежести, упреждение и видимость по
умолчанию не заданы. Контрольный heavy replay может явно указать
`--streaming-owner-timing '[[9,9,9,9,9,9,9,9],0.17,0]'`. Первый элемент задаёт
сроки свежести `OnsetFusion`, `IOIGroup`, `CachedACF`, `AnchorSubdivision`,
`PreviousSupportedTempo`, `ConfirmedChange`, `AcousticChange`, `DerivedTempo`
по порядку. `null` оставляет срок соответствующего примитива неизвестным.
Следующие два числа задают требуемое упреждение и границу задержки видимости
от момента публикации владельцем когорты. Все значения указаны в секундах.
При повторном запуске селектор сверяет SHA256 этого аргумента, применённые
значения и профиль реальных часов. Проверка времени ограничена публикацией
владельцем когорты. Звукозахват и доставка внешнему потребителю имеют отдельные границы.
Артефакты без подтверждённой привязки доступны для офлайн-оценки.
Принятая численная постановка или механический тест
потребителя сами по себе не подтверждают музыкальное качество, выигрыш CPU,
полный физический пик RAM либо готовность микроконтроллерной реализации.


### Диагностический снимок Alternatives и Octave

`rhythm-streaming-pcm-evidence.v2` сохраняет в `frames[].decision_trace` реальные опубликованные
порты13 и19 того же cohort/key/receipt. `alternatives.columns/rows` используют
существующий контракт и порядок после `decide`, без повторной сортировки.
`t_obs` — собственный witness кандидата, который может быть старее текущего кадра;
его присутствие задаёт mask. У Octave собственного timestamp нет.
`octave.values` сохраняет mask/status/reason/chosen/gap/groups; именованные
`chosen_bpm` и `gap` дают null при отсутствии соответствующего бита, сохраняя известный0.
Недоступные payloads — null, доступная пустая таблица Alternatives — [].

Копии примитивов подготовлены до обработки отдельным ограниченным массивом,
который явно включён в `storage.decision_frame_*` и учёт observer. Это платная
диагностика, не новая DSP-ветвь и не часть capacity observer-off. Ambiguous без
независимых accent-групп не превращается в выбор октавы по внешней разметке.


### Внешний tempo-reference в numerical port

`--emit-metrics` также принимает существующий `rhythm-groundtruth.v1` с явными
non-synthetic `provenance.semantics` и `reference_semantics.tempo`. Входной SHA,
run ID, epoch и фактически обработанный extent должны совпадать. Tempo берётся
только из ограниченных `epochs[].tempo`, не из количества beat labels.
Reference без tempo оставляет ошибку/coverage неизвестными. Оригинальный
synthetic reference идёт через прежний scorer, без fallback на внешнюю ветвь.

Факты в `available_measurements[].quality` сравнивают retained top1 на
`content.center_s` с объявленным внешним tempo. Основная абсолютная ошибка
и octave-aware diagnostic остаются разными числами. Answered coverage не
означает определённый метрический уровень: отдельно сохраняются реальные
счётчики Octave Unknown/Ambiguous/Determined и выбранного BPM, available-empty
Alternatives и ссылка на исходные SHA-bound строки. Пропущенный decision trace
явно считается в missing_trace_frames и оставляет Octave determined coverage
неизвестной; счётчики описывают только наблюдённые payloads. Статус Tempo Estimate
из Octave не выводится.

Обычный selector сохраняет corrected-paced guard. Номинальная DAW-сетка не
становится acoustic-onset/A3 groundtruth, прогнозом или сертификатом full-J.

### Прогноз на дедлайне потребителя

Для проверки на границе публикации владельцем заранее закрепите SHA256
разметки в `protocol.scope.forecast_reference_sha256`. В привязанной
`rhythm-groundtruth.v1` секция `provenance.forecast_checkpoints` содержит
`consumer_boundary: "OwnerCohortLinearization"`,
`match_tolerance_samples` и непустой упорядоченный список `opportunities` с отдельными
`action_sample` и `truth_sample` в тактах исходного PCM. Каждый
`truth_sample` соответствует метке `epochs[].beats_s`. Нулевой допуск
требует точного совпадения, положительный задаёт строгое расстояние до метки
в неперекрывающихся интервалах. Эти данные получает только офлайн-оценка.

В штатном corrected-paced replay `frames[].publication.replay_receiver_acceptance`
сохраняет отдельный отсчёт того же монотонного провайдера после проверки всех
портов p0…19 и копирования записи когорты в ограниченное хранилище replay.
Отсчёт связан с полным ключом K, эпохой, ticket исходного блока и фактической
границей принятого PCM. Полностью доставленный `IssuedUnavailable` сохраняет
свой статус и может иметь этот отсчёт. При отсутствии доказанного отсчёта
поле опускается. `first_selected_callback_ns` и `last_selected_callback_ns`
по-прежнему отмечают поступление p12…19 перед копированием.

В `streaming-rhythm` режим `auto` выбирает управляемый расчёт фазы по
энергии PCM для corrected-paced источника 48 кГц, режима `refine-when-needed` с
обычной частотой ACF и объявленных сроков опоры для ранга и фазы.
`summary.json` сохраняет запрос, применённый режим и причину
недоступности в `policy.pcm_energy_selection`. При недоступной фазе
действует базовая политика потокового анализа. p19 по-прежнему содержит
типизированную оценку октавы.

Хост Core может подключить этот контроллер через
`prepare_streaming_pcm_energy` к готовой конфигурации графа и предоставленному
владельцем `StreamingRhythmTimingPort`. Core проверяет общий RAW-вход анализатора
и ветки `FrameBuffer(800, 800) → RMS`, входные часы и политику до установки
привязки для `auto`, `per-block` и `hold-and-recalculate`. Режим `auto` требует подтверждённой опоры
для ранга и фазы.
Для своевременного прогноза по-прежнему нужны отдельно заявленные границы
упреждения и видимости.

Без сохранённой схемы GUI открывает `basic-signal` с генератором, окном
отсчётов и графиком сигнала. В редакторе откройте «Пресеты → Потоковый анализ
ритма», чтобы загрузить редактируемую схему с монофоническим
захватом, общим FFT и веткой RMS исходного PCM. Пресет и Replay используют
один построитель `streaming_rhythm::make_shared`. Сразу после загрузки пресет
открывает «Показатели ритма» с кандидатом и принятым темпом, статусами темпа
и сетки, фазой, активностью и силой акцента. Из узлов схемы также можно
открыть историю кандидата темпа и RMS входного PCM.

В свойствах анализатора ритма разделены «Уточнение темпа» и «Обновление фазы
долей». Для уточнения настраиваются вычислительный бюджет и интервал в
кадрах. При монофоническом системном звуке Windows 48 кГц и подключённом входе
«RMS PCM для фазы» можно выбрать «Пересчёт на каждом подходящем блоке» или
«Удержание с пересчётом». Режим «Автоматически» выбирает удержание при
совместимом тракте. Фаза относится к границе принятых
отсчётов PCM, а время следующей доли указывает первую долю строго после
этой границы. Начало окна признаков сохраняется как координата наблюдения.
Сертификат времени показа на
физических часах для системного звука недоступен. При несовместимом тракте
автоматический режим оценивает фазу по кадрам признаков. Вход RMS необязателен
и дополняет кадры признаков энергией того же источника. Редактор отклоняет
несовместимую настройку пересчёта или удержания и сохраняет рабочую схему.
Тракт с проверенной привязкой времени файла к монотонным часам
и квитанциями принятого PCM собирают `rhythm_replay --graph streaming-rhythm`
в режиме `corrected-paced` и `rhythm_reference_runner --streaming-btrack-grid`.

`--streaming-beat-phase-update` принимает `auto`, `per-block` и `hold-and-recalculate`.
`per-block` пересчитывает фазу на каждом подходящем новом блоке RMS.
`hold-and-recalculate` использует фазу с исходным доказательством и сроком опоры,
пока совместимое предложение периода остаётся доступным в текущем ранге.
Следующий подходящий новый блок запускает пересчёт после целого периода
или после утраты опоры. Нулевая энергия не продлевает срок опоры.

Параметр `--streaming-pcm-energy-phase-at-raw N` запрашивает одну
диагностическую оценку фазы
после полного принятия первой когорты с исходной границей RAW не меньше N.
`--streaming-pcm-energy-owner` разрешает однократное применение того же
метода до публикации владельца при объявленной политике времени.
Дополнительная ветка того же графа считает RMS полных неперекрывающихся
блоков по 800 отсчётов исходного моно PCM 48 кГц до ресэмплинга. Оценка
использует только блоки, чьи исходные данные покрыты опорой текущей когорты
и чей RMS уже принят к моменту её закрытия.

`pcm_energy_phase` хранит фактическую границу, ключ когорты и отдельный
отсчёт завершения диагностической оценки. Веса равны положительным
разностям квадратов RMS между соседними блоками. Для каждого допущенного
предложения периода P проверяются P/2, P и 2P. Требуются три
положительных изменения с размахом не менее 4P, когерентность при P
не ниже 0.65 и превосходство над обеими гармониками и прочими
допущенными периодами вне численного округления. Возраст опоры
отсчитывается от последнего положительного изменения. При применении
фазы владельцем публикация p0…19 проходит штатные проверки допуска
темпа, свежести, горизонта и упреждения.

Для оценки на этой границе в той же SHA256-привязанной разметке задайте
`consumer_boundary: "ReplayReceiverAcceptance"` и целое неотрицательное
`required_lead_samples` в отсчётах исходного PCM. Оценка берёт последнюю
полностью принятую когорту на каждом `action_sample` и проверяет запас времени
по границам цели в момент принятия. В момент действия прогноз должен оставаться
в пределах срока годности и указывать на будущую долю. Доставленный
`IssuedUnavailable` заменяет прежнюю когорту в момент своего принятия.
Оценка использует опубликованные сертификаты потокового анализа и хранит границу принятого
PCM той же когорты. Если момент принятия или порядок доставок не подтверждён,
запас времени считается неизвестным. Граница `OwnerCohortLinearization`
сохраняет прежнюю оценку по времени публикации владельцем.

Оценка берёт последнее доступное состояние на дедлайне и проверяет срок
годности и горизонт удержанного прогноза. Она сохраняет ключ реально
наблюдённой версии, использует ту же когорту `state`, `grid_estimate` и
`forecast` из `frames[].decision_trace` и учитывает более поздние
недоступные состояния только если они уже видны на дедлайне. При
неустановленном моменте инвалидирующего исхода или неполном покрытии
дедлайна результат остаётся `Uncertified`. Диагностика не меняет правила
выбора стратегии и не устанавливает задержку внешнего потребителя.


### Наблюдение State16 и Changes17

Флаг `--streaming-controlled-c1` включает две заданные полосы Bass/Hat для
контрольного PCM в `streaming-rhythm` с `corrected-paced`. Mapper выделяет
акценты из PCM того же графа и передаёт их в Analyzer. В отчёте
`external_accents` обозначает этот вход Analyzer, а
`effective_onset_channels` — число полос детектора. Обычный replay
использует встроенный наблюдатель.

`frames[].decision_trace.state` сохраняет actual Float64[26] State16 с исходными
columns/mask: primary/grid, собственный last-ACF witness и доступные поля
forecast target, previous tick, publication/visibility/lead bounds.
`decision_trace.changes` сохраняет обе actual строки Changes17 в порядке
current/previous: present, acoustic_only, from/to, point/confirm и support.
Ни witness, ни point/confirm не заменяются временем текущего callback.
`decision_trace.tempo_dynamics` сохраняет строку3 порта12 Estimates с теми же
21 колонками и mask, что и `grid_estimate` для строки2. Status, reason, опора,
возраст и готовность берутся из опубликованной оценки TempoDynamics.

Порты копируются из того же проверенного cohort/receipt до освобождения
borrowed payload. State, Changes и TempoDynamics занимают 65 Float64 в отдельно
подготовленном decision frame с размером из `storage.decision_frame_*`.
Недоступные payloads — null; доступные no-change
строки сохраняют present=0. Mask различает известный0 и отсутствующее значение.
Наличие nominal future target не означает physical Timely: статус, маски,
clock/receipt и границы остаются самостоятельными доказательствами.

`decision_trace.refinement` сохраняет четыре UInt64-поля Diagnostics18 из того же
cohort. `schedule` описывает решение о расчёте текущего ACF, `heavy_executed`
подтверждает его успешное завершение, а `acf_pair_units` и `possible_acf_pair_units`
показывают учтённую и возможную работу в условных единицах. Это не время CPU.
Недоступный Diagnostics18 даёт `values: null`.


### Контекст исполнения измеренной политики

Heavy `rhythm-streaming-pcm-evidence.v2` также сохраняет в identity фактические
`workers` и `packet_samples` из разрешённых Options прогона. Это параметры
исполнения, не вывод из геометрии, номера policy или текущих CLI defaults.
При неизвестном контексте — null: старый артефакт остаётся читаемым как
измерение, но не подтверждает сравнимость нагрузки и не разрешает apply.

Existing selector наследует оба параметра для heavy и capacity, отклоняет
смешанные контексты одного кандидата, несовпадающий packet override и отсутствие
доказанного контекста исполнения. После выполнения проверяется фактический
worker/packet context нового артефакта. Различные workers в ресурсном сравнении
фиксируются как отдельные конфигурации; равенство музыкальных гипотез само по
себе не подтверждает одинаковую temporal admissibility или full-J.


### Стоимость завершённой калибровочной цепочки

`rhythm-policy-candidate.v1` может дополнительно содержать `completed_resources`.
Это ссылки `{path, sha256}` на уже сохранённые `receipt`, `owned_processes`,
`samples` (JSONL), `guard`, `setup`, `source_manifest`, `streaming_source_manifest`,
`selection`, `basis_protocol`; `producer_run_id` и `apply_run_id` называют два
разных отчёта потокового анализа того же candidate. Новый resource manifest не
создаётся. Принятый single-PID `rhythm-process-resources.v1` сохраняет прежнюю
границу ingest/drain; его нельзя переименовать в стоимость всей цепочки.

Для `cost_scope_id=mandatory_controller_source_selector_apply_lifetimes.v1`
адаптер проверяет завершение, PID/birth/ancestry, порядок source→selector,
источник/бинарник/PCM/graph/profile/policy/epoch/workers/packet/extent и SHA
документов. Отчёты и схема графа должны находиться внутри времени жизни своего
процесса; фактическое тело controller и первоначальный protocol остаются в
provenance. CPU — сумма SELF kernel+user четырёх уникальных PID, включая
controller startup, candidate/hash glue и teardown. Дочерний CPU не вычитается
из родительского и phase subtotals не прибавляются повторно. Неполные роли,
неизвестные/убывающие counters или противоречивые дубликаты отвергаются.

Существующий `--emit-metrics` сохраняет численный факт в
`available_measurements` с `applicability=observed_invocation_only`. При явно
заданном CPU-требовании он также заполняет соответствующий `metrics` scalar
`complete_process_cpu` в ns; новый бюджет автоматически не придумывается.
RAM сохраняется только как именованный overlap-aware envelope рабочих наборов
охваченных процессов. Это не exact simultaneous peak и не сумма уникальных
физических страниц; `physical_ram.value` остаётся неизвестным. Недоступная память
не превращается в нулевой расход.

Стоимость известна после завершения diagnostic apply. Она не доказывает цену
предыдущего выбора или нового запуска. Поэтому сохраняется обязательная причина
`completed-flow cost is observed invocation only, not a preexecution cost bound`:
обычный запуск остаётся `Uncertified/null/refused`. Удаление этой причины из
готового metrics-файла её не отменяет: loader повторно проверяет resource-ссылки,
а оценки ресурсов потока без таких ссылок не дают допуска. Перенос calibration
на будущий запуск требует отдельно принятой процедуры; этот адаптер её не
изобретает. Существующие partial/direct-child receipts читаются в прежнем scope.

### Явная модель контролируемых акустических источников

`RhythmAnalyzer` по умолчанию использует `accent_source_model=disabled` и
`accent_channel_count=0`: работает прежний спектральный observer с неизвестным
типом источника. Опциональный `controlled-signatures.v1` — явное предположение
вызывающей стороны о компонентах специально контролируемого PCM. Оно не
распознаёт инструменты по полосам и не проверяет соответствие произвольного WAV
заявленной модели. Для обычных смешанных FL/RWC записей такая модель не доказана.

Для штатного `rhythm_replay --graph streaming-rhythm` с подтверждёнными часами
`--streaming-peak96-spectral-roles` включает гипотезу `peak96-role-majority.v1`.
Она использует тот же калиброванный спектр, шаг 600 отсчётов при 36 кГц и одно
подтверждение общей атаки. На исходной вершине атаки сравнивается сумма
положительных приращений полосовых амплитуд в низкой полосе 0 и в полосах
32–95 с половиной суммы по всем 96 полосам. Только однозначное превышение
даёт роль Bass или Hat. Остальные атаки сохраняют Unknown. Роль доступна
после подтверждающего спада при полной причинной опоре и публикуется в p14
с исходным идентификатором p15. Акустическое событие и контекстная оценка A3
сохраняют своё время и опору. Спектральная роль является гипотезой о звучащем
компоненте, требующей отдельной проверки на записи.

Настройки находятся в существующем transform `values`. Для одного или двух
маршрутов задаются `accent_i_first`, `accent_i_count`, `accent_i_kind`,
`accent_i_provenance`, `accent_i_group`, где `i` —0 или1. Индексы и count относятся
к явно настроенным входным features, а не к герцам. Числа задаются точными
`uint64` literals и проверяются на UInt32/геометрию; count положителен.
Разрешены `Bass`, `Snare`, `Clap`, `Hat`, `Unknown`. Известный Kind требует
ненулевых provenance/group; два представления одной group обязаны иметь один
Kind. Две разные group не могут читать один и тот же диапазон `first/count`
одного входного кадра. Неизвестная версия модели или несовместимые настройки отвергаются cold
атомарно. Здесь Kind/group являются утверждением source model, а не результатом
обученного классификатора или значением из reference labels.

Один prepared `PreparedOnsets` получает реальные features того же shared
frontend. Подтверждённые peaks сохраняют измеренные strength, `t_obs` и
информативный `t_support`. Два представления одной physical group проходят
существующий causal `PreparedOnsetFusion`: публикуется одно событие с максимумом
strength и минимальным участвующим provenance, без суммирования votes. Маска
участвующих маршрутов хранится отдельно для аудита; она не создаёт независимую
group. Разные groups сохраняют отдельные события.

Обычный и потоковый пути передают bounded owned span в существующий
`Frame.accents` перед Analyzer. Включённый источник без подтверждённых peaks
передаёт явный пустой span и не запускает запасной spectral observer. При переходе
к явному span Analyzer очищает накопленное состояние встроенного детектора и fusion
один раз. Последующие явные кадры обходятся без повторной очистки. Память
детектора, fusion, выходов и cache выделяется и учитывается до обработки;
hot path не расширяет контейнеры. Retry одного source frame повторно использует
тот же результат. Reset/разрыв/смена epoch или profile сбрасывают pending state;
совместимое cold copy переносит его целиком. Preflight refusal не потребляет
observer; отказ Analyzer после materialization инвалидирует его и требует Gap.
Accepted NoDelivery не откатывает уже принятое DSP/observer состояние.

Кандидаты ACF и их кратные периоды вычисляются непосредственно из целого
лага и частоты кадров. Каждый период округляется один раз после масштабирования.
Условия октавного выбора и сравнения близких периодов остаются прежними.
Фаза акцентной иерархии вычисляется по остаткам относительно полупериода.
Чётность числа полупериодов задаёт знак вклада. Для покрытия по-прежнему нужны
как минимум три позиции сетки в исходных границах и определённая фаза.

`t_support` — время информативного подтверждения в content clock, не physical
ready и не конец STFT окна. Prefix/no-future сравнение использует фактически
прочитанное окно и source frontier. готовность и публикация потокового анализа по-прежнему
устанавливаются штатными receipts. Проверка контролируемого PCM→typed source→
Hierarchy не является оценкой perceived A3 или разрешением обычного real-WAV
контроллера.

`--streaming-postdurational-accents` включает отдельные прогнозы для обычного PCM
в corrected-paced StreamingRhythm. Порты 0…19 сохраняют исходные значения и
контракты. Существующий владелец публикации передаёт типизированный результат
для принятого `Issued` независимо от определения темпа или сетки. Режим
не входит в протоколы выбора Uniform/Adaptive и не принимает controlled C1
или capacity-only.

Опциональный `--streaming-note-onsets off|legacy|local-peak` подключает
неквантованный NoteSpectrum MIDI 48–95 к тому же калиброванному амплитудному
спектру. Один детектор получает Peak96 в режиме `off` или NoteSpectrum в
режимах `legacy` и `local-peak`. В последнем режиме зарождение атаки
связано с ростом локального спектрального пика. Peak96 во всех режимах
остаётся входом оценки темпа, а выбранные подтверждённые атаки участвуют в
обычном построении событий и контекста. Опция требует явного времени
владельца и `--streaming-postdurational-accents`. Без неё граф прежний.

Модель `postdurational-median3.v1` использует пять фактически подтверждённых
атак одного спектрального наблюдателя. Текущий межатаковый интервал сравнивается
с медианой трёх предыдущих по точным отсчётам начала окна. При превышении
медианы сила равна (интервал − медиана) / (интервал + медиана). При равном
или меньшем интервале оценка равна нулю. Горизонт пяти атак ограничен 8 с.
Сила атаки, MIDI и текущая оценка сетки не используются.

`contextual_accents` в отчёте о потоковом анализе PCM хранит опору пяти событий, время
атаки, последнее информативное подтверждение и реальные отметки результата и
публикации владельца. Отсутствие подтверждённого кандидата и недостаточный
контекст отличаются от нулевой оценки. Метка source offer и принятая граница
PCM имеют разные значения. Это проверяемая модель одного вида воспринимаемого
акцента. Её качество по независимой разметке слушателей пока не измерено.
