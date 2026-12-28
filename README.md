# I7565CPM_lite — упрощённая библиотека CANopen-мастера I-7565-CPM

Переработанный интерфейс к устройству ICP DAS I-7565-CPM поверх его же
последовательного протокола. Вместо 78 функций исходного `I7565CPM.dll`
(и его реконструкции `../I7565CPM_reconstructed`) — три класса фасада и один
дескриптор запроса. Протокол, форматы кадров и коды команд взяты из
`../I7565CPM_reconstructed/docs/protocol.md`; поведение на реальном
устройстве **не проверялось** (см. [Что не проверено](#что-не-проверено)).

- Стандарт: C++17, без внешних зависимостей, без исключений и без внутренних потоков.
- Платформы: Windows (Win32 Comm API) и Linux (termios).
- Объём: ~2900 строк библиотеки вместе с заголовками, 71 тест.

## Содержание

- [Архитектура](#архитектура)
- [Как пользоваться](#как-пользоваться)
- [Сборка и тесты](#сборка-и-тесты)
- [Что реализовано](#что-реализовано)
- [Отличия от оригинальной библиотеки](#отличия-от-оригинальной-библиотеки)
- [Что не проверено](#что-не-проверено)

## Архитектура

```
Уровень 4   Master ── Node ── Pdo / SdoObject      фасад для пользователя
Уровень 3   Event, Request, PdoMapping, NodeId...  типы-значения
Уровень 2   Link  (FrameReader)                    запрос-ответ, события, служебные кадры
Уровень 1   SerialPort ── ComPort                  транспорт
            Clock ────── SteadyClock               монотонное время
```

| Класс | Заголовок | Роль |
|---|---|---|
| `SerialPort` | `cpm/SerialPort.hpp` | интерфейс порта: `open/close/read/write` |
| `ComPort` | `cpm/ComPort.hpp` | реализация: Windows / Linux |
| `Clock` | `cpm/Clock.hpp` | интерфейс времени (`nowMs`, `sleepFor`) |
| `SteadyClock` | `cpm/SteadyClock.hpp` | системные монотонные миллисекунды |
| `FrameReader` | `cpm/FrameReader.hpp` | сборка кадров `':' LEN payload` из потока байт |
| `Request` | `cpm/Request.hpp` | дескриптор запроса: состояние, статус, данные, `cancel()`, `release()` |
| `Link` | `cpm/Link.hpp` | `send()`, `poll()`: сопоставление ответов, таймауты, сегменты SDO, события, keep-alive |
| `Master` | `cpm/Master.hpp` | `start()`, `shutdown()`, `addNode()`, `scan()`, `sendSync()`, `configureFromEds()`, `poll()` |
| `Node` | `cpm/Node.hpp` | NMT, Heartbeat/Guarding, SDO, SYNC/EMCY COB-ID, установка PDO |
| `Pdo` | `cpm/Pdo.hpp` | чтение/запись/RTR, параметры передачи, описание PDO |
| `SdoObject` | `cpm/SdoObject.hpp` | `read()`, `write()`, `abort()` одной записи словаря |
| `EdsFile` | `cpm/Eds.hpp` | разбор EDS-файла с разворотом `$NODEID` |

`Node`, `Pdo`, `SdoObject` — лёгкие дескрипторы (ссылка на `Master` + свой id),
собственного состояния не имеют и не могут «провиснуть».

### Модель обмена

1. Пользователь вызывает метод фасада — библиотека отправляет кадр и сразу
   возвращает `Request&`.
2. Пользователь вызывает `Master::poll()` из своего цикла или таймера. Внутри
   `poll` читается порт, ответы раскладываются по запросам, порождаются
   события, отправляются keep-alive и запросы следующего сегмента SDO,
   закрываются просроченные запросы.
3. Когда `request.ready()` — читаются `ok()`, `error()`, `status()`, `data()`;
   выходной параметр метода (`out`) уже заполнен.
4. `request.release()` возвращает дескриптор в пул.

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

cpm::Request *start = master.start(cpm::NodeId{0}, cpm::BaudRate::k125k);
if (start == nullptr) { /* master.error(): HandshakeFailed / OpenFailed ... */ }

cpm::Node node = master.node(cpm::NodeId{7});
cpm::Request &added = master.addNode(node.id(), std::chrono::milliseconds{0},
                                     std::chrono::milliseconds{300});
while (!added.ready()) master.poll();            // ~раз в 1–5 мс
added.release();

std::vector<uint8_t> value;
cpm::Request &rd = node.sdo(0x1017, 0).read(value);
while (!rd.ready()) master.poll();
if (rd.ok()) { /* value — данные объекта */ } else { /* rd.error() */ }
rd.release();

master.pdo(cpm::CobId{0x205}).writeFast({1, 2, 3, 4});

master.setEventSink([](const cpm::Event &e) {
  if (auto *b = std::get_if<cpm::BootUpEvent>(&e)) { /* b->node */ }
});

master.shutdown();
port.close();
```

Полный прогон на виртуальном устройстве — `examples/demo.cpp`.

### Обработка ошибок

| Проверка | Смысл |
|---|---|
| `request.ready()` | ответ получен (или запрос завершён с ошибкой) |
| `request.ok()` | `ready()`, нет ошибки библиотеки и статус устройства 0 |
| `request.error()` | `Timeout`, `SendFailed`, `Aborted`, `NoData`, `Cancelled`... — см. `cpm/Error.hpp` |
| `request.status()` | байт статуса устройства, возвращается как есть при `error() == None` |

Значения статусов устройства в коде не определены — их следует смотреть в
руководстве к I-7565-CPM.

### Пул запросов

Дескрипторы выдаются из пула (по умолчанию 16 на `Link`). Неосвобождённый
готовый запрос держит место; когда пул исчерпан, `send()` возвращает уже
готовый запрос с `Error::PoolExhausted`. Размер задаётся третьим аргументом
конструктора `Link`.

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

Артефакты: `build/linux64/libcpm_lite.a`, `build/win64/libcpm_lite.a`,
`build/win64/{test/cpm_lite_tests.exe,examples/cpm_lite_demo.exe}`.

Подключение к своему проекту: `add_subdirectory(I7565CPM_lite)` (с
`-DCPM_LITE_TESTS=OFF`, если тесты не нужны) и `target_link_libraries(... cpm_lite)`;
заголовки лежат в `include/`, подключаются как `#include "cpm/..."`.

### Тесты

`test/` — 71 тест без железа: `FakePort` (двойник порта), `FakeDevice`
(упрощённая прошивка), `FakeClock` (время двигает тест). Формы исходящих
кадров сверены с записями трафика оригинальной DLL
(`../I7565CPM_reconstructed/test/test_runs/*/log.dev.log`).

| Файл | Что проверяет |
|---|---|
| `test_frame_reader.cpp` | сборка кадров: дробление, мусор, LEN 255, reset |
| `test_link.cpp` | кадры команд и отмен, сопоставление по id, `'('`, таймаут, SDO abort/сегменты, флаги 0xFF, события 0x40, keep-alive, пул |
| `test_master.cpp` | `start`/`shutdown`, кадры всех методов фасада, декодирование ответов, цепочка EDS |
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
| События | 0x40 | `setEventSink` → `BootUp/Emcy/NmtError/SdoRead/SdoWrite/RemotePdo/RxPdo` |
| EDS | — | `EdsFile::parse/load`, `Master::configureFromEds` |

Не реализовано (опции slave-режима и редко используемое): `RespondSdo` 0x41,
`RespondPdo` 0x42, `MasterSendBootup` 0x49, `GetCyclicSync` 0x20, `InstallPdo`
0x13, `RemovePdo` 0x14. Классы объявлены в `cpm/Types.hpp`; при необходимости
отправляются напрямую через `Link::send()`.

## Отличия от оригинальной библиотеки

| Оригинал | Здесь |
|---|---|
| `BlockMode` у 51 функции, коды `CPM_Wait`/`CPM_Processing`, повторный вызов той же функции для опроса | `Request&` + `poll()`: состояние читается у дескриптора |
| две таблицы записей ожидания (`g_pdo`, `g_sdo`, суммарно ~5 МБ на 8 слотов) | пул дескрипторов (16 × `Request`) |
| 7 очередей событий + 14 ISR + 7 геттеров | один `Event` (`std::variant`) в `EventSink` |
| RX-поток внутри DLL, ISR из чужого потока | внутренних потоков нет; всё выполняется в `poll()` вызывающего |
| ответы SDO > 1024 байт — во временный `.seg`-файл, `SDOReadFile` с несовпадающим именем | сегменты копятся в памяти, результат — один блок |
| EDS-конфигуратор: фоновый поток, «липкий» статус, путь без NUL | автомат `configureFromEds`, результат в `Request` |
| `ChangePDOID`/`PDOInhibitTime`/`MasterSendBootupMsg` всегда возвращали 13 (нет кадра отмены) | ответ ждётся как обычно; кадр отмены для этих классов не шлётся |
| `GetMultiPDOData` с `PDOCnt > 25` рассинхронизировал поток | ограничение 25 проверяется до отправки |
| геттеры EMCY/WriteSDO читали поля со смещениями | поля разбираются по маске кадра 0x40 |

## Что не проверено

Проверено только на виртуальном устройстве в тестах. На реальном I-7565-CPM
нужно подтвердить:

1. **Обязательность кадра отмены** после каждой команды и при статусе `'('`.
   Оригинал шлёт его всегда; здесь включён по умолчанию
   (`LinkOptions::cancelAfterSend`, `cancelOnProcessing`). Если прошивка его не
   требует — отключить.
2. **Обязательность keep-alive** `':' 01 40` каждые ~5 мс и его минимальный
   период (`LinkOptions::keepAlive`, `keepAlivePeriod`). Пока включён — `poll()`
   нужно вызывать не реже этого периода.
3. **Порядок байтов `PDOWrite_Fast`**: `protocol.md` говорит `DLen, Offset`,
   реконструкция — `Offset, DLen`. Здесь принят вариант реконструкции
   (`Pdo::writeFast`); сверьте по трафику утилиты `CPMUtility`.
4. **Разметка события `WriteSdo`** (байт 0x04): индекс считается `LE16` со
   смещения 1 поля — по описанию в `protocol.md`, не по дампу реального устройства.
5. **Статусы устройства**: значения, отличные от 0 и `'('`, передаются как есть.
