# Essentia на общем спектральном frontend

`essentia_adapted::append` из `numeric_essentia_adapted_graph.h` подключает полное
классическое семейство к явным `rhythm_frontend::Ports`. Standalone-композиция
`essentia_adapted::example` использует тот же `PreparedGraph`/`GraphExecutor`.
Все ветви обрабатываются последовательно. Композиция не создаёт PCM FFT,
ресэмплер или окно: сырой полярный спектр и неоконный PCM поступают из общего
frontend. Оригинальные whole-PCM рецепты сохранены отдельно для своих исходных
геометрий и не вызываются этим адаптированным графом.

По умолчанию физическая геометрия — 36 000 Гц, периодический Hann4096,
шаг600, 60 кадров/с. Используются все2049 бинов k=0…2048 с DC и Найквистом.
Входные амплитуды сырые, без FFT/оконной нормировки и Billboard. Калиброванная
амплитуда общего frontend и компактный observer имеют самостоятельные порты.
Изменение Fs/N/hop реально меняет геометрию фильтров, выбор информационных
бинов, нормировку Percival и шкалу времени, а не только подписи контракта.

`PreparedAdaptedEssentiaFeatures` использует существующие численные ядра.
Complex/RMS/MelFlux, InformationGain, комплексные расстояния → ERB,
Percival OSS, SuperFlux и Legacy-признаки обновляются **каждым** входным кадром.
Общий HFC и complex используются повторно. Никакой whole-PCM рецепт не
вычисляет скрытый второй спектр.

| Направление | Подготовленный путь и доступные результаты |
| --- | --- |
| Degara | complex → отдельный PeriodBeatTracker → BeatIntervalSummary |
| MultiFeature | пять ODF complex/RMS/MelFlux/emphasis/information → отдельные пять trackers → agreement → summary; Degara использует первый из них |
| GlobalOnset | InformationGain и ERB → BandBeatEmphasis, обе ODF доступны отдельно |
| LegacyRhythm | все11, onset3 и bands8: TempoTap → TempoTapTicks на каждом кадре → Pool с повторными наблюдениями → refinement → BPM vote, ticks/IBI/BPM/observations |
| OnsetRate | общий [HFC,complex] → исходные fusion/FIR/selection; standard и streaming, времена атак, частота, реальная длительность |
| Percival/PulseTempo | общий OSS → оконная корреляция → harmonic enhancement → pulse scoring → Gaussian lag consensus и исходные фиксированные SVM коэффициенты |
| LoopBpmEstimator | Percival BPM → LoopLengthConfidence на реальном PCM → округление/порог; fit не является вероятностью правильного beat grid |
| Trajectory/SuperFluxExtractor | исходные triangular bands → задержанный max/flux → contrast peak accumulator; события текущего снимка |
| NoveltyTempoHistogram/BpmHistogram | FrequencyBands → BandNovelty → полный novelty/Fourier tempo histogram, кандидаты и tempo path существующего ядра |
| FixedTempoCandidates | та же novelty с явными Fs/hop, исходные threshold/tatum/ACF процедуры |
| Harmonic / tempo change | HarmonicTempoCandidates, TempoChangeSections, BeatIntervalHistogram как самостоятельные параметризуемые helpers |
| Danceability | реальный PCM → 10ms activity/integration/DFA; score и явный FluctuationStatus, диагностическая ветвь |

Каждая настройка самостоятельного helper задаётся в его существующем узле.
Композиция строит один рабочий вариант каждого направления. Она не размножает
все комбинации параметров. Объём истории `Options::context_seconds` (8 с),
окно Percival (6 с), периодный контекст Legacy (8 с) и
`Profile::grid_refresh_seconds` (0,2 с =12 кадров) настраиваются отдельно.
Ёмкость observer512×96 не ограничивает музыкальный контекст.

