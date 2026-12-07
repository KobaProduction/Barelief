# Подключение Embedded SDK

[Архитектура embedded](../architecture/embedded-and-exchange.md) · [Сборка проекта](build-and-run.md)

PortableDSP поставляет общие C++20-данные и буферы, численные операции и
контракты протокола. BareliefCore поставляет схему, её исполнение и шлюз обмена.
Прошивка подключает системные часы, FreeRTOS, TCP/UART и NVS через адаптеры.

## Host package

Ограниченный preset `sdk` собирает ANSI FFT с ёмкостью 4096 без Qt, exceptions
и RTTI. Установка размещает пакет в `cmake-build-sdk/install`. Вариант
`sdk-pc` использует FFT до 16384, exceptions/RTTI и host-провайдеры ресэмплинга.
Порядок сборки и установки SDK и Core приведён в [руководстве по сборке](build-and-run.md#presets).

```cmake
find_package(PortableDSP CONFIG REQUIRED)
target_link_libraries(consumer PRIVATE
    PortableDSP::dsp_kernels PortableDSP::signal_contracts PortableDSP::bdsp_protocol)
```

`PORTABLE_DSP_MAX_FFT_SIZE` задаёт compiled capacity 512/1024/2048/4096/8192/16384.
Активное окно схемы задаётся отдельно. ANSI backend включён по умолчанию.
`DSP_KERNELS_BACKEND=ESP_DSP` использует предоставленный внешний target.
Пакет содержит CMake-профиль с компилятором, платформой и параметрами сборки,
установленный BDSP и инвентарь с SHA‑256. Core требует установленный SDK,
с которым был собран.
Обычный `find_package` проверяет target компилятора, архитектуру и эффективный
C++/CRT ABI потребителя после подключения заголовков стандартной библиотеки.
Для многоконфигурационного генератора оставьте в `CMAKE_CONFIGURATION_TYPES`
конфигурации с ABI установленного пакета.

```cmake
find_package(BareliefCore CONFIG REQUIRED)
target_link_libraries(consumer PRIVATE BareliefCore::Core)
```

Установленные ESP-IDF source components SDK лежат в
`share/PortableDSP/embedded`. Исходники Core, адаптеров и stock firmware
устанавливаются в `share/BareliefCore/embedded`. Профиль, сессия и
синтетический поток из `core/embedded_support` входят в ESP-архив
`libbarelief_core.a`. Каждый набор использует
те же списки общих единиц компиляции, что и host-профиль. C++-архивы для ПК
и ESP32 собираются разными toolchains.

### Опциональные host-компоненты нативного анализа

`PORTABLE_SDK_MIR_REFERENCES=ON` добавляет численные библиотеки и провайдеры
MIR (Aubio, Gist, LibXtract, RubberBand, Essentia, Librosa, Libfmp, Silvet,
NNLS Chroma). Лицензии поставляются в `share/PortableDSP/licenses/MIRReferences`.
Core с `BARELIEF_MIR_NATIVE_REFERENCES=ON` добавляет отдельный компонент
`MIRBindings`, которому нужен тот же SDK с `MIRReferences`.
Essentia появляется в реестре Core при отдельном
`BARELIEF_MIR_ESSENTIA_REFERENCES=ON`. Наличие численной библиотеки Essentia
в SDK не включает её в реестре. Для проверки установленных вариантов используйте
`BARELIEF_CORE_CONSUMER_EXPECT_ESSENTIA` вместе с `BARELIEF_CORE_MIR_CONSUMER`.

```cmake
find_package(PortableDSP CONFIG REQUIRED COMPONENTS MIRReferences)
target_link_libraries(numeric_consumer PRIVATE PortableDSP::mir_libfmp_ports)

find_package(BareliefCore CONFIG REQUIRED COMPONENTS MIRBindings)
target_link_libraries(graph_consumer PRIVATE BareliefCore::mir_reference_native_registry)
```

Внешние примеры установленных потребителей находятся в
`tests/platform/sdk_consumer`. Для численного примера выберите
`PORTABLE_SDK_CONSUMER_MIR_REFERENCES=ON`, для типизированного Core Registry
выберите `BARELIEF_CORE_MIR_CONSUMER=ON`.
[Контракты нативного анализа](mir-reference-capabilities.md).

## ESP-IDF source components

Stock-пример — [examples/esp32_streamer](../../examples/esp32_streamer/CMakeLists.txt).
Собственная прошивка регистрирует в `EXTRA_COMPONENT_DIRS`:

```text
adapters/esp_idf/bdsp
adapters/esp_idf/portable_sdk
adapters/esp_idf/barelief_core
adapters/esp_idf/stream_adapter
adapters/esp_idf/persistence
```

Для запуска установленного stock-примера передайте путь к
`share/PortableDSP/embedded` как `PORTABLE_DSP_SOURCE_ROOT`.
BDSP предоставляется через `BDSP_SOURCE_DIR`; root FetchContent закрепляет
revision `2c68056dfaeffba2f34fc64eee9bc9e331e83c7c`. Пример по умолчанию ожидает
компонент `esp-dsp`. `PORTABLE_SDK_ESP_DSP=OFF` выбирает bundled ANSI backend.
Используйте уже настроенное совместимое ESP-IDF окружение:

```powershell
idf.py -C examples/esp32_streamer -DBDSP_SOURCE_DIR=C:/path/to/pinned/BDSP set-target esp32
idf.py -C examples/esp32_streamer -DBDSP_SOURCE_DIR=C:/path/to/pinned/BDSP menuconfig
idf.py -C examples/esp32_streamer -DBDSP_SOURCE_DIR=C:/path/to/pinned/BDSP build
```

`CONFIG_PORTABLE_SDK_MAX_FFT_SIZE` или CMake `PORTABLE_SDK_MAX_FFT_SIZE` ограничивает
FFT capacity; `CONFIG_DSP_MAX_FFT_SIZE` ESP-DSP должен её покрывать. Общие backend
tables нельзя переинициализировать или освобождать, пока существуют prepared plans.

`CONFIG_STREAMER_READY_WORKER=y` подключает один FreeRTOS worker к общей
очереди подготовленной схемы. При выключенной опции (по умолчанию) владелец
исполняет ту же схему синхронно. При переносе конфигурации замените прежний
`CONFIG_STREAMER_READY_TASK_NODE` с неотрицательным значением на булеву опцию.
ID отдельного узла больше не задаётся. Prepare по-прежнему может отклонить
несовместимый compute binding или схему, которая превышает бюджет.
Prepare замены учитывает одновременно рабочий контекст и его владеющий снимок.
Если снимок превышает лимит памяти или число сохраняемых контекстов, Prepare
возвращает `exhausted` и оставляет действующую схему. Пока есть принятая
работа, отказ в получении снимка возвращает `would_block`.
Пакет внешнего PCM при переполнении ready-режима отклоняется целиком,
увеличивает счётчики потерь и оставляет разрыв для следующего принятого пакета.
Во время смены схемы захват не извлекает пакеты из внешней очереди. Владелец
этой очереди сообщает о собственных потерях меткой разрыва следующего пакета.
Синтетический источник использует обычный допуск. Его тактовый интервал
продвигается, а отказ виден в диагностике обработки.

## Профиль выделения C++ памяти ESP-IDF

Нативная композиция применяет `-faligned-new=4` ко всем собираемым C++ единицам,
включая компоненты IDF и NVS. Это согласует обычный `new` с четырёхбайтовой
гарантией allocator ESP32: типы с большим выравниванием используют парные
aligned new/delete. Выравнивание и layout самих типов сохраняются.
Host и fake-IDF продолжают использовать профиль своего компилятора.

Модуль `adapters/esp_idf/cxx_allocation_profile.cmake` задаёт профиль через
`CXX_COMPILE_OPTIONS`; принудительно подключённый заголовок проверяет реальное
значение `__STDCPP_DEFAULT_NEW_ALIGNMENT__`. Исходные компоненты SDK устанавливают
тот же профиль для своей композиции. Это не меняет уже собранные внешние
C++ библиотеки и не является гарантией выравнивания всех их внутренних владельцев.

Нативный `build-profile.txt` содержит `cxx_default_new_alignment=4`.
Потребитель установленных архивов подключает установленный модуль
`share/PortableDSP/esp32/cxx_allocation_profile.cmake` и вызывает
`barelief_esp_idf_require_allocation_profile(prefix)` до `project()`, после
подключения CMake ESP-IDF. Штатный installed-link пример делает это сам.
Отсутствующий или другой профиль отвергается; смешивать выбор перегрузок
выделения и освобождения памяти между владельцами C++ контейнеров нельзя.
Прямая линковка `.a` в обход этого consumer-контракта не проверяет профиль автоматически.

Нативная C++-композиция ESP использует
[опцию GCC -faligned-new=4](https://gcc.gnu.org/onlinedocs/gcc-15.1.0/gcc/C_002b_002b-Dialect-Options.html): обычный `new`
имеет гарантию 4 байта, а для типов с большим требованием компилятор выбирает
парные aligned `new`/`delete`. Общий helper и обязательный compiler guard
применяют этот профиль ко всем C++-единицам SDK, Core, BDSP, прошивки и ESP-IDF.
Нативная установка записывает `cxx_default_new_alignment=4`; импорт прошивки
проверяет эту запись и применяет тот же профиль к потребителю. Архивы и их
C++-потребители собираются совместно с одной гарантией выделения памяти.

## Library-only cross-build

Композиция [adapters/esp_idf/library](../../adapters/esp_idf/library/CMakeLists.txt)
использует native CMake v2 API ESP-IDF 6.1. Она собирает ESP32 SDK/BDSP archives и
переносимый Core и опциональные platform adapters. Для отдельной проверки
линковки установленных архивов передайте `--link-smoke` скрипту
`scripts/build-esp32-sdk.py`. Скрипт линкует ELF в `installed-link`, а затем
собирает штатный entrypoint из установленного пакета для TCP и UART с NVS
в `installed-stock-tcp` и `installed-stock-uart`. Проверка заканчивается на
цели ELF. Создание BIN и проверка размера разделов выполняются при сборке
прошивки с конфигурацией конкретной платы.
ESP-IDF задаётся через `ESP_IDF_SOURCE_DIR` или `IDF_PATH`; compiler — через
активное окружение или `ESP32_TOOLCHAIN_DIR`. Композиция закрепляет ESP-DSP 1.8.2
revision `a53a0756833c045311ea1d79a2badf495cdfde4c`.

### Поиск существующего PlatformIO toolchain

В Windows корень пользователя получайте через `$env:USERPROFILE`; проверяйте
его `.platformio/tools` наряду с `.platformio/packages`. В частности,
компиляторы могут находиться в:

```text
.platformio/tools/toolchain-xtensa-esp-elf/bin
.platformio/tools/xtensa-esp-elf/<version>/xtensa-esp-elf/bin
```

`xtensa-esp32-elf-g++` предназначен для ESP32, `xtensa-esp32s3-elf-g++` — для S3;
современный общий `xtensa-esp-elf` toolchain предоставляет target-specific wrappers.
`xtensa-lx106-elf` предназначен для ESP8266 и не заменяет ESP32 compiler.
Проверяйте версию самого executable: имя package и активная версия могут отличаться.
Выбирайте версию, которую требует конкретный ESP-IDF, а не просто первый найденный
каталог. Library-only composition сейчас выбирает `esp32`; S3 задаётся отдельно
в firmware composition.

Перед новым setup прочитайте существующие локальные CMake caches: там могут быть
готовые `ESP32_TOOLCHAIN_DIR`, `ESP32_SDK_IDF_PATH`, `ESP32_SDK_PYTHON` и
`ESP32_IDF_TOOLS_PATH`. Сохранившийся IDF Python environment и constraint cache
можно использовать повторно; старые build-каталоги при этом не удаляются.
Эти параметры доступны root target `esp32_sdk` и задаются локально через
`cmake --preset release -D...`, окружение или `CMakeUserPresets.json`.
В общий preset абсолютные пути машины не добавляются.

```powershell
cmake -S adapters/esp_idf/library -B cmake-build-release/esp32-sdk -G Ninja
cmake --build cmake-build-release/esp32-sdk --target esp32_sdk
cmake --install cmake-build-release/esp32-sdk --prefix cmake-build-release/esp32-sdk/prefix
```

Из настроенного desktop build доступен target `esp32_sdk`:

```powershell
cmake --build --preset release --target esp32_sdk
```

Опции композиции: `PORTABLE_SDK_MAX_FFT_SIZE`, `PORTABLE_SDK_ESP_DSP`,
`PORTABLE_SDK_TRANSPORTS`, `PORTABLE_SDK_PERSISTENCE` и
`PORTABLE_SDK_EXAMPLE_ENTRYPOINT`. Последняя по умолчанию OFF; ON добавляет stock
entrypoint objects и требует transports/persistence, но не исполняет `app_main`.
Source component допускает FFT capacity512…16384 (степени двойки), default4096.
Внешний `CONFIG_DSP_MAX_FFT_SIZE` должен покрывать capacity. Большая capacity
не означает, что произвольный план поместится во внутреннюю RAM: проверяйте
workspace, caller buffers, общие таблицы и contiguous heap. PSRAM автоматически
не подключается. Extended FFT/GMF stand использует минимальные таблицы одного
маршрута; работающая многоплановая композиция сохраняет общие таблицы до teardown.
Install кладёт archives в `lib/esp32`, headers в `include`, сведения о конфигурации
в `share/PortableDSP/esp32`. Финальная прошивка должна иметь совместимые ABI,
IDF configuration, framework libraries и linker scripts.

При включении source components в собственную ESP-IDF firmware после
`include($ENV{IDF_PATH}/tools/cmake/project.cmake)` и до `project(...)` передайте
`idf_build_set_property(PORTABLE_SDK_ESP_DSP ${PORTABLE_SDK_ESP_DSP})`.
Это сообщает early dependency discovery, требуется ли внешний `esp-dsp`;
обычные CMake variables в раннем script-pass недоступны. Примеры streamer и
FFT benchmark выполняют этот шаг в composition root.

## Контракты собственной прошивки

Один `GraphExecutor`, `GraphLifecycle` и `ProcessingControlService` обслуживают
активную схему. `SyntheticPipeline::prepare_source` и `tick_source` дают только
source кадры; host передаёт их в `GraphExecutor::process_numeric_ports`.
Не запускайте рядом второй helper `prepare`/`tick`, который владеет собственным
prepared graph. Точные версии CONTROL4/DATA6 описаны в [протоколе](protocol.md).

Спектральная helper-схема содержит десять узлов: преобразование `RealFourier`
отделено от `AmplitudePhase`, коэффициенты окна подключены явно. Общий device
CONTROL envelope допускает десять узлов; остальные wire/arena пределы сохранены.
Внутреннее владеющее описание схемы, включая вычисленные массивы параметров,
ограничено `processing_budget(profile)` и учитывается в общем peak admission.
Этот бюджет отделён от размера CONTROL-сообщения и метаданных отдельного кадра.

Переносимая схема с `RhythmAnalyzer` может объявить двенадцать скалярных
выходов `0–11`. При создании узла через SDK задайте
`domain::NodeFactorySettings::rhythm_diagnostic_outputs = false`.
Подготовленный исполнитель сохраняет эти идентификаторы и выделяет память
по объявленным выходам. Порты `12–19` остаются в полной форме, которую по
умолчанию создаёт редактор. `corrected-paced` Replay использует полную форму.
Встроенный профиль допускает только скалярную форму при включённом музыкальном
анализе. Штатный пример оставляет музыкальный анализ выключенным и допускает
четыре порта на узел. Записи событий атак остаются внутри анализатора, а их
публичные таблицы доступны в полной форме на портах `14–15`.

[host_hooks.h](../../examples/esp32_streamer/main/host_hooks.h) задаёт точки расширения:

| Hook | Обязанность host |
| --- | --- |
| `streamer_host_setup` | Инициализация WiFi/I2S/Bluetooth и другой периферии |
| `streamer_host_memory_budget` | Доступный этой композиции бюджет после остальных владельцев |
| `streamer_host_acquire_socket` / `release_socket` | Неблокирующее получение соединения и закрытие host-owned descriptor |
| `streamer_host_read_pcm` | При `STREAMER_EXTERNAL_PCM` — Native planar PCM с настроенными Fs и block size; borrowed память жива до возврата processing |
| `streamer_host_report_processing`, `report_processing_errors`, `report_node_stats` | Приём измерений и bounded snapshot диагностики |
| `streamer_host_persistence` / `restore_processing` | Опциональное host-owned хранение вместо stock NVS |

ISR/capture callback заполняет ограниченную очередь и уведомляет task. DSP,
allocation и transport не выполняются в ISR. Нет готового универсального
I2S/Bluetooth driver: hook — граница интеграции устройства.

Stock entrypoint требует `CONFIG_ESP_MAIN_TASK_STACK_SIZE >= 16384` байт;
`examples/esp32_streamer/sdkconfig.defaults` задаёт этот размер и включает
watchpoint границы стека. Меньший явно заданный размер отклоняется при компиляции.
Главная задача строит и проверяет схему до запуска acquisition/transport tasks;
их отдельные стеки не заменяют стек bootstrap. ESP-IDF уже выделил main stack
к моменту измерения свободного heap, поэтому Profile не вычитает его повторно.
Собственная композиция и изменённые графы требуют проверки high-water на своей плате.

Stock Kconfig: UART1 TX17/RX16, 2 Mbaud 8N1; mono 8 кГц, 256 отсчётов, восемь
тестовых тонов; analysis default 120 Гц. Spectral mode добавляет FFT/Mel8,
History выключена. Memory ceiling — 320 KiB, CONTROL wire/arena — 8/16 KiB;
реальный доступный бюджет может быть меньше. Значения меняются через menuconfig.
Admission проверяет память и полную стоимость публикации до Prepare и binding.
Acquisition task получает 32 KiB стека, CONTROL task — 16 KiB; профиль учитывает
полные выделенные размеры. Runtime допускает до 16 параметров узла.
Это консервативные бюджеты admission, а не измерение stack high-water
на плате.

Для ESP32-D0WD-V3 с onboard CH340 проверен именованный fragment
`examples/esp32_streamer/sdkconfig.esp32-ch340.defaults`: UART1 TX1/RX3,
1 500 000 baud, RX FIFO threshold64, RAW 8 кГц/256, CONTROL4/8 KiB,
main stack16 KiB, flash4 MiB и large single-app partition. При свежей конфигурации передайте `SDKCONFIG_DEFAULTS`
как список `sdkconfig.defaults;sdkconfig.esp32-ch340.defaults` из каталога
stock example (или соответствующие абсолютные пути), с отдельным `SDKCONFIG`.
Fragment поставляется и рядом с установленными stock-исходниками. Существующий
sdkconfig не перезаписывается: выбранные значения следует проверить явно.
Host должен выбрать те же 1 500 000 baud 8N1. На этой плате generic2M profile
не прошёл строгую wire-проверку; именованный профиль прошёл DATA/Apply/Persist
и восстановление обеих схем после reset. RAW при921600 корректно отвергается
admission и используется только как отрицательная проверка.

## Проверка интеграции

`scripts/verify-portable-sdk.ps1` использует preset `sdk`, выполняет его сборку
и CTest, устанавливает SDK и ограниченный Core. Host-тесты линкуются с
установленным `BareliefCore::embedded_support`. Отдельный сценарий компилирует
установленные компоненты ESP-IDF со stub API. Компиляторы
и Ninja для этих подпроектов берутся из cache основного SDK. Окружение и
локальные presets задают toolchain; параметры `CxxCompiler`, `CCompiler`
и `BdspSourceDirectory` допускают явный выбор без machine paths в репозитории.
Скрипт запускается только на этапе согласованных интеграционных проверок.

Host-тесты `embedded_numeric_persistence_tests`, `embedded_numeric_session_tests`
и `embedded_nvs_adapter_tests` проверяют программные границы. Последний
компилирует исходник NVS-адаптера со stub API и линкует установленный Core.
Harness `tests/platform/embedded_sdk_component` компилирует stock components
с fake-IDF и принимает `SDK_ROOT` и `CORE_ROOT` для установленных исходников.
Их результаты не заменяют
Xtensa compilation, firmware link и запуск на плате. Фактические heap/stack,
timing, UART/WiFi throughput и устойчивость NVS к отключению питания измеряются
на выбранной аппаратной конфигурации.

На 64-битном fake-IDF профиле с бюджетом 1 MiB, TCP 200 000 байт/с и
лимитами CONTROL 8 KiB (wire) и 16 KiB (arena) сценарий FFT 2048 запускает
штатную схему и проверяет отказ `exhausted` при подготовке снимка для её
замены с сохранением действующей схемы. Сценарий FFT 4096 проверяет
отказ `exhausted` до запуска runtime и открытия NVS. Отдельный
host-сценарий с бюджетом 4 MiB измеряет ту же схему FFT 4096 и проверяет,
что начальная подготовка вместе с четырьмя обязательными DTO превышает
остаток исходного бюджета 1 MiB.
На 64-битном host профиль FFT 2048 с бюджетом 320 KiB проверяется как точный
отказ `exhausted`: без записи NVS, привязки потока или запуска обработки,
с освобождением ресурсов чтения. Эти размеры host ABI не определяют доступную
ёмкость ESP32; отдельный ранний отказ при 64 KiB также не открывает NVS.
