# Aubio и BTrack на общем frontend

`core_app/numeric_adapted_reference_graphs.h` предоставляет независимые
`aubio_adapted::{append,make,example}` и `btrack_adapted::{append,make,example}`.
`append` принимает существующие `rhythm_frontend::Ports` и явный `Profile`.
Оба `append` до добавления узлов вызывают `rhythm_frontend::matches_profile`:
фактические Fs/N/hop/window/periodic и ссылки канонического frontend должны
соответствовать заявленному Profile. Несовместимость отвергается без частичной
модификации графа;601 не подменяется600. Refresh и длины family histories
независимы от физического профиля и проверяются своими настройками.
Оба семейства можно добавить к одному frontend и получить одну PCM RFFT за
кадр. `make` создаёт внешний mono источник id1, Speex Q15 quality5 и полную
цепочку семейства; `example` добавляет обычные представления. Это опциональный
GPL/AGPL research target, не неявная зависимость основного приложения или SDK.

По умолчанию PCM имеет Fs36000, N4096, hop600, периодическое Hann и 60 кадров/с.
Используются полные **2049 bins0…2048**, включая DC и Nyquist, без Billboard,
нормировки FFT или калибровки амплитуды. Нет исходного frontend 44100/1024/512,
скрытой FFT PCM, нового executor или собственного потока вычисления.
Все операции исполняет существующий `PreparedGraph` последовательно.

Общий FFT имеет начало фазы в начале нециклически-сдвинутого Hann окна.
Исходная перестановка половин PCM из старых recipes здесь **не применяется**:
оба семейства принимают явно опубликованную общую фазу. Постоянное смещение
фазы нечётных bins на pi меняло бы стартовый predictor; данный адаптированный
вариант определяет стартовые истории в общей системе фаз. Он не заявляет
битовую эквивалентность прежнему frontend. Для BTrack отрицательная половина
не вычисляется повторно: общая `PreparedSpectralDescriptor` учитывает
сопряжённую симметрию, кратность2 внутренних bins, кратность1 DC/Nyquist и
оба исходных частотных веса для HFC/HFD.

## Aubio

`Config::method` и `tempo_method` независимо выбирают Energy, FrequencyContent
(HFC), Complex, Phase, WeightedPhase, ModifiedKullbackLeibler, KullbackLeibler,
SpectralFlux, SpectralDifference и OldDefault (alias HFC). Energy этого
семейства — сумма квадратов **спектрального модуля**. Phase/WeightedPhase и
SpectralDifference используют существующий histogram core; complex/phase
получают общий phase отдельным входом.

Каждая ветвь состоит из `OnsetMagnitude → OnsetDescriptor → AdaptivePeakPicker`
и отдельного `PcmSilence` полного неоконного PCM. `onset`/`tempo` overrides
настраивают whitening, его floor/relaxation, compression, threshold, silence,
delay в hops и minimum interval в секундах. При отсутствии override выбирается
соответствующий перенесённый recipe. Frame period whitening всегда hop/Fs.
`picker_pre`/`picker_post` задают историю исходного адаптивного picker.
Коэффициенты фильтра остаются настройками отдельного узла `AdaptivePeakPicker`.
Binwise `OnsetMagnitude` / `SpectralWhitening` сохраняют статические None/Regular
оси и координаты bins. Поэтому raw phase и обработанный magnitude проходят
строгое равенство частотной геометрии; преобразование значений её не меняет.
Динамические ExplicitFloat64 оси сохраняют прежний index-output контракт и
не используются общим FFT frontend.

`OnsetDecision` сохраняет strict minimum interval, компенсацию delay и
исходное startup-правило. Его выход2 — accepted onset flag, выход1 — локальный
sample после компенсации. Tempo использует собственный thresholded descriptor,
`ContextBeatSequence` и независимый silence threshold. Это два самостоятельных
решения, даже если выбран одинаковый descriptor. Полностью одинаковые
magnitude/descriptor/picker/silence stages имеют один producer и обычный fan-out.
Сравниваются фактические параметры каждой операции и её входы; разные пороги,
whitening, compression или методы сохраняют нужные отдельные состояния.
OldDefault нормализуется к HFC только для descriptor, не для recipe настроек.
Поля возвращаемого `Ports` могут ссылаться на один endpoint; private stage IDs
не задают независимость операций. OnsetDecision и ContextBeatSequence различны.

