# Диаграмма классов I7565CPM_lite

Mermaid-версия схемы `class_diagram.drawio` (ветка `design/domain`, после этапов
7–13). Все классы — в namespace `cpm`; здесь префикс опущен.

Как читать:

| Обозначение | Смысл |
|---|---|
| `..|>` | реализация интерфейса, наследование |
| `o--` | агрегация: ссылка, не владеет |
| `*--` | композиция: владеет |
| `..>` | зависимость: использует / создаёт |
| `<<interface>>` | чисто виртуальный класс |
| `<<abstract>>` | шаблонный метод, наследник задаёт шаги |
| «= 0» | чисто виртуальный |

Копирование классов удалено (`= delete`). Без исключений и динамической памяти.

## 1. Базовые типы и утилиты

`Buffer.hpp`, `ByteOrder.hpp`, `Config.hpp`.

```mermaid
classDiagram
    direction LR

    class FixedArray~T,N~ {
        <<utility>>
        -items: std::array~T,N~
        -count: std::size_t
        +kCapacity: constexpr size_t
        +size() / empty() / full() / clear()
        +push_back(const T&): void
        +operator[](i): T&
        +data(): T*
    }

    class BasicView~T~ {
        <<utility>>
        -items: const T*
        -count: std::size_t
        +size() / empty()
        +operator[](i): const T&
        +data(): const T*
        +slice(from, n): BasicView~T~
        +find(v): size_t
    }

    class Псевдонимы["Псевдонимы (Buffer.hpp)"] {
        <<utility>>
        using DataView = BasicView~uint8_t~
        using TextView = BasicView~char~
        using Bytes = FixedArray~uint8_t, kFrameBytes~
        viewOfCString()
        assignView()
    }

    class ByteOrder {
        <<utility>>
        putLe16(Bytes&, uint16_t)
        putLe32(Bytes&, uint32_t)
        getLe16(DataView, off): uint16_t
        getLe32(DataView, off): uint32_t
    }

    class Config["Config.hpp (константы)"] {
        <<utility>>
        kFramePayloadMax = 255
        kPoolSize = 16
        kSdoDataMax = 16 KiB
        kSdoBufferCount = 2
        kMaxPdoEntries = 61
        kEdsTextMax = 256 KiB
        … (лимиты протокола)
    }

```

## 2. Абстракции платформы

`ISerialPort.hpp`, `IClock.hpp`, `ITracer.hpp`, `ComPort*.hpp`, `SteadyClock.hpp`, `Error.hpp`.

```mermaid
classDiagram
    direction LR

    class ISerialPort {
        <<interface>>
        +open(name, baud): Error «= 0»
        +close(): void «= 0»
        +isOpen(): bool «= 0»
        +write(DataView): bool «= 0»
        +read(dst, cap): size_t «= 0»
    }

    class ComPort {
        -native: ComPortNative
        -closeHandle(): void
        +open(name, baud): Error
        +close(): void
        +isOpen(): bool
        +write(DataView): bool
        +read(dst, cap): size_t
    }

    class ComPortNative {
        <<struct>>
        +handle: HANDLE (Windows)
        +fd: int (POSIX)
    }

    class IClock {
        <<interface>>
        +nowMs(): uint32_t «= 0»
        +sleepFor(ms): void «= 0»
    }

    class SteadyClock {
        +nowMs(): uint32_t
        +sleepFor(ms): void
    }

    class ITracer {
        <<interface>>
        +onFrame(outgoing: bool, bytes: DataView): void «= 0»
    }

    class Error {
        <<enum>>
        None, Timeout, SendFailed, PortClosed
        OpenFailed, Cancelled, PoolExhausted
        Busy, HandshakeFailed, NotStarted
        InvalidArgument, Aborted, NoData
        BadReply, LimitExceeded
        +toString(Error): const char*
    }

    ComPort ..|> ISerialPort
    ComPort *-- ComPortNative : native
    SteadyClock ..|> IClock
```

## 3. Кодирование протокола I-7565-CPM

`Types.hpp`, `Frame.hpp`, `FrameReader.hpp`, `Decode.hpp`, `Event.hpp`, `Eds.hpp`.