MelFlux имеет явные `mel_low_hz=0`, `mel_high_hz=4000`, `mel_bands=40`:
HTK/log10 warped, unit-sum, power, amp2db и положительный flux. ERB имеет
явные design Fs=physical Fs, low80, high=Nyquist, width1, bands40. InformationGain
округляет физические40…5000Гц к реальным бинам. Legacy FrequencyBands использует
физический Fs и исходные девять границ40…17181,13Гц; TempoScaleBands получает
**реальный hop600**, а не исходный непроброшенный frameTime512.
Профиль, у которого исходные Legacy/SuperFlux границы выше Найквиста, отвергается
при подготовке. Невалидные геометрии и численные значения не получают fallback.

Общий PCM остаётся неизменным. Source noise injection Legacy не применяется:
он менял бы сигнал отдельно от уже вычисленного общего спектра. Границы тишины
считаются исходной `FrameSilencePolicy` по фактической средней мощности
**неоконного** PCM, затем участвуют в исходном refinement. Это явная адаптация
к единому frontend, а не обещание численного совпадения с другим source-окном.
SuperFlux pre-maximum имеет минимум два фактических кадра: исходные30ms
при60Гц усекались бы до одного и нарушали бы контракт готового max kernel.

## Время и состояние

Истории хранят только заполненные строки с их реальными координатами. После
разрыва/смены epoch несовместимая история и временные состояния сбрасываются.
Короткий поток не достраивает PCM-окно и не выдаёт будущие FFT-кадры. EOF
не создаёт дополнительных спектральных наблюдений. Незавершённый интервал
обновления остаётся без нового снимка; последнее значение остаётся снимком
его собственного исходного интервала, а не новой оценкой на EOF.

Снимки могут пересматривать прежние события. Tick/onset payload задаёт локальные
секунды от первого наблюдения текущего контекста. История содержит абсолютную
координату первого наблюдения; новые adapted recipes дополнительно отдают
`Float64 snapshot origin`. Ноль — допустимое начало. Оконная отметка общего
frontend задаёт первый sample реального STFT-окна, а nominal SRC content delay
остаётся отдельной рациональной величиной в stamp. Callback/CLI фиксирует
`t_available` по фактически принятой границе ingress. Он не подменяется
`t_event`, `t_observation` или номинальной задержкой SRC.

PCM-контекст покрывает те же реальные STFT-окна: N+(R−1)·hop отсчётов для R
наблюдений. Первая полная рамка сохраняется один раз, затем добавляется только
новый hop. Перекрытие не дублируется. Поэтому standard OnsetRate делит число
атак на (N+(R−1)·hop)/Fs, а streaming — на R·hop/Fs. Loop fit и Danceability
получают этот реальный PCM-контекст без добавленной нулевой предыстории.
OnsetRate smoothing/threshold delay переводится из исходных5/(44100/512)с
в round(duration·Fr), минимум два реальных кадра; исходный recipe не меняется.

InformationGain в момент i описывает i−5; её событие имеет смещение −5/Fr.
Пять ODF используют одинаковые60Гц, без фиктивного удвоения частоты. Кандидаты
остаются отдельными потоками. Перед agreement их физическое выравнивание
задано `time_offsets_seconds=[0,0,0,0,-5/Fr]`; отрицательные события за границей
текущего контекста отбрасываются. Выходной выбранный tick-vector уже выровнен.
SuperFlux до третьего реального кадра имеет отдельный availability-флаг;
его первые два нулевых слота не выдаются за полученные novelty-токены.

Тишина даёт доступные нулевые ODF, пустые ticks и BPM0. Это отличается от
недоступного входа или ошибки. Source confidence сохраняет исходную шкалу
information gain; она не ограничивается диапазоном0…1. Признаки Danceability
содержат собственный статус недостаточного/нулевого fluctuation-контекста.

До заполнения запрошенного музыкального контекста пять candidate trackers
получают доступные пустые ODF-снимки и выдают пустые результаты. Сами60Гц
ODF-потоки продолжают публиковаться целиком; `Ports::readiness` отдельно даёт0,
после заполнения —1. Это поддерживаемый метод без результата, а не недоступный
метод. FixedTempoCandidates аналогично выдаёт пустые текущие диагностики и
`InsufficientContext`, пока не собрана его фиксированная подготовленная длина.
Он не дополняет незавершённый контекст будущими нулями и не запускает подготовку
FFT в горячем пути.

