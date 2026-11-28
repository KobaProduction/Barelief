# Контракт вычислительных возможностей

[Карта архитектуры](../architecture/README.md) · [API исполнения](runtime-api.md)

Core объявляет возможности выполнения через
[`ExecutionCapability`](../../libs/dataflow_runtime/include/dataflow_runtime/execution_capability.h).
Встроенные `ProcessingOperation` имеют общий inventory. Расширение задаёт
`NumericOperationPolicy::execution` в своей фабрике; runtime не выводит
thread safety из имени узла или идентификатора backend.

| Поле | Гарантия |
| --- | --- |
| `work` | Pure, OrderedStream, IndependentWindow, Source, Join или Sink; состояние и причинный порядок сохраняются при любом бюджете |
| `read_side` | QuiescentExclusive требует acknowledgement writer до чтения состояния; Staged требует отдельной неизменяемой committed версии |
| `workspace` | ExclusiveNode разрешает единственного владельца подготовленного scratch; PerInvocation требует отдельного хранилища на вызов |
| `affinity` | AnyWorker разрешает передачу отдельного подготовленного экземпляра; FixedLane требует специального адаптера; Unknown не допускается в bounded worker profile |
| `backend_participants` | Число одновременно считающих участников, включая вызывающий worker; 0 означает неизвестную политику |
| `max_emissions`, `max_pending_inputs` | Предел публикаций и входных удержаний; 0 требует отдельного вывода из graph/profile при Prepare и не означает бесконечную ёмкость |
| `independent_invocations` | Разрешение одновременно запускать несколько вызовов одного узла с раздельными workspace; Pure само по себе этого не разрешает |

Текущий общий worker profile допускает один вычислительный участник на задачу.
Внутренние pools с несколькими участниками отклоняются до появления общего
протокола permits. Синхронный Tempogram row executor не подключается как
дополнительный pool к занятому worker. Операция со strand остаётся вычислением
worker с одним владельцем состояния; это не разрешение считать на dispatcher.

Для pure `FilterMatrixProjection` и parameter-only `SameConvolution` binding
объявляет `PerInvocation` и `independent_invocations=true`: `CommonKernel::clone`
копирует все mutable vectors, включая staging `MelFilterBank`, input/output и
коэффициенты convolution. Descriptor остаётся неизменяемым. Core выделяет две
раздельные working State/scratch/output области при Prepare и учитывает обе
в peak budget. Finished второго вызова удерживается до локального frontier
первого; committed state переключается владельцем без клонирования на кадре.
Held-kernel convolution остаётся Join с одним strand. Другие common/sequence
bindings, в том числе Tempogram snapshot/overlap caches, сохраняют
`ExclusiveNode,false`, пока отдельный binding audit не разрешит иной контракт.

`ReadyTaskIdentity.workspace` задаёт identity фактически подготовленного
workspace. Две разрешённые PerInvocation задачи одного node могут перекрываться
на разных workspace; один exclusive workspace не может иметь двух writers.
Trace validation учитывает capability, workspace и общий compute permit bound.
Physical pool/thread/workspace identities относятся к execution evidence и
исключены из сравнения semantic payload/lineage между serial и worker режимами.

Независимые `FourierBackendFactory` и `ResamplerBackendFactory` в SDK публикуют
`execution_participants()` и `execution_any_worker()`. Default неизвестен.
Поставленные PocketFFT/FFTPACK, KISS, PFFFT, FFTSG/Ooura, Speex, Sinc, оконный
SoXR и Silvet polyphase объявляют один участник и отдельное состояние экземпляра.
Декларация не разрешает совместное изменение одного plan/scratch и не заменяет
проверку реального выбранного provider при подготовке Core.

Подготовленная схема удерживает outputs и workspace до последнего читателя и
acknowledgement. Отмена и timeout не дают права освободить ещё используемые
буферы. Диагностический `serial_reason` — строковый литерал с временем жизни
процесса. SDK не получает graph tickets, Qt, системные потоки или scheduler.