```mermaid
classDiagram
    direction LR

    class Types["Types.hpp (enum / struct)"] {
        <<utility>>
        enum Cmd: InitMaster 0x02 … MasterSendBootup 0x49
        enum ReplyForm: Plain, Sdo, SegmentedSdo, NoDataFlag
        enum EvtMask: RxPdo, RemotePdo, WriteSdo, ReadSdo, NmtError, Emcy, BootUp
        enum IdKind: None, Node, Cob
        enum BaudRate, NmtCommand, NmtState, PdoDirection
        struct NodeId(value), CobId(value)
        struct ObjectIndex(index, sub)
        struct PdoMapping(cobId, direction, number, …)
        isCobClass(cls), hasCancelFrame(cls): bool
        replyForm(cls): ReplyForm
    }

    class Frame {
        <<utility>>
        +kMark = 0x3A (':')
        +kLengthOffset = 1
        +kPayloadOffset = 2
        +payload(out: Bytes&, data): bool
        +command(out, cls, idKind, id, params): bool
        +cancel(out, cls, idKind, id): void
        +tagOnly(out, tag): void
    }

    class FrameReader {
        -handler: FrameHandler
        -ctx: void*
        -acc: array~uint8_t, kFrameBytes~
        -accLen: size_t
        +FrameReader(handler, ctx)
        +feed(data: DataView): void
        +reset(): void
        -emitFrame(): void
    }

    class Decode["decode() (свободные функции)"] {
        <<utility>>
        using NodeList = FixedArray~NodeId, kMaxNodeIds~
        using PdoIdList = FixedArray~CobId, kMaxPdoIds~
        +decode(d, id, ok, out: uint8_t&): bool
        +decode(…, out: uint16_t& / CobId&): bool
        +decode(…, out: NmtState& / EmcyEvent&): bool
        +decode(…, out: NodeList& / PdoIdList&): bool
        +decode(…, out: Bytes& / SdoData&): bool
        +decode(…, out: PdoMapping& / PdoRead&): bool
    }

    class Event["Event.hpp"] {
        <<utility>>
        enum EventKind: BootUp, Emcy, NmtError,
          SdoRead, SdoWrite, RemotePdo, RxPdo
        struct EmcyEvent ( node, data[8] )
        struct Event ( kind, node, cobId, index, sub, mode, data: Bytes )
        using EventSink = void(*)(const Event&, void*)
        hasEvt(mask, bits): bool
    }

    class EdsFile {
        -text: array~char, kEdsTextMax~
        -textLen: size_t
        -owner: NodeId
        -parsed: bool
        +parse(text, len, node, out): bool «static»
        +load(path, node, out): bool «static»
        +valid(): bool
        +node(): NodeId
        +value(section, key, out): bool
        +number(section, key, out): bool
    }

    Frame ..> Types
    FrameReader ..> Event : handler
    Decode ..> Types
    Event ..> Types
    Event ..> Bytes
    EdsFile ..> Types
```

## 4. Транспорт

`Link.hpp`: пул запросов, таймауты, keep-alive, события, наблюдатель запросов,
трассировка.