Все рабочие массивы и границы Pool/ticks готовятся заранее. Исчерпание ёмкости
даёт отказ без усечения событий. Запросы ресурсов чистые, не запускают FFT и
не выделяют память. Graph assessment учитывает объекты, owned descriptors и
вложенные рабочие буферы; обработка не расширяет контейнеры.

## Проверки адаптации и пределы качества

Профильный runner исполняет все26 направлений на60,36,48,120Гц, на дробной
частоте36000/601Гц, при физическом Fs48000/N2048 и при настоящем Speex Q15
SRC48000→36000. Для расширенных профилей сравниваются все доступные численные
выходы каждого узла на каждом наблюдённом префиксе при пакетах97 и4096 отсчётов.
Это проверка всей композиции, включая пять отдельных ODF/candidate-путей,
agreement, Legacy11/3/8, helpers и диагностики. Она не является source parity
или оценкой качества на музыкальном корпусе.

Контрольный сигнал120BPM содержит восемь меняющихся тонов и затухающие атаки.
Runner отдельно сообщает строгую абсолютную ошибку и octave-tolerant ошибку,
сохраняя сырой выход. Функциональные/геометрические проверки не подменяют
строгую точность. Новые веса или коррекция по известной разметке не входят.

Аудит шкал Percival:

| Стадия | Единицы адаптации |
|---|---|
| magnitude compression | Реальное N: log(1+1000·magnitude/N), общий Hann |
| FIR исходных15 коэффициентов | Явная передискретизация исходной impulse response в секундах; source rate44100/128Гц; линейная интерполяция, сохранение DC gain, causal center округлён с ошибкой ≤0,5 реального кадра |
| OSS framing | ceil(window_seconds·Fr), ceil(update_seconds·Fr), фактический Fr=Fs/hop |
| ACF и peak search | FFT по OSS, не PCM; лаги в реальных ODF-кадрах, bounds Fr·60/BPM |
| harmonic enhancement/pulse scoring | Dimensionless ratios2/4, subdivisions3/2 и четыре периода; фазы/лаги реальных ODF |
| Gaussian histogram | Реальный лаг переводится round(lag·(44100/128)/Fr) в исходные координаты; 414 bins, sigma10 и ±10 сохраняют физическую исходную ширину ≈29,025ms |
| classifier | Исходные три features: relative energy ниже lag−10, около lag/2±10, uncorrected BPM; неизменные min/max и линейные SVM-коэффициенты |

Перевод lag — преобразование координаты, без удвоения/дублирования ODF или
будущих наблюдений. Histogram output1 использует canonical source lag units,
не текущие ODF frame ordinals. Output3 (`Ports::pulse_diagnostics`) содержит
[uncorrected BPM, octave multiplier, canonical lag, feature0, feature1,
feature2]. Ограничения корреляционного поиска не являются clamp после
classifier. До этого аудита растянутые FIR/neighborhoods давали240BPM на36/48Гц;
это ошибка шкалы прежней адаптации, а не доказанная intrinsic limitation.
Исходные source recipes продолжают использовать точные15 coefficients;
адаптация rate запрашивается только явно. Новый runner проверяет побитовое
совпадение default и explicit source-rate FIR, DC gain, симметрию и center.
Factory создаёт четыре Pulse outputs; ранее подготовленные descriptors с тремя
outputs0…2 по-прежнему допускаются и исполняются без diagnostic port3. Иная
арность отвергается family assessment. Descriptor и payload resources считаются
по фактически объявленным портам; общая registry не содержит фиксированной
арности и для добавления diagnostic port не менялась.

Явный `advance_unavailable_source` для известного PCM clock использует общую
typed-zero policy:4095 реальных+1 явно продвинутый zero отсчёт завершают одно
доступное окно с текущей lineage. Это отдельная API-операция; обычный EOF никогда
не вызывает такое дополнение. Provider sequence watermark не расходуется
локальным clock advancement. Короткая/пустая история и unavailable method не
смешиваются с этим доступным численным нулём.

