# Локальные C++ MIR references

`BARELIEF_MIR_NATIVE_REFERENCES=ON` подключает отдельную исследовательскую
композицию из локальных исходников. Она доступна и при headless
`BUILD_PORTABLE_SDK=ON`. Обычное приложение и устанавливаемый MIT SDK
не получают эти GPL/AGPL зависимости автоматически.

`mir_native_execution::make_classical_registry` собирает четыре source-family
каталога: aubio, Gist, LibXtract и Rubber Band, группы 1–6.
Вызывающий код передаёт Fourier provider для Gist и получает настоящий
`mir_native_runtime::Registry`. Каждый открытый `Session` создаёт отдельное
состояние исходного метода. Общий provider не объединяет входы, окна,
геометрию, часы или lifecycle разных методов.

`mir_reference_inspect --catalogue` печатает фактически зарегистрированные
методы и aliases с pin, source name, cold execution mode, native reset и наличием
отдельной prepared registration. Такая регистрация требует обычного допуска
конкретных настроек/портов/ресурсов через Graph API.
Это каталог, а не интерфейс исполнения входных файлов или сериализации
всех результатов. Наличие записи в общем metadata-каталоге девяти библиотек
не означает её регистрацию в этом исполняемом Registry.

Cold API может выделять память и хранить полную историю. Его настройки,
типы входов/выходов, native Fs/N/hop и EOF задаёт конкретный source method.
`mir_classical_graph::aubio_registrations` отдельно предоставляет подготовленные
операции для поддерживаемых aubio kinds; этот контракт не распространяется
на остальные cold методы. Публичные функции общих типов находятся в
`mir_native_runtime`; семейные реализации и исследовательская композиция
собираются отдельными targets.