```mermaid
classDiagram
    direction LR

    class LinkOptions {
        <<struct>>
        +cancelAfterSend = true
        +cancelOnProcessing = true
        +keepAlive = true
        +keepAlivePeriod(5)
        +timeout(1000)
    }

    class Link {
        -port: ISerialPort&
        -clock: IClock&
        -options: LinkOptions
        -timeoutMs / keepAlivePeriodMs: int32
        -slots: array~RequestSlot, kPoolSize~
        -pool: array~Request, kPoolSize~
        -pendingRequests: size_t
        -sdoBuffers[kSdoBufferCount], sdoBusy[]
        -reader: FrameReader
        -eventSink: EventSink, eventCtx: void*
        -observer: RequestObserver, observerCtx: void*
        -tracer: ITracer*
        -lastKeepAliveMs, keepAliveOn, polling
        +kNoSlot, kMatchFrameId «static»
        +Link(port, clock, options = ())
        +send(cmd, idKind, id, params, matchId): Request
        +reject(error, cmd): Request
        +writeRaw(frame): bool
        +poll(): size_t
        +nextDueIn(): milliseconds
        +setEventSink(sink, ctx): void
        +setRequestObserver(observer, ctx): void
        +setTracer(tracer: ITracer*): void
        +setKeepAliveEnabled(b) / keepAliveEnabled()
        +pendingCount(): size_t
        +abortAll(error): void
        +begin(): Request*
        +complete(r, error, status): void
        +handshake(): Error
        +buildCancelFrame(…): bool «static»
        -onFrame(payload): void
        -handleReply(payload, base): void
        -onSegmentedSdo(r, payload): void
        -specialize(r, form, body): Error
        -handleEvent(payload) / emitEvent(e)
        -checkTimeouts(): void
        -finish(r, status, error): void
        -writePort(frame) / traceIncoming(bytes)
        -portReads(): size_t
        -acquireSdoBuffer() / releaseSdoBuffer(r)
    }

    class Request["Link::Request (using cpm::Request)"] {
        -link: Link*
        -slot: RequestSlot*
        -detachedError: Error
        -detachedCmd: Cmd
        +state(): RequestState
        +ready(): bool
        +ok(): bool
        +error(): Error
        +status(): uint8_t
        +cmd(): Cmd
        +data(): DataView
        +get~T~(out): bool
        +cancel(): void
        +release(): void
    }

    class RequestSlot["Link::RequestSlot"] {
        <<struct>>
        +state: RequestState
        +error: Error
        +status: uint8_t
        +cmd: Cmd, id: uint16_t, idKind: IdKind
        +sentAtMs: uint32_t
        +data: Bytes
        +total: uint32_t
        +sdoSlot: size_t
        +manual: bool
    }

    class RequestState["Link::RequestState"] {
        <<enum>>
        Free
        Pending
        Completed
        Failed
        Cancelled
        TimedOut
        +outcomeOf(error): RequestState «static»
    }

    Link o-- ISerialPort : port
    Link o-- IClock : clock
    LinkOptions ..> Link : options
    Link *-- "1" FrameReader : reader
    Link *-- "0..*" RequestSlot : slots
    Link *-- "0..*" Request : pool
    Request --> "0..1" RequestSlot : slot
    RequestSlot --> RequestState : state
    Link ..> Frame : строит кадры
    Link ..> Decode : specialize()
    Request ..> Decode : get()
    Link ..> Event : emitEvent()
    Link ..> Error : Error в finish()
    Link ..> ITracer : tracer 0..1
```

## 5. Высокоуровневый API CANopen

`Master.hpp`, `Node.hpp`, `Pdo.hpp`, `SdoObject.hpp`, `Sequence.hpp`,
`EdsSequence.hpp`.