`context_seconds` задаёт длину context истории, округлённую вверх до кратного4;
default8с при60Гц —480 кадров. `history_seconds` отдельно задаёт видимые истории
onset/tempo. Контекст не ограничен512 строками компактного наблюдателя.
`preferred_bpm`, `context_variance_seconds`, `min_period_seconds` и
`tatums_per_beat` явны. Последние два временных параметра преобразуются через
фактическую частоту кадров. `Profile::grid_refresh_seconds` определяет refresh
context tracker (default12 кадров), независимо от window/4 лаговой геометрии.
Refresh больше window/4 отвергается при подготовке. Minimum period должен быть
не больше половины context window: иначе последующее doubling могло бы выйти
за его размер. Preferred period должен лежать в1…window кадров. Неподдерживаемая
геометрия отвергается при подготовке, до поступления PCM. Когда явный refresh короче
периода beat, scheduler публикует offsets только внутри следующего refresh
интервала, переносит время последнего фактически scheduled beat через пустые
интервалы и сохраняет исходное исключение повторов ближе0.6 периода. Это
адаптация source scheduler к короткому horizon; исходный default window/4 path
с refresh_frames=0 сохраняет прежнюю арифметику.

Context ports0…13: scheduled, silent, source tactus, period samples, BPM,
raw confidence, beat sample, tatum sample, tatum poll, ODF history, ACF,
comb response, phase response и offsets очередного schedule. Raw confidence
не обозначает вероятность. Scheduled beat/tatum — гипотеза tempo tracker;
подтверждённые onset находятся в отдельной ветви `OnsetDecision`.
Сохраняются исходные знаки delay beat/tatum и явный mutating tatum poll.
Адаптированные descriptor, picker, silence, decision и context stages явно
включают `preserve_source_extent=true`. Отсутствующий флаг сохраняет прежний
точечный stamp; выбор меняет только provenance/интервал, без изменения формул.

## BTrack

`Config::method` открывает все десять перенесённых ODF:

| Значение | Метод | Вход |
| --- | --- | --- |
| 0 | EnergyEnvelope | полный **неоконный** PCM |
| 1 | EnergyDifference | положительная разность энергии неоконного PCM |
| 2 / 3 | SpectralDifference / PositiveSpectralDifference | raw magnitude + phase |
| 4 | PhaseDeviation | raw magnitude + phase |
| 5 / 6 | ComplexDifference / PositiveComplexDifference | raw magnitude + phase |
| 7 | FrequencyContent | raw magnitude + phase |
| 8 / 9 | FrequencyDifference / PositiveFrequencyDifference | raw magnitude + phase |

После ODF видимые стадии — общий `NumberAccumulator`, `FrameStride(materialize)`,
`AdaptedBTrackHistoryResample`, `AdaptedBTrackCombObservation` и
`AdaptedBTrackBeatDecision`. Generic accumulator принимает каждый ODF кадр,
публикуя borrowed O(1) ring. FrameStride материализует полное окно только на
`Profile::grid_refresh_seconds`; границы0…capacity остаются bounded, resampler
считает только полное фактическое окно. Неполное окно даёт unavailable до готовности.

Onset ports0/1/2 — raw ODF, abs(ODF)+0.0001 для predictor и то же один раз
подготовленное значение для history. Порядок публикации сохраняет сначала шаг
predictor, затем обновление ODF grid; новый snapshot не меняет уже прошедший шаг.
История начинается нулями, без синтетического ритмического seed.

Decision port4 — полный cumulative-score snapshot на том же refresh cadence;
latest score port3 и predictor работают на каждом кадре. Между refresh port4
явно unavailable с текущим observation/session stamp, без записи всего буфера.
Отдельный низкоуровневый `AdaptedBTrackHistory` также публикует scalar каждый
кадр и полный diagnostic snapshot только на `refresh_frames` (0 означает0.2с).
Он не заменяет generic ring/FrameStride путь семейной схемы.

`context_seconds=6` даёт360 исходных ODF кадров при60Гц. Явный
`SRC_SINC_BEST_QUALITY` whole-window backend ресэмплирует360→512. Его отдельная
частота составляет `frame_rate*512/history_size` (85.333…Гц по умолчанию),
а длительность окна равна6с. Это математическая сетка ODF, не новые часы PCM.
ACF использует собственную комплексную FFT1024; это не PCM FFT. Balanced ACF,
comb128 и41-state tempo transition переиспользуют перенесённый core.
Предпочитаемый Rayleigh period и BPM→lag рассчитываются в ODF resampled clock;
период predictor и BPM рассчитываются в исходном frame clock.

`minimum_bpm`, `maximum_bpm`, `preferred_bpm`, `alpha`, `tightness` и длительность
контекста настраиваются. Grid содержит41 равномерный BPM state от minimum до
maximum; comb port3 публикует сами BPM значения. Допускается finite положительный
диапазон maximum≥2×minimum, preferred внутри диапазона. Оба округлённых лага
каждой BPM-гипотезы должны попадать в вычисляемый диапазон comb от 2 до 127.
Кратчайший округлённый период должен занимать хотя бы один исходный ODF кадр.
Неподдерживаемая геометрия отвергается при подготовке. Предиктор должен вмещать
двойной максимальный период в подготовленную историю. Из-за округления периода к целым исходным
ODF кадрам опубликованный BPM может немного отличаться от BPM state.

