# I7565CPM_lite — упрощённая библиотека CANopen-мастера I-7565-CPM

Переработанный интерфейс к устройству ICP DAS I-7565-CPM поверх его же
последовательного протокола. Вместо 78 функций исходного `I7565CPM.dll`
(и его реконструкции `../I7565CPM_reconstructed`) — три класса фасада и один
дескриптор запроса. Протокол, форматы кадров и коды команд взяты из
`../I7565CPM_reconstructed/docs/protocol.md`; поведение на реальном
устройстве **не проверялось** (см. [Что не проверено](#что-не-проверено)).

- Стандарт: C++17, без внешних зависимостей, без исключений, без динамической
  памяти и без внутренних потоков.
- Код написан по правилам MISRA C++:2023 (см. [Соответствие MISRA](#соответствие-misra-c2023)).
- Платформы: Windows (Win32 Comm API) и Linux (termios).
- Объём: ~4400 строк библиотеки вместе с заголовками, 81 тест.

## Содержание

- [Архитектура](#архитектура)
- [Как пользоваться](#как-пользоваться)
- [Сборка и тесты](#сборка-и-тесты)
- [Что реализовано](#что-реализовано)
- [Отличия от оригинальной библиотеки](#отличия-от-оригинальной-библиотеки)
- [Соответствие MISRA C++:2023](#соответствие-misra-c2023)
- [Что не проверено](#что-не-проверено)

## Архитектура

```
Фасад       Master ── Node ── Pdo / SdoObject      команды пользователя; результат — Request::get()
Канал       Link (FrameReader)                      запрос-ответ, рукопожатие, события, keep-alive
Цепочки     Sequence ── EdsSequence                 составные операции: много команд — один запрос
Транспорт   ISerialPort ── ComPort                 последовательный порт
            IClock ────── SteadyClock              монотонное время
Фундамент   Frame, Decode, Types, Buffer, Config, Error, ByteOrder — общий для всех слоёв
Сбоку       EdsFile — чтение EDS-файла (только для EdsSequence)
            ITracer — трассировка линии (необязательно)
```

Зависимости направлены только вниз: граф `#include` ацикличен, `Node`/`Pdo`/`SdoObject`
знают только `Master`, `Master` — только `Link`, `Link` — только транспорт и `Frame`.

Диаграмма классов: [Mermaid](docs/class_diagram.md), [draw.io](docs/class_diagram.drawio).
Знание о формате кадра собрано в `Frame`, разбор ответов — в `decode()`.
`Master` не содержит составных операций: он запускает `Sequence` и двигает её
в `poll()`. Мастер наблюдает за каналом (события и завершённые запросы) и
ведёт статус каждого узла (`NodeStatus`) — состояние домена обновляется
само, пользователь его только читает.

| Класс | Заголовок | Роль |
|---|---|---|
| `Config` (константы) | `cpm/Config.hpp` | ёмкости всех буферов — константы компиляции |
| `FixedArray`, `DataView`, `Bytes` | `cpm/Buffer.hpp` | буфер фиксированной ёмкости со счётчиком; не владеющее представление байтов |
| `ISerialPort` | `cpm/ISerialPort.hpp` | интерфейс порта: `open/close/read/write` |
| `ComPort` | `cpm/ComPort.hpp` | реализация: Windows / Linux (дескриптор ОС — `ComPortNative.hpp`) |
| `IClock` | `cpm/IClock.hpp` | интерфейс времени (`nowMs`, `sleepFor`) |
| `SteadyClock` | `cpm/SteadyClock.hpp` | системные монотонные миллисекунды |
| `FrameReader` | `cpm/FrameReader.hpp` | сборка входящих кадров `':' LEN payload` из потока байт |
| `Frame` | `cpm/Frame.hpp` | сборка исходящих кадров: `command`, `cancel`, `tagOnly` — единственное место |
| `ReplyForm`, `replyForm()` | `cpm/Types.hpp` | форма тела ответа по классу команды; по ней `Link` решает, как разбирать |
| `Link` | `cpm/Link.hpp` | `handshake()`, `send()`, `poll()`, `nextDueIn()`: сопоставление ответов, таймауты, сегменты SDO, события, keep-alive |
| `Request` | `cpm/Link.hpp` (`Link::Request`) | дескриптор запроса по значению: исход (`Completed`/`Failed`/`Cancelled`/`TimedOut`), статус, данные, `get()`, `cancel()`, `release()` |
| `decode()`, `Request::get()` | `cpm/Decode.hpp` | разбор готового ответа в тип приёмника (`NodeList`, `CobId`, `SdoData`, `PdoMapping`…) |
| `Sequence` | `cpm/Sequence.hpp` | составная операция: подзапрос в полёте, оценка его результата, завершение своего запроса; наследник задаёт только шаги (`next()`) |
| `EdsSequence` | `cpm/EdsSequence.hpp` | настройка узла по EDS как цепочка команд |
| `NodeStatus` | `cpm/Node.hpp` | что мастер знает об узле: `known`, `alive`, NMT-состояние, последнее EMCY, счётчик boot-up |
| `ITracer` | `cpm/ITracer.hpp` | приёмник байтов, записанных в порт и прочитанных из него |
| `Master` | `cpm/Master.hpp` | `start()`, `shutdown()`, `addNode()`, `scan()`, `sendSync()`, `configureFromEds()`, `nodeStatus()`, `poll()`, `pollDueIn()` |
| `Node` | `cpm/Node.hpp` | NMT, Heartbeat/Guarding, SDO, SYNC/EMCY COB-ID, установка PDO; `status()`, `alive()` — состояние узла по данным мастера |
| `Pdo` | `cpm/Pdo.hpp` | чтение/запись/RTR, параметры передачи, описание PDO |
| `SdoObject` | `cpm/SdoObject.hpp` | `read()`, `write()`, `abort()` одной записи словаря |
| `EdsFile` | `cpm/Eds.hpp` | чтение EDS-файла с разворотом `$NODEID` (поиск по тексту, без таблиц); не копируется |

`Node`, `Pdo`, `SdoObject` — лёгкие дескрипторы (ссылка на `Master` + свой id),
собственного состояния не имеют и не могут «провиснуть». `Node::status()`
отдаёт копию `NodeStatus` мастера — статус живёт в `Master` (128 записей,
~3 КиБ) и обновляется в `poll()`:

| Событие канала | Что меняется в `NodeStatus` |
|---|---|
| `EventKind::BootUp` | `known = true`, `alive = true`, `bootCount++` |
| `EventKind::NmtError` | `alive = false`, NMT-состояние — `Unknown` |
| `EventKind::Emcy` | `known = true`, запоминается сообщение |
| успешный запрос к узлу (любой с node-id) | `known = true`, `alive = true`; `nmtState()` — ещё и NMT-состояние, `lastEmcy()` — ещё и EMCY |
| успешный `removeNode()` / `removeAndResetNode()`, `shutdown()` | статус сбрасывается |

### Модель обмена

1. Пользователь вызывает метод фасада — библиотека отправляет кадр и сразу
   возвращает `Request` по значению. Отправить нельзя (порт закрыт, пул занят,
   мастер не запущен) — возвращается готовый запрос с `error()`.
2. Пользователь вызывает `Master::poll()` из своего цикла или таймера. Внутри
   `poll` читается порт, ответы раскладываются по запросам, порождаются
   события, отправляются keep-alive и запросы следующего сегмента SDO,
   закрываются просроченные запросы. Когда звонить в следующий раз —
   `Master::pollDueIn()`.
3. Когда `request.ready()` — читаются исход `state()` (`Completed`,
   `Failed`, `Cancelled`, `TimedOut`), `error()`, `status()`; данные —
   `request.get(out)`: тип `out` задаёт разбор, `false` — ответ короткий или
   запрос не `ok()` (тогда `out` не меняется).
4. `request.release()` возвращает слот в пул.

Всё неблокирующее, кроме `Master::start()` (рукопожатие, до ~100 мс).

### Сопоставление ответов

Ответ находит запрос по классу команды; если запросов этого класса в полёте
несколько — по id (node-id или COB-ID). Когда запрос один, id ответа не
проверяется — так уходят особенности оригинала с командами 0x05/0x07.

## Как пользоваться

```cpp
#include "cpm/ComPort.hpp"
#include "cpm/Master.hpp"
#include "cpm/SteadyClock.hpp"

cpm::ComPort port;
cpm::SteadyClock clock;
cpm::Link link{port, clock};
cpm::Master master{link};

port.open("COM5", 921600);                       // Linux: "/dev/ttyUSB0"

cpm::Request start = master.start(cpm::NodeId{0}, cpm::BaudRate::k125k);
if (start.slot == nullptr) { /* start.error(): HandshakeFailed / InvalidArgument ... */ }
while (!start.ready()) master.poll();            // не освобождайте start до готовности
start.release();

cpm::Node node = master.node(cpm::NodeId{7});
cpm::Request added = master.addNode(node.id(), std::chrono::milliseconds{0},
                                    std::chrono::milliseconds{300});
while (!added.ready()) master.poll();            // ~раз в 1–5 мс; срок — master.pollDueIn()
added.release();

cpm::SdoData value;                              // фиксированный буфер 16 КиБ
cpm::Request rd = node.sdo(0x1017, 0).read();
while (!rd.ready()) master.poll();
if (rd.get(value)) { /* value[0 .. value.size()) — данные объекта */ } else { /* rd.error() */ }
rd.release();

cpm::FixedArray<cpm::NodeId, cpm::kMaxNodeIds> nodes;
cpm::Request scan = master.scan();
while (!scan.ready()) master.poll();
const bool scanned = scan.get(nodes);            // false — запрос не ok() или ответ короткий
scan.release();

cpm::Bytes data;
data.push_back(1);
data.push_back(2);
data.push_back(3);
data.push_back(4);
master.pdo(cpm::CobId{0x205}).writeFast(cpm::DataView(data));
```

События и остальные колбэки — указатель на функцию плюс контекст:

```cpp
struct App { int booted = 0; } app;

void onEvent(const cpm::Event &e, void *ctx) {
  App &a = *static_cast<App *>(ctx);
  switch (e.kind) {
    case cpm::EventKind::BootUp: a.booted = e.node.value; break;
    case cpm::EventKind::Emcy:   /* e.node, e.data[0..8) */ break;
    default: break;
  }
}

master.setEventSink(&onEvent, &app);
master.shutdown();
port.close();
```

Полный прогон на виртуальном устройстве — `examples/demo.cpp`.

### Обработка ошибок

| Проверка | Смысл |
|---|---|
| `request.ready()` | ответ получен (или запрос завершён с ошибкой; отказ без слота — сразу) |
| `request.state()` | исход: `Completed` — устройство ответило (слово статуса — в `status()`), `Failed`, `Cancelled`, `TimedOut`; `Free` — слот уже освобождён |
| `request.ok()` | `ready()`, нет ошибки библиотеки и статус устройства 0 |
| `request.error()` | `Timeout`, `SendFailed`, `Aborted`, `NoData`, `Cancelled`, `PoolExhausted`... — см. `cpm/Error.hpp` |
| `request.status()` | байт статуса устройства, возвращается как есть при `error() == None` |
| `request.get(out)` | `true` — запрос `ok()` и ответ разобран в `out`; иначе `out` не меняется |
| `request.data()` | `DataView` — тело ответа как есть; для SDO — данные объекта, при abort — код abort |

Типы приёмников для `get()`: `FixedArray<NodeId, kMaxNodeIds>` (`scan`, `nodeList`),
`FixedArray<CobId, kMaxPdoIds>` (`pdoIds`), `PdoRead` (`readPdos`: `cobIds` заполняет
вызывающий), `PdoMapping` (`info`), `EmcyEvent` (`lastEmcy`), `CobId`, `NmtState`,
`std::uint16_t` (`firmwareVersion`), `std::uint8_t` (`masterMode`, `canStatus`),
`Bytes` (`readLast`, `remote`), `SdoData` (`SdoObject::read`). Новый тип — одна
перегрузка `decode()` в `cpm/Decode.hpp` / `src/Decode.cpp`.

Значения статусов устройства в коде не определены — их следует смотреть в
руководстве к I-7565-CPM.

### Память

Всё, что нужно библиотеке, лежит внутри её объектов; ёмкости — константы
`cpm/Config.hpp`:

| Объект | Размер | Замечание |
|---|---|---|
| `Link` | ~45 КиБ | `kPoolSize` (16) дескрипторов + `kSdoBufferCount` (2) буфера сегментированного SDO по `kSdoDataMax` (16 КиБ) |
| `Master` | ~4 КиБ | 128 статусов узлов (`NodeStatus`) |
| `EdsFile` | 256 КиБ | текст файла целиком (`kEdsTextMax`); для стека размещать статически |

Пул дескрипторов: неосвобождённый готовый запрос держит место; когда пул
исчерпан, `send()` возвращает уже готовый запрос с `Error::PoolExhausted`.
Сегментированное SDO-чтение больше `kSdoDataMax` завершается
`Error::LimitExceeded`; третье одновременное сегментированное чтение —
`Error::Busy`.

## Сборка и тесты

Сборка идёт в docker-образе `cpm-dev` (mingw-w64 x64, cmake, ninja, cppcheck,
clang-format). Его определение — `../re_scripts/Dockerfile.cpm-dev`.

```sh
sh build.sh              # linux64: библиотека + тесты + пример, тесты запускаются
sh build.sh win64        # кросс-сборка Windows x64 (тесты собираются, не запускаются — нет wine)
sh build.sh cppcheck     # статанализ библиотеки (exhaustive)
sh build.sh format       # проверка стиля clang-format
sh build.sh format-fix   # переформатировать исходники
```

Все цели (библиотека, тесты, пример) собираются с `-Wall -Wextra -Werror
-Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wnon-virtual-dtor
-Wold-style-cast` — без единого предупреждения.

Артефакты: `build/linux64/libcpm_lite.a`, `build/win64/libcpm_lite.a`,
`build/win64/{test/cpm_lite_tests.exe,examples/cpm_lite_demo.exe}`.

Подключение к своему проекту: `add_subdirectory(I7565CPM_lite)` (с
`-DCPM_LITE_TESTS=OFF`, если тесты не нужны) и `target_link_libraries(... cpm_lite)`;
заголовки лежат в `include/`, подключаются как `#include "cpm/..."`.

### Тесты

`test/` — 77 тестов без железа; двойники (`FakePort` — порт, `FakeDevice` —
упрощённая прошивка, `FakeClock` — время двигает тест) лежат в `test_support/` —
ими пользуется и пример. Формы исходящих кадров сверены с записями трафика
оригинальной DLL (`../I7565CPM_reconstructed/test/test_runs/*/log.dev.log`).
Каркас — без макросов: тест — именованная функция `void(TestContext &)`, набор —
массив `TestCase`; обработчики устройства — именованные функции с контекстом.

| Файл | Что проверяет |
|---|---|
| `test_frame_reader.cpp` | сборка кадров: дробление, мусор, LEN 255, reset |
| `test_link.cpp` | сборка кадров `Frame`, таблица форм ответов, кадры команд и отмен, сопоставление по id, `'('`, таймаут, исходы запроса, SDO abort/сегменты, флаги 0xFF, события 0x40, keep-alive, `nextDueIn`, пул, отказы без слота, `Request::get`, трассировка линии |
| `test_master.cpp` | `start`/`shutdown`, кадры всех методов фасада, единый путь отправки, `pollDueIn`, декодирование ответов, цепочка EDS, статус узла из событий и запросов |
| `test_eds.cpp` | разбор секций, чисел, `$NODEID`, загрузка файла |

Прогон под санитайзерами (в образе `cpm-dev`):

```sh
g++ -std=c++17 -g -O0 -fsanitize=address,undefined -Iinclude src/*.cpp src/platform/linux/*.cpp test/*.cpp -o /tmp/t && /tmp/t
```

## Что реализовано

| Группа | Классы протокола | Метод |
|---|---|---|
| Мастер | 0x02, 0x03, 0x05, 0x06, 0x07, 0x27 | `start`, `shutdown`, `firmwareVersion`, `setListenOnly`, `masterMode`, `canStatus` |
| Узлы | 0x08, 0x09, 0x0A, 0x0B, 0x29, 0x2A | `scan`, `nodeList`, `addNode`, `removeNode`, `removeAndResetNode`, `Node::setResponseTiming` |
| NMT | 0x0C, 0x0D, 0x0E, 0x0F | `nmt`, `nmtState`, `startHeartbeat`, `startGuarding` |
| SDO | 0x10, 0x11, 0x12 + сегменты | `SdoObject::read/write/abort` |
| PDO данные | 0x30, 0x31, 0x38, 0x23, 0x24 | `write`, `writeFast`, `remote`, `remoteFast`, `readLast`, `setPdoRemotePolling`, `readPdos` |
| PDO настройка | 0x1C, 0x1D, 0x32–0x37, 0x3A, 0x15, 0x16, 0x33 | `installPdo`, `removePdo`, `definePdoEntry`, `pdoIds`, `changeId`, `setTxType`, `setEventTimer`, `setInhibitTime`, `setUsedEntries`, `info` |
| SYNC | 0x17, 0x19, 0x1E, 0x39 | `sendSync`, `listSyncId`, `setSyncId`, `syncId` |
| EMCY | 0x18, 0x1A, 0x1B, 0x1F | `listEmcyId`, `setEmcyId`, `emcyId`, `lastEmcy` |
| События | 0x40 | `setEventSink` → `Event` с `EventKind::BootUp/Emcy/NmtError/SdoRead/SdoWrite/RemotePdo/RxPdo` |
| EDS | — | `EdsFile::parse/load`, `Master::configureFromEds` |

Не реализовано (опции slave-режима и редко используемое): `RespondSdo` 0x41,
`RespondPdo` 0x42, `MasterSendBootup` 0x49, `GetCyclicSync` 0x20, `InstallPdo`
0x13, `RemovePdo` 0x14. Классы объявлены в `cpm/Types.hpp`; при необходимости
отправляются напрямую через `Master::send()`.

## Отличия от оригинальной библиотеки

| Оригинал | Здесь |
|---|---|
| `BlockMode` у 51 функции, коды `CPM_Wait`/`CPM_Processing`, повторный вызов той же функции для опроса | `Request` + `poll()`: состояние читается у дескриптора, результат — `request.get(out)` |
| две таблицы записей ожидания (`g_pdo`, `g_sdo`, суммарно ~5 МБ на 8 слотов) | пул из 16 дескрипторов + 2 буфера по 16 КиБ |
| 7 очередей событий + 14 ISR + 7 геттеров | один `Event` в `EventSink` (функция + контекст) |
| RX-поток внутри DLL, ISR из чужого потока | внутренних потоков нет; всё выполняется в `poll()` вызывающего |
| ответы SDO > 1024 байт — во временный `.seg`-файл, `SDOReadFile` с несовпадающим именем | сегменты копятся в памяти (до 16 КиБ), результат — один блок |
| EDS-конфигуратор: фоновый поток, «липкий» статус, путь без NUL | автомат `configureFromEds`, результат в `Request` |
| `ChangePDOID`/`PDOInhibitTime`/`MasterSendBootupMsg` всегда возвращали 13 (нет кадра отмены) | ответ ждётся как обычно; кадр отмены для этих классов не шлётся |
| `GetMultiPDOData` с `PDOCnt > 25` рассинхронизировал поток | список COB-ID — буфер ёмкости 25, переполнение исключено типом |
| геттеры EMCY/WriteSDO читали поля со смещениями | поля разбираются по маске кадра 0x40 |

## Соответствие MISRA C++:2023

Код написан по правилам `cpp-safety-coding` (MISRA C++:2023, C++17).
Проверено сборкой со строгими флагами (см. выше), cppcheck exhaustive и
grep-сканом библиотеки (`include/`, `src/`):

| Правило | Как выполнено |
|---|---|
| Нет динамической памяти | `new`/`delete`/`unique_ptr`/`vector`/`string`/`map` — 0 вхождений; все буферы `FixedArray`/`std::array`, ёмкости в `Config.hpp` |
| Нет исключений, RTTI, `goto` | 0 вхождений; ошибки — `Error` + `Request` |
| Нет `auto` | 0 вхождений, все типы выписаны |
| Нет C-style cast, `reinterpret_cast`, `const_cast`, `dynamic_cast` | 0 вхождений; только `static_cast` |
| Нет `friend` | `Request` — дескриптор `{Link*, RequestSlot*, Error, Cmd}` с открытыми полями, состояние — открытая запись `Link::RequestSlot` (правило 14.1.1: члены либо все public, либо все private); `Master::send` публичен |
| Нет лямбд и `std::function` | колбэки — `void (*)(…, void *ctx)`: `EventSink`, `FrameHandler`; 0 лямбд; результат запроса читается `get()`, без колбэка завершения |
| Шаблоны | только `FixedArray`, `BasicView`, `assignView`, `Request::get<T>` (одно выражение); типозависимый разбор — перегрузки `decode()` в `src/Decode.cpp` |
| Нет функциональных макросов | макросы — только include guards (`#ifndef/#define/#endif`, без `#pragma once` и `#undef`) |
| Знаковые/беззнаковые, сужения | компилируется с `-Wconversion -Wsign-conversion -Werror`; индексы — `std::size_t`, преобразования — `static_cast` |
| Инициализация | у каждого поля и переменной есть инициализатор; буферы `{}` |
| `switch` | везде `default`, без fallthrough (ветки RPDO/TPDO цепочки EDS разнесены — `EdsSequence::pdoStep`) |
| Один выход из функции | во всех функциях библиотеки один `return` |
| Интерфейсы | `ISerialPort`, `IClock`, `ITracer` — чисто виртуальные с префиксом `I`; реализации — `override final` |
| Полиморфизм | только `Sequence` (абстрактный базовый класс с виртуальным деструктором, копирование удалено; наследование открытое, без virtual-баз) — точка расширения для новых составных операций; RTTI не используется |
| Конструкторы и правило пяти | однопараметрические `explicit`; классы с ресурсом/ссылками — копирование и перемещение `= delete` (`EdsFile` — тоже: 256 КиБ); `Request` — копируемый дескриптор без владения |
| Члены | camelCase без суффикса; `enum class` с явным базовым типом |

Сознательные отступления (advisory-правила, отмечены в коде):

1. `ISerialPort::read(std::uint8_t *dst, std::size_t cap)` — выходной буфер
   сырым указателем: транспортный интерфейс в духе `read(2)`; других сырых
   указателей в API нет.
2. Имя порта и путь к EDS — `const char *` (строка с завершающим нулём):
   так устроен интерфейс ОС (`CreateFileA`, `open`); длина ограничена
   `kPortNameMax`/`kPathMax`.
3. `BasicView::slice` — единственное место с адресной арифметикой (`&items[from]`)
   внутри представления; весь остальной код индексирует через `operator[]`.
4. Условная компиляция платформы — `ComPortNative.hpp` (`#if defined(_WIN32)
   … #else … #endif`), только для build configuration.

## Что не проверено

Проверено только на виртуальном устройстве в тестах. На реальном I-7565-CPM
нужно подтвердить:

1. **Обязательность кадра отмены** после каждой команды и при статусе `'('`.
   Оригинал шлёт его всегда; здесь включён по умолчанию
   (`LinkOptions::cancelAfterSend`, `cancelOnProcessing`). Если прошивка его не
   требует — отключить.
2. **Обязательность keep-alive** `':' 01 40` каждые ~5 мс и его минимальный
   период (`LinkOptions::keepAlive`, `keepAlivePeriod`). Пока включён — `poll()`
   нужно вызывать не реже этого периода; срок подсказывает `Master::pollDueIn()`.
3. **Порядок байтов `PDOWrite_Fast`**: `protocol.md` говорит `DLen, Offset`,
   реконструкция — `Offset, DLen`. Здесь принят вариант реконструкции
   (`Pdo::writeFast`); сверьте по трафику утилиты `CPMUtility`.
4. **Разметка события `WriteSdo`** (байт 0x04): индекс считается `LE16` со
   смещения 1 поля — по описанию в `protocol.md`, не по дампу реального устройства.
5. **Статусы устройства**: значения, отличные от 0 и `'('`, передаются как есть.