```mermaid
classDiagram
    direction LR

    class Master {
        -channel: Link&
        -isStarted: bool
        -selfId: NodeId
        -lastError: Error
        -startRequest: Request
        -nodes: array~NodeStatus, 128~
        -userEventSink: EventSink, userEventCtx: void*
        -edsSequence: EdsSequence
        +Master(link: Link&)
        +start(self, baud): Request
        +shutdown(): void
        +started(): bool, nodeId(): NodeId
        +error(): Error
        +node(id): Node — фабрика
        +pdo(cobId): Pdo — фабрика
        +addNode(id, delay, timeout): Request
        +removeNode(id) / removeAndResetNode(id)
        +scan(): Request, nodeList(): Request
        +configureFromEds(id, eds, delay, timeout): Request
        +firmwareVersion() / masterMode() / canStatus()
        +setListenOnly(enable): Request
        +sendSync(cobId, period, times): Request
        +setPdoRemotePolling(cobIds, period)
        +readPdos(io: PdoRead&): Request
        +setEventSink(sink, ctx): void
        +nodeStatus(id): NodeStatus
        +poll(): size_t, pollDueIn(): milliseconds
        +send(cmd, kind, id, params, matchId)
        +reject(error, cmd): Request
        +sendUnconfirmed(cmd, cobId, params): bool
        +installPdoFrame(node, m: PdoMapping&)
        -onEvent(e) / onRequestDone(r): void
    }

    class NodeStatus {
        <<struct>>
        +known: bool
        +alive: bool
        +nmt: NmtState
        +emcySeen: bool
        +emcy: EmcyEvent
        +bootCount: uint32
    }

    class Node {
        -master: Master&
        -self: NodeId
        +Node(master, id)
        +id(): NodeId
        +status(): NodeStatus
        +alive(): bool
        +nmt(command): Request
        +nmtState(): Request
        +startHeartbeat(prod, cons)
        +startGuarding(time, lifeTime)
        +sdo(index, sub): SdoObject — фабрика
        +setResponseTiming(delay, timeout)
        +syncId() / setSyncId(cob) / listSyncId(cob)
        +emcyId() / setEmcyId(cob) / listEmcyId(cob)
        +lastEmcy(): Request
        +pdoIds(direction): Request
        +installPdo(mapping) / removePdo(cob, entry)
        +definePdoEntry(cob, dir, entry, value)
    }

    class SdoObject {
        -master: Master&
        -nodeId: NodeId
        -obj: ObjectIndex
        +SdoObject(master, node, index)
        +index(): ObjectIndex
        +node(): NodeId
        +read(): Request
        +write(data): Request
        +abort(code): Request
    }

    class Pdo {
        -master: Master&
        -cob: CobId
        +Pdo(master, cobId)
        +id(): CobId
        +readLast(): Request
        +write(data, offset): Request
        +writeFast(data, offset): bool
        +remote(): Request
        +remoteFast(): bool
        +setTxType(txType): Request
        +setEventTimer(timer): Request
        +setInhibitTime(time): Request
        +setUsedEntries(entry): Request
        +changeId(newId): Request
        +info(): Request
    }

    class Sequence {
        <<abstract>>
        -channel: Link&
        -handle: Request*
        -sub: Request, running: bool
        +active(): bool
        +open(): Request*
        +finish(error, status): void
        +abort(): void
        +current(): const Request&
        +step(): void
        #next(step): bool «= 0»
    }

    class EdsSequence {
        -master, eds, node, delay, responseTimeout
        -stepNo, pdoIndex
        +start(master, node, eds, delay, timeout): Request*
        #next(step): bool
    }

    Master o-- "1" Link : channel
    Master ..> Node : node(id)
    Master ..> Pdo : pdo(cobId)
    Master *-- "0..*" NodeStatus : nodes
    Master *-- "1" EdsSequence : edsSequence
    Node o-- Master : master
    Node ..> NodeStatus : status() / alive()
    Node ..> SdoObject : sdo(index, sub)
    SdoObject o-- Master : master
    Pdo o-- Master : master
    EdsSequence --|> Sequence
    Sequence o-- Link : channel
    Sequence ..> Request : handle / sub
    EdsSequence o-- EdsFile : eds
```

## Поток данных

1. `Node` / `Pdo` / `SdoObject` / `Master` формируют команду и вызывают
   `Link::send()` → получают `Request`.
2. `Link` через `Frame` кодирует кадр `':' LEN payload` и пишет в `ISerialPort`;
   байты записи и чтения уходят в `ITracer`, если он установлен.
3. Внешний цикл вызывает `Master::poll()` → `Link::poll()`: `FrameReader` собирает
   кадры, `Link` сопоставляет ответ со слотом (cmd + id), `decode()` не нужен до
   `Request::get()`.
4. Пользователь проверяет `Request::ready()/ok()` и читает результат через
   `Request::get<T>(out)` → `decode()`.
5. Составная операция: `Master` запускает `Sequence` (`EdsSequence`) и двигает её
   в `poll()`; шаги — обычные запросы `Link`, пользователь видит один handle.
6. Мастер наблюдает за каналом: события и завершённые запросы обновляют
   `NodeStatus`; `Node::status()/alive()` только читают его.
7. Асинхронные события (EMCY, BootUp, NMT-error, slave-режим SDO/PDO) — через
   `EventSink`.