Onset и predictor работают каждый полный PCM кадр. Resampling/ACF/comb — раз
в `grid_refresh_seconds` (default0.2с). Decision использует только уже доступный
снимок comb того же epoch с timestamp≤timestamp текущего ODF; held вход1
не запускает дополнительный predictor кадр. При beat_due ненулевое наблюдение
обновляет transition. Доступный comb с нулевыми значениями сохраняет текущий
период и состояние tempo; predictor продолжает обработку текущего ODF.
Reset исключает ранее удержанный снимок по собственному ограниченному ключу
provenance и начинает новый observation origin. Старые session/снимки до этой
границы считаются недоступными, включая перемотку часов; они не управляют tempo.
Новый снимок из будущего в текущем сеансе явно отвергается.
Вход11 decision — опциональный held Float32 tempo в заданных bounds; вход12 —
held UInt8 fix flag0/1. Изменение tempo задаёт prior и schedule predictor;
fix удерживает prior transition, release снимает его. Это исходная семантика
фиксации prior, а не жёсткая замена всех наблюдений заданным BPM.

Первое явное tempo, в том числе равное preferred, задаёт predictor один раз;
повтор того же held-значения не перезапускает его таймеры.

Decision ports0…8: scheduled beat_due, BPM, period frames, latest cumulative
score, score history, next beat offset, next prediction offset,41 state weights,
context ready. Последний flag становится1 после полного фактического контекста
и хотя бы одного ненулевого ODF внутри текущего окна; полный тихий контекст
снова снимает flag. Он отличает no_result от доступной численной
диагностики startup/silence. Scheduled predictions не являются accepted onset.

## Время, границы и ресурсы

Доступность кадра/status и отсутствие детекции — разные состояния. До полного
N PCM окна family outputs отсутствуют; доступный silence даёт доступные нули
ODF, flag onset=0 и raw context confidence=0. Отсутствующий вход остаётся
unavailable; invalid finite/shape/config данные возвращают явную ошибку.
Tempo cores могут сохранять гипотезы и расписания на тишине; это не детекция.

FrameStamp наследует epoch/provenance/наблюдение общего frontend. В BTrack
адаптированные выходы сохраняют исходный sample extent полного PCM окна.
`t_observation` — начало этого окна. Local aubio event sample отсчитывается
от первого полного окна текущего непрерывного участка; для глобального
`t_event` нужно прибавить его фактический origin и поделить на Fs. BTrack
next offsets выражены в исходных ODF frames: origin текущего наблюдения плюс
offset×hop/Fs. Их будущая дата — расписание, не уже наблюдённый факт.

Начало окна и его sample_count задают минимальную обработанную границу аудио,
но не wall-clock время доставки. Реальное `t_available` фиксирует внешний
replay/consumer в момент callback, как определено общим frontend. Локальные
семейства не выдают timestamp нового кадра за точное время доставки события.
History/score оси задают возраст относительно текущей строки; sinc-ось задаёт
позиции выборки входного окна, включая правый краевой фильтр backend.

Gap/discontinuity, новый epoch и reset очищают подготовленное состояние;
незавершённые окна не склеиваются через границу. EOF не дополняет PCM нулями
и не подтверждает запланированные beats. Размер пакета не меняет численные
решения: tests сравнивают97 и4096, включая вход48000 и альтернативный профиль.
Буферы и backend выделяются на подготовке. Resource assessment включает объект,
ядра, историю, resampler и их storage bounds; hot path не расширяет контейнеры.

Компактный512×96 UInt8 observer подключается отдельно через
`rhythm_frontend::append_compact_observer`. Его Billboard, длина истории и
GUI частота не меняют признаки, решения или частоту этих семейств.

## Целевые проверки

Сборка: `cmake --build cmake-build-dev --target aubio_btrack_adaptation_tests`.
Запуск: `ctest --test-dir cmake-build-dev -R '^aubio_btrack_adaptation_.*_tests$' --output-on-failure`.
Пять зарегистрированных групп — modes, boundaries, profiles, tracking и
lifecycle — используют один executable. Они проверяют все9 recipes+alias и10
ODF modes, самостоятельные и совместные схемы, packet97/4096, ранние prefixes,
Fs48000→shared resampling, alternate80Hz и fractional36000/601Hz, clocks,
известный2Hz восьмитонный PCM, длительную тишину, gap/epoch/producer/reset/EOF,
held future evidence, tempo controls, bounded admission и отсутствие hot C++
allocations. Это проверки адаптации перенесённых cores, без запуска upstream.
