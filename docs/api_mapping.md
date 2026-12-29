# Соответствие API: I7565CPM.dll → I7565CPM_lite

Как соотносятся 78 функций исходной библиотеки (и её реконструкции
`../../I7565CPM_reconstructed`) с интерфейсом `I7565CPM_lite`. Для каждой
функции — чем она заменяется в новом API и существенные отличия в поведении.
Описание старого API — `../../I7565CPM_reconstructed/docs/api_reference.md`,
нового — [../README.md](../README.md).

## Содержание

- [Общие изменения модели](#общие-изменения-модели)
- [Коды возврата](#коды-возврата)
- [Управление контекстом](#управление-контекстом)
- [Инициализация и состояние мастера](#инициализация-и-состояние-мастера)
- [Управление узлами и EDS](#управление-узлами-и-eds)
- [NMT](#nmt)
- [SDO](#sdo)
- [PDO: обмен данными](#pdo-обмен-данными)
- [PDO: конфигурация](#pdo-конфигурация)
- [SYNC](#sync)
- [EMCY](#emcy)
- [События: ISR и чтение очередей](#события-isr-и-чтение-очередей)
- [Slave-режим мастера](#slave-режим-мастера)
- [Сводка](#сводка)

## Общие изменения модели

| Было | Стало |
|---|---|
| `CPM_CTX *Ctx` первым параметром у всех функций | неявно: объекты `Master`, `Node`, `Pdo`, `SdoObject` хранят ссылку на канал |
| буферы вызывающего (`*Data`, `*NodeList`) | выходной параметр — `FixedArray`/`Bytes`/`SdoData` фиксированной ёмкости из `cpm/Config.hpp` |
| динамическая память внутри DLL | её нет: все буферы — внутри объектов библиотеки |
| `BlockMode` у 51 функции | все методы неблокирующие: возвращают `Request` по значению, готовность — `request.ready()` после `poll()`, результат — `request.get(out)` |
| повторный вызов той же функции для опроса | состояние читается у `Request` |
| `CPM_Wait` (40) / `CPM_Processing` (41) | `!request.ready()` |
| RX-поток внутри DLL | `Master::poll()` вызывает пользователь |
| свободные функции `I7565CPM_*` | методы классов |
| `Install*ISR` — указатель на функцию | все колбэки — указатель на функцию + `void *ctx` (без `std::function` и лямбд) |

## Коды возврата

| Старый код | Новый эквивалент |
|---|---|
| `CPM_NoError` (0) | `request.ok()` |
| `CPM_MasterNotInit` (7) | `Error::NotStarted` (до `start`) или `Error::PortClosed` (порт закрыт) |
| `CPM_OpenComErr` (2), `CPM_ComPortErr` (3) | `Error::OpenFailed` (`ComPort::open`), `Error::HandshakeFailed` (`Master::start`), `Error::InvalidArgument` |
| `CPM_MemAllocErr` (16) | `Error::PoolExhausted` (все дескрипторы заняты) |
| `CPM_Timeout` (35) | `Error::Timeout` |
| `CPM_Wait` (40), `CPM_Processing` (41) | не код: `!request.ready()` |
| `CPM_DataEmpty` (15) | `Error::NoData` (PDO/EMCY ещё не приходили) |
| `CPM_Abort` (25) | `Error::Aborted`, код abort в `request.data()` |
| `CPM_SendCmdErr` (39), `CPM_SendLose` (38) | `Error::SendFailed` |
| `CPM_SegLenErr` (22) | `Error::BadReply` или `Error::LimitExceeded` |
| `CPM_UnknowCmd` (13) — отмена для класса без кадра отмены | не возвращается: кадр отмены просто не шлётся |
| байт статуса устройства | `request.status()` (при `error() == Error::None`) |
| `CPM_NodeErr` (9) | — (slave-ISR не реализованы) |
| `CPM_DataLenErr` (36) | — (только у `ResponseMasterSDO`) |
| 22 кода из заголовка, которые реализация не возвращала | `status()` — если прошивка их пришлёт |

## Управление контекстом

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_CreateContext(CPM_CTX **)` | создание `ComPort`, `SteadyClock`, `Link`, `Master` на стеке или в поле класса | контекст больше не непрозрачный указатель: это четыре объекта, которыми владеет пользователь; `Error::OpenFailed`/`PoolExhausted` не нужны — память выделяется статически |
| `I7565CPM_DestroyContext(CPM_CTX *)` | деструкторы в обратном порядке, `port.close()` | `shutdown()` перед уничтожением не обязателен: `Link` не владеет портом |
| `I7565CPM_GetVersion()` | — | версия библиотеки не запрашивается |

## Инициализация и состояние мастера

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_InitMaster(Ctx, ComPort, Node, BaudRate, BlockMode)` | `ComPort::open(name, 921600)` + `Master::start(self, baud)` | порт открывает пользователь, номер порта — строкой (`"COM5"`, `/dev/ttyUSB0`); `start` синхронен по рукопожатию (до ~100 мс) и возвращает `Request` на `InitMaster`; если сеанс не открыт — готовый запрос с ошибкой (`start.error()`, то же в `master.error()`); `started()` станет `true` после `poll()` |
| `I7565CPM_ShutdownMaster(Ctx)` | `Master::shutdown()` | порт остаётся открытым; запросы в полёте завершаются `Error::Cancelled`; keep-alive выключается |
| `I7565CPM_SetFunctionTimeout(Ctx, FunTimeout)` | `LinkOptions::timeout` при создании `Link` | таймаут фиксирован на время жизни `Link` |
| `I7565CPM_GetFirmwareVersion(Ctx, *Fir_Ver, BlockMode)` | `Master::firmwareVersion()` + `request.get(uint16_t &out)` | |
| `I7565CPM_GetCANStatus(Ctx, *bStatus)` | `Master::canStatus()` + `request.get(uint8_t &out)` | стало неблокирующим, как остальные |
| `I7565CPM_SetMasterMode(Ctx, Mode, BlockMode)` | `Master::setListenOnly(bool)` | |
| `I7565CPM_GetMasterMode(Ctx, *Mode, BlockMode)` | `Master::masterMode()` + `request.get(uint8_t &out)` | |

## Управление узлами и EDS

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_AddNode(Ctx, Node, AddMode, DelayTime, ResTimeout, BlockMode)` | `Master::addNode(id, delay, responseTimeout)` | `AddMode` всегда 2 (вручную); авто-режим 1 не реализован |
| `I7565CPM_RemoveNode(Ctx, Node, BlockMode)` | `Master::removeNode(id)` | |
| `I7565CPM_RemoveAndResetNode(Ctx, Node, BlockMode)` | `Master::removeAndResetNode(id)` | |
| `I7565CPM_DelayAndResponseTimeout(Ctx, Node, Delay, ResTimeout, BlockMode)` | `Node::setResponseTiming(delay, responseTimeout)` | |
| `I7565CPM_ScanNode(Ctx, S_Node, E_Node, *NodeList, BlockMode)` | `Master::scan()` + `request.get(NodeList &out)` | диапазон всегда 1..127; результат — список узлов, а не 16-байтная маска |
| `I7565CPM_GetNodeList(Ctx, *NodeList, BlockMode)` | `Master::nodeList()` + `request.get(NodeList &out)` | то же |
| `I7565CPM_EDS_Load(Ctx, Node, FilePath, DelayTime, ResTimeout, BlockMode)` | `EdsFile::load(path, node, eds)` + `Master::configureFromEds(id, eds, delay, responseTimeout)` | без фонового потока и «липкого» статуса: возвращённый `Request` завершится вместе со всей цепочкой; коды 0x32/0x33 заменены на `Error::InvalidArgument` (`InvalidArgument` также при отсутствии `[1000]`) |

## NMT

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_NMTChangeState(Ctx, Node, State, BlockMode)` | `Node::nmt(NmtCommand)` | `NmtCommand` — типизированные константы вместо чисел 1/2/128/129/130 |
| `I7565CPM_NMTGetState(Ctx, Node, *State, BlockMode)` | `Node::nmtState()` + `request.get(NmtState &out)` | |
| `I7565CPM_NMTGuarding(Ctx, Node, GuardTime, LifeTime, BlockMode)` | `Node::startGuarding(guardTime, lifeTime)` | |
| `I7565CPM_NMTHeartbeat(Ctx, Node, ProduceTime, ConsumeTime, BlockMode)` | `Node::startHeartbeat(produceTime, consumeTime)` | |

## SDO

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_SDOReadData(Ctx, Node, Index, SubIndex, *RDLen, *RData, BlockMode)` | `node.sdo(index, sub).read()` + `request.get(SdoData &out)` | сегментированные ответы собираются в один блок в памяти — файл `.seg` и `SDOReadFile` не нужны; abort → `Error::Aborted`, код в `data()` |
| `I7565CPM_SDOReadFile(Ctx, Node, Index, SubIndex, Start, Len, *RDLen, *RData)` | не нужен: весь объект — в `out` | `out` — `SdoData` (буфер `kSdoDataMax` = 16 КиБ); больше — `Error::LimitExceeded`; одновременных сегментированных чтений — 2 (`kSdoBufferCount`), третье — `Error::Busy` |
| `I7565CPM_SDOWriteData(Ctx, Node, Index, SubIndex, TDLen, *TData, *RDLen, *RData, BlockMode)` | `node.sdo(index, sub).write(data)` | данные ответа устройства не возвращаются (при обычной записи они пусты); abort → `Error::Aborted`; больше 248 байт — `Error::LimitExceeded` |
| `I7565CPM_SDOAbortTransmit(Ctx, Node, Index, SubIndex, TData, BlockMode)` | `node.sdo(index, sub).abort(code)` | |

## PDO: обмен данными

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_PDOWrite(Ctx, Cobid, Offset, DLen, *Data, BlockMode)` | `master.pdo(cobId).write(data, offset)` | |
| `I7565CPM_PDOWrite_Fast(Ctx, Cobid, Offset, DLen, *Data)` | `Pdo::writeFast(data, offset)` | возвращает `bool` (успех записи в порт) |
| `I7565CPM_PDORemote(Ctx, Cobid, *DLen, *RData, BlockMode)` | `Pdo::remote(out)` | |
| `I7565CPM_PDORemote_Fast(Ctx, Cobid)` | `Pdo::remoteFast()` | возвращает `bool` |
| `I7565CPM_SetPDORemotePolling(Ctx, PDOCnt, *Cobid, PollingTime, BlockMode)` | `Master::setPdoRemotePolling(cobIds, period)` | `cobIds` — `FixedArray<CobId, kMaxPdosPerPolling>`; пустой список — `Error::InvalidArgument`, больше 125 не влезает по типу |
| `I7565CPM_GetPDOLastData(Ctx, Cobid, *IsNew, *DLen, *Data, BlockMode)` | `Pdo::readLast()` + `request.get(Bytes &out)` | флаг `IsNew` не возвращается: данных нет → `Error::NoData` |
| `I7565CPM_GetMultiPDOData(Ctx, PDOCnt, *Cobid, *IsNew, *DLen, *Data, BlockMode)` | `Master::readPdos(PdoRead &io)` | вызывающий заполняет `io.cobIds` (`FixedArray<CobId, 25>`), библиотека — `io.results` (`PdoData { cobId, isNew, data ≤ 8 байт }`); пустой список — `Error::InvalidArgument`; LEN кадра всегда согласован с телом |

## PDO: конфигурация

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_InstallPDO(Ctx, Node, Cobid, RxTx, PDO_No, BlockMode)` | `Node::installPdo(PdoMapping)` | через класс 0x1C: mapping задаётся явно; класс 0x13 («устройство само читает mapping») не реализован |
| `I7565CPM_InstallPDO_List(Ctx, Node, Cobid, RxTx, PDO_No, Tx_Type, Event_Timer, EntryUse, *EntryData, BlockMode)` | `Node::installPdo(PdoMapping)` | |
| `I7565CPM_RemovePDO(Ctx, Node, Cobid, Entry, BlockMode)` | `Node::removePdo(cobId, entry)` | через класс 0x1D; класс 0x14 не реализован |
| `I7565CPM_RemovePDO_List(Ctx, Node, Cobid, Entry, BlockMode)` | `Node::removePdo(cobId, entry)` | |
| `I7565CPM_DynamicPDO(Ctx, Node, Cobid, RxTx, Entry, EntryData, BlockMode)` | `Node::definePdoEntry(cobId, dir, entry, value)` | |
| `I7565CPM_ChangePDOID(Ctx, Old, New, BlockMode)` | `Pdo::changeId(newId)` | |
| `I7565CPM_GetPDOMapInfo(Ctx, Cobid, …, BlockMode)` | `Pdo::info()` + `request.get(PdoMapping &out)` | |
| `I7565CPM_PDOUseEntry(Ctx, Cobid, Entry, BlockMode)` | `Pdo::setUsedEntries(entry)` | |
| `I7565CPM_PDOTxType(Ctx, Cobid, Tx_Type, BlockMode)` | `Pdo::setTxType(txType)` | |
| `I7565CPM_PDOEventTimer(Ctx, Cobid, Timer, BlockMode)` | `Pdo::setEventTimer(timer)` | |
| `I7565CPM_PDOInhibitTime(Ctx, Cobid, Time, BlockMode)` | `Pdo::setInhibitTime(time)` | в оригинале всегда возвращала 13; здесь ответ ждётся как обычно |
| `I7565CPM_GetRxPDOID(Ctx, Node, *PDO_Cnt, *Id_List, BlockMode)` | `Node::pdoIds(PdoDirection::Rx)` + `request.get(PdoIdList &out)` | |
| `I7565CPM_GetTxPDOID(Ctx, Node, *PDO_Cnt, *Id_List, BlockMode)` | `Node::pdoIds(PdoDirection::Tx)` + `request.get(PdoIdList &out)` | |

## SYNC

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_ChangeSYNCID(Ctx, Node, Cobid, BlockMode)` | `Node::setSyncId(cobId)` | |
| `I7565CPM_SetSYNC_List(Ctx, Node, Cobid, BlockMode)` | `Node::listSyncId(cobId)` | |
| `I7565CPM_GetSYNCID(Ctx, Node, *Cobid, BlockMode)` | `Node::syncId()` + `request.get(CobId &out)` | |
| `I7565CPM_SendSYNCMsg(Ctx, Cobid, Timer, Times, BlockMode)` | `Master::sendSync(cobId, period, times)` | |
| `I7565CPM_GetCyclicSYNCInfo(Ctx, *Cobid, *Timer, *Times, BlockMode)` | `master.send(Cmd::GetCyclicSync, IdKind::None, 0)`, разбор `data()` вручную | обёртки нет: ответ — 5 записей по 8 байт в `data()` |

## EMCY

| Старая функция | Новый API | Отличия |
|---|---|---|
| `I7565CPM_ChangeEMCYID(Ctx, Node, Cobid, BlockMode)` | `Node::setEmcyId(cobId)` | |
| `I7565CPM_SetEMCY_List(Ctx, Node, Cobid, BlockMode)` | `Node::listEmcyId(cobId)` | |
| `I7565CPM_GetEMCYID(Ctx, Node, *Cobid, BlockMode)` | `Node::emcyId()` + `request.get(CobId &out)` | |
| `I7565CPM_ReadLastEMCY(Ctx, Node, *IsNew, *Data, BlockMode)` | `Node::lastEmcy()` + `request.get(EmcyEvent &out)` | `IsNew` не возвращается; EMCY не было → `Error::NoData`; того же можно ждать в `EventSink` как `EmcyEvent` |

## События: ISR и чтение очередей

Семь пар `Install*ISR`/`Remove*ISR` и семь геттеров заменены одним приёмником:

```cpp
void onEvent(const cpm::Event &e, void *ctx) {
  App &app = *static_cast<App *>(ctx);
  switch (e.kind) {
    case cpm::EventKind::BootUp: /* e.node */ break;
    case cpm::EventKind::Emcy:   /* e.node, e.data */ break;
    default: break;
  }
}
master.setEventSink(&onEvent, &app);
```

В таблице имена старых функций приведены без префикса `I7565CPM_`. Все 21
функцию (`Install*ISR`, `Remove*ISR`, `Get*`) заменяет единственный
`Master::setEventSink(EventSink sink, void *ctx)` — обычный указатель на
функцию с контекстом вызывающего; `Event` — структура с полем `kind`.

| Старые функции | Новое событие | Отличия |
|---|---|---|
| `InstallBootUpISR` / `RemoveBootUpISR`, `GetBootUpNodeAfterAdd` | `EventKind::BootUp`: `node`; кроме того, `Node::status()` и `alive()` — без приёмника событий | очередь не переживает `shutdown()` (в оригинале BootUp пережидала) |
| `InstallEMCYISR` / `RemoveEMCYISR`, `GetEMCYData` | `EventKind::Emcy`: `node`, `data[8]`; кэш — `Node::status().emcy` | `IsNew` нет; при установленном ISR оригинал обнулял `IsNew` в `ReadLastEMCY` — здесь конфликтов нет |
| `InstallNMTErrISR` / `RemoveNMTErrISR`, `GetNMTError` | `EventKind::NmtError`: `node`, `mode`; `Node::alive()` становится `false` | `mode`: 1 — Guarding, 2 — Heartbeat |
| `InstallReadSDOISR` / `RemoveReadSDOISR`, `GetMasterReadSDOEvent` | `EventKind::SdoRead`: `index`, `sub` | только разбор события; ответ (`ResponseMasterSDO`) не реализован |
| `InstallWriteSDOISR` / `RemoveWriteSDOISR`, `GetMasterWriteSDOEvent` | `EventKind::SdoWrite`: `index`, `sub`, `data` | то же |
| `InstallRemotePDOISR` / `RemoveRemotePDOISR`, `GetMasterRemotePDOEvent` | `EventKind::RemotePdo`: `cobId` | то же |
| `InstallRxPDOISR` / `RemoveRxPDOISR`, `GetMasterRxPDOEvent` | `EventKind::RxPdo`: `cobId`, `data` | то же |

## Slave-режим мастера

Мастер с `Node > 0` может сам отвечать как CANopen-узел. Ответы не реализованы.

| Старая функция | Новый API | Статус |
|---|---|---|
| `I7565CPM_ResponseMasterSDO(Ctx, ResType, Index, SubIndex, Len, *Data)` | — | не реализовано. Кадр 0x41 собирается вручную и отправляется `Master::send`; подтверждение устройства оригинал ждал через запись события 0x41 — здесь ждать нечем |
| `I7565CPM_ResponseMasterPDO(Ctx, CobId, Len, *Data)` | — | не реализовано; то же для кадра 0x42 |
| `I7565CPM_MasterSendBootupMsg(Ctx, BlockMode)` | — | не реализовано. Кадр `{':',1,0x49}` отправляется `Master::send` (ответа устройство не присылает) |

Входящие события slave-режима при этом разбираются и приходят в `EventSink`
(см. предыдущий раздел) — не реализована только ответная часть.

## Сводка

| Категория | Кол-во | Функции |
|---|---:|---|
| Прямая замена методом | 48 | все команды мастера, узлов, NMT, SDO, PDO, SYNC, EMCY; `InstallPDO` и `RemovePDO` — через классы 0x1C/0x1D |
| Заменены приёмником событий `setEventSink` | 21 | 14 `Install*ISR`/`Remove*ISR`, 7 геттеров очередей |
| Не нужны — встроены в другой механизм | 5 | `CreateContext`, `DestroyContext` (объекты на стеке), `SetFunctionTimeout` (`LinkOptions::timeout`), `SDOReadFile` (сегменты в памяти), `GetVersion` |
| Отправляются напрямую через `Master::send` | 1 | `GetCyclicSYNCInfo` — обёртки нет, ответ в `data()` |
| Не реализовано | 3 | `ResponseMasterSDO`, `ResponseMasterPDO`, `MasterSendBootupMsg` — slave-режим мастера |
| **Итого** | **78** | |

Перечень классов протокола с указанием реализованных — в [README.md](../README.md), раздел «Что реализовано».