После SRC геометрический exclusive bound целого output PCM равен ceil от
покрытого source-интервала в выходных отсчётах. Это отличается от физического
`t_available` меньше чем на один выходной отсчёт: например20661/48000с даёт
15496 в exclusive координатах36000Гц. Runner хранит физическую границу отдельно,
проверяет, что последний наблюдённый отсчёт ей предшествует, и не округляет
время доставки до геометрического bound. EOF не дополняет вход нулями.

## Admission, reuse и владение снимками

Перед изменением builder `append` вызывает общий холодный
`rhythm_frontend::matches_profile`. Fs/N/hop/window/periodic и фактические пары
портов должны совпадать с существующим frontend. Нельзя передать Profile с
hop601 к реально построенному hop600 и затем пересчитать происхождение PCM
по вымышленному шагу. `grid_refresh_seconds` и музыкальные истории независимы
от физической геометрии: их изменение допускается без подмены frontend.

Legacy `minimum_bpm`/`maximum_bpm` передаются в исходный поиск для всех11/3/8
layouts. Допускаются конечные целочисленные численные значения; диапазон и
минимальная ширина проверяются исходным kernel admission. Невозможная пара
отвергается до обработки. Это не clamp конечного BPM и не fallback к40/208.
Для контролируемых120BPM: диапазон140…200 даёт доступный no_result;100…140
даёт реальные оценки около121,5BPM во всех трёх layouts.

PCM ring принимает первый N целиком, затем каждый новый hop на каждом кадре.
Полный port13 материализуется только через `hop` spectral frames; builder
вычисляет этот целый cadence из `grid_refresh_seconds`. В промежутках port13
доступен как пустой снимок без sample interval. Это отсутствие нового снимка,
а не пропуск PCM ingestion или недоступный метод. `Ports::pcm_snapshot` проходит
через **materializing FrameStride**: он владеет отдельным выбранным снимком.
Поэтому старый снимок не меняется даже во время подготовки следующего refresh
до публикации его новой отметки. За2с:9 полных producer snapshots вместо114,
355464 float вместо4331544. Owning FrameStride дополнительно копирует только
эти9 выбранных снимков. Все состояния и размеры контекста сохраняются.

Clone глубоко копирует per-frame features, PCM ring и cadence. Compatible Apply
с теми же descriptor/settings/ports копирует подготовленные Features states без
нового выделения памяти и сохраняет фазу. Producer/generation/gap/clear reset
очищают текущую историю до первого нового полного окна. Тесты проверяют весь
PCM suffix, wrap и байтовую стабильность предыдущего owning-снимка, в том числе
на refresh до доставки нового PCM-порта, затем unavailable/provider recovery.

У независимого `NoveltyTempoHistogram` сохраняется существующая declared
reset-on-reprepare policy. В наблюдаемом Apply его порты0/2/4/5 могут пересмотреть
численные snapshots; остальные continuing outputs и PCM проверяются точно.
Этот helper остаётся включённым: cadence, available outputs и отсутствие ошибок
проверяются отдельно. Это не обещание общей побитовой неизменности всех
ретроспективных оценок после Apply и не waiver независимой приёмки.

Standard OnsetRate извлекает события один раз. Streaming-путь получает явными
рёбрами те же времена событий, число наблюдённых строк и Float64 origin и
считает только свою длительность/частоту. Его трёхвходовый formatter не готовит
и не исполняет второй fusion/smoothing/threshold/cleanup kernel. Самостоятельный
двухвходовый streaming helper остаётся доступен. Prefix checks сопоставляют
времена/origins обоих режимов и их разные точные duration divisors.

MelFlux, trajectory и FrequencyBandEnergy получают один общий **Float32 m²**,
сохранённый до отдельных исходных band dot-products. Это не frontend
Re²+Im²: округление может отличаться. В трёх проекциях отключено повторное
squaring, порядок суммирования/weights сохранён. Default FrequencyBandEnergy
API продолжает квадратировать magnitude; явный `square_magnitude=false`
принимает уже вычисленный квадрат. Два физических профиля проверяют точное
совпадение с исходными square-inside-filter путями.
