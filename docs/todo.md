# Что не реализовано и как реализовать

Открытые пункты `I7565CPM_lite` на текущий момент: чего не хватает по
сравнению с исходной `I7565CPM.dll`, почему этого нет и как добавить.
Пункты упорядочены по важности: сначала пробелы в проверке (они важнее
новых функций), затем функции, затем необязательные надстройки.

Оценки объёма — в строках кода без тестов; все пункты, кроме № 1–3, не меняют
существующих интерфейсов.

## Содержание

- [Проверка](#проверка)
  - [1. Сверка с оригинальной DLL не автоматизирована](#1-сверка-с-оригинальной-dll-не-автоматизирована)
  - [2. Открытые вопросы к прошивке устройства](#2-открытые-вопросы-к-прошивке-устройства)
  - [3. Тесты Windows не запускаются](#3-тесты-windows-не-запускаются)
- [Функции протокола](#функции-протокола)
  - [4. Ответы slave-режима: 0x41, 0x42, 0x49](#4-ответы-slave-режима-0x41-0x42-0x49)
  - [5. GetCyclicSyncInfo: класс 0x20](#5-getcyclicsyncinfo-класс-0x20)
  - [6. InstallPDO / RemovePDO: классы 0x13, 0x14](#6-installpdo--removepdo-классы-0x13-0x14)
  - [7. Флаг IsNew у PDO и EMCY](#7-флаг-isnew-у-pdo-и-emcy)
  - [8. Ответ устройства на SDO-запись](#8-ответ-устройства-на-sdo-запись)
  - [9. AddMode = 1 и диапазон сканирования](#9-addmode--1-и-диапазон-сканирования)
  - [10. Смена таймаута во время работы](#10-смена-таймаута-во-время-работы)
- [Необязательные надстройки](#необязательные-надстройки)
  - [11. Динамическая библиотека](#11-динамическая-библиотека)
  - [12. Поток внутри библиотеки](#12-поток-внутри-библиотеки)
  - [13. Корутины поверх Request](#13-корутины-поверх-request)
  - [14. Отступления от MISRA, оставшиеся в коде](#14-отступления-от-misra-оставшиеся-в-коде)
- [Что реализовать нельзя без новых данных](#что-реализовать-нельзя-без-новых-данных)

## Проверка

### 1. Сверка с оригинальной DLL не автоматизирована

**Чего нет.** Тесты прогоняются только на виртуальном устройстве
(`FakeDevice`) и подтверждают соответствие кода тому, как автор понял
протокол. Ожидаемые байты кадров перенесены в тесты вручную из нескольких
записей трафика. Оригинальная DLL ни в одном тесте не вызывается.

**Почему важно.** Это единственный пункт, который закрывает вопрос
«повторяет ли библиотека поведение оригинала». Всё остальное — новые
возможности.

**Материал.** В `../../I7565CPM_reconstructed/test/test_runs/` лежат:

| Каталоги | Что внутри | Чем полезны |
|---|---|---|
| `*_orig` (48 каталогов, из них 8 — `r_*`) | трафик оригинальной DLL против mock-устройства: `log.dev.log` (все кадры), `log.api.log` (коды возврата и буферы) | полный набор пар «вызов API ↔ кадры» |
| `r_*_orig` (8 сценариев: `r_eds`, `r_events`, `r_info`, `r_nmt`, `r_pdo`, `r_probe`, `r_scan`, `r_sdo`) | то же на **реальном** устройстве | единственные записи ответов настоящей прошивки |

**Как сделать.** Отдельный исполняемый файл `test/differential/` и парсер
логов (формат — `test/compare.py` в реконструкции):

1. **Исходящий трафик.** Разобрать `log.dev.log`, убрать keep-alive и
   рукопожатие. Для каждого сценария написать последовательность вызовов
   `I7565CPM_lite` (та же операция в новом API), прогнать на `FakePort` с
   устройством, которое воспроизводит записанные ответы `<`, и сравнить
   кадры `>` байт в байт.
2. **Входящий трафик.** Прогнать записанные кадры `<` через `Link` и
   сравнить результат каждого запроса (`error()`, `status()`, `data()`) с
   `log.api.log`. Это проверяет разбор ответов настоящей прошивки — в том
   числе на записях `r_*_orig`.
3. Запуск — скриптом через образ `book-ocr-pdf` (как `run_all.py` в
   реконструкции), цель `sh build.sh differential`.

**Ожидаемый результат.** Известные заранее расхождения, которые сверка
должна показать (и которые нужно решить отдельно): `IsNew` (пункт 7), ответ на
SDO-запись (пункт 8), очередь boot-up после `shutdown` (сознательно не
повторяется), возврат 13 у `PDOInhibitTime` и `MasterSendBootupMsg`
(сознательно не повторяется).

Объём: ~300 строк парсера и сценариев. Существующие интерфейсы не меняет.

### 2. Открытые вопросы к прошивке устройства

**Чего нет.** Четыре допущения приняты по описанию протокола и не подтверждены
на реальном устройстве. Пока они не проверены, поведение на железе —
предположение.

| № | Допущение | Где в коде | Как проверить |
|---|---|---|---|
| а | Кадр отмены после каждой команды обязателен | `LinkOptions::cancelAfterSend` (по умолчанию `true`) | подключить устройство, отключить флаг, повторить сценарий `r_sdo`/`r_pdo`; если ответы приходят — прошивке кадр не нужен |
| б | Keep-alive каждые ~5 мс обязателен | `LinkOptions::keepAlive`, `keepAlivePeriod` | то же с `keepAlive = false`; затем подобрать минимальный период |
| в | Порядок байтов `PDOWrite_Fast`: `Offset, DLen` (вариант реконструкции) или `DLen, Offset` (`protocol.md`) | `Pdo::writeFast` → `pdoWriteParams` | снять трафик `CPMUtility` при записи PDO без подтверждения и посмотреть кадр класса 0x30 |
| г | Разметка события `WriteSdo`: индекс — `LE16` со смещения 1 поля | `Link::handleEvent`, ветка `EvtMask::WriteSdo` | дамп реального устройства в slave-режиме мастера (`r_events_orig`, если там есть бит 0x04) |

Если (а) или (б) окажутся необязательными — defaults можно изменить, и
требование «вызывать `poll()` не реже 5 мс» снимается.

Объём: только проверка на железе, код не меняется.

### 3. Тесты Windows не запускаются

**Чего нет.** `build/win64/test/cpm_lite_tests.exe` собирается, но в образе
`cpm-dev` нет wine — исполняемые файлы не запускаются. Реализация
`ComPort` для Windows (Win32 Comm API) не выполнена ни разу.

**Как сделать.**

- Краткосрочно: запустить `build/win64/test/cpm_lite_tests.exe` на хосте
  Windows (тестам нужен только стандартный runtime; собран с `libstdc++`
  статически... проверить флаги), либо поставить wine в образ.
- Основательно: один сценарий с настоящим портом — `test/real/`, как
  `scenarios_real.cpp` в реконструкции: открыть `COMn`, `start`, `scan`,
  `shutdown`. Это заодно закроет пункты 2а–2б.

Объём: ~80 строк сценария.

## Функции протокола

### 4. Ответы slave-режима: 0x41, 0x42, 0x49

**Чего нет.** Мастер, инициализированный с `Node > 0`, может сам отвечать
как CANopen-узел на чужие SDO-запросы и RTR. Входящие события при этом
разбираются и приходят в `EventSink` (`SdoReadEvent`, `SdoWriteEvent`,
`RemotePdoEvent`, `RxPdoEvent`) — не реализованы только ответы.

**Почему нет.** Отдельный сценарий использования; в первом объёме не
требовался.

**Как сделать.** Механизм уже есть: статусный кадр подтверждения
`{0xC1, id, x, status}` сопоставляется запросу по классу, поэтому хватает
обычного `Master::send` с `IdKind::None`.

| Метод | Кадр | Запись |
|---|---|---|
| `Master::respondSdo(bool isWrite, uint16_t index, uint8_t sub, DataView data)` | `':' 09 41 <cmd> <idx lo> <idx hi> <sub> <4 байта данных>` — всегда 11 байт | ожидание статуса `0xC1` |
| `Master::respondPdo(CobId, DataView data)` | `':' (4+Len) 42 <cob lo> <cob hi> <Len> <данные>` | ожидание статуса `0xC2` |
| `Master::sendBootup()` | `':' 01 49` — без ответа | `Link::writeRaw`, вернуть `bool` |

- `<cmd>`: ответ на чтение — `0x43 | ((4 - Len) << 2)` для `Len` 1..4
  (`0x4F`, `0x4B`, `0x47`, `0x43`); ответ на запись — `0x60`, данные пустые.
- Данные ответа на чтение дополняются нулями до 4 байт (в оригинале хвост
  уходил неинициализированным).
- Чтение: `Len` вне 1..4 → `Error::InvalidArgument` (в оригинале — код 36).
- PDO: `Len` 1..8.

```cpp
Request &Master::respondSdo(bool isWrite, uint16_t index, uint8_t sub, DataView data) {
  Request *result = nullptr;
  if (selfId.value == 0) {                                    // slave-режим не включён
    result = &channel.reject(Error::NotStarted, Cmd::RespondSdo);
  } else if (data.size() > 4 || (!isWrite && data.empty())) {
    result = &channel.reject(Error::InvalidArgument, Cmd::RespondSdo);
  } else {
    // params = <cmd><idx lo><idx hi><sub><4 байта данных> — 8 байт, LEN = 9
    Bytes p;
    p.push_back(static_cast<uint8_t>(isWrite ? 0x60 : 0x43 | ((4 - data.size()) << 2)));
    putLe16(p, index);
    p.push_back(sub);
    while (p.size() < 8)
      p.push_back(0);
    for (std::size_t i = 0; i < data.size(); i++)
      p[4 + i] = data[i];
    result = &send(Cmd::RespondSdo, IdKind::None, 0, DataView(p));
  }
  return *result;
}
```

Файлы: `src/Master.cpp` (+40 строк), объявления в `include/cpm/Master.hpp`.
Тесты: кадр в точности как в `slave_resp_orig/log.dev.log`; подтверждение
статусом 0 и статусом ошибки; `Len = 5` → `InvalidArgument`.

Объём: ~40 строк. Существующие интерфейсы не меняет.

### 5. GetCyclicSyncInfo: класс 0x20

**Чего нет.** Чтение состояния 5 циклических SYNC, запущенных `sendSync`.
`sendSync` есть, обратной команды нет.

**Как сделать.**

```cpp
struct CyclicSync {           // include/cpm/Types.hpp
  CobId cobId{0};
  uint16_t timerMs = 0;       // 0 — остановлен или однократно
  uint32_t times = 0;         // 0 — бесконечно
};
using CyclicSyncList = FixedArray<CyclicSync, 5>;

void onCyclicSyncInfo(Request &r, void *ctx) {              // src/Master.cpp
  const DataView d = r.data();
  if (r.ok() && d.size() >= 40) {
    CyclicSyncList &out = *static_cast<CyclicSyncList *>(ctx);
    out.clear();
    for (std::size_t i = 0; i < 5; i++) {
      CyclicSync s;
      s.cobId = CobId{getLe16(d, i * 8)};
      s.timerMs = getLe16(d, i * 8 + 2);
      s.times = getLe32(d, i * 8 + 4);
      out.push_back(s);
    }
  }
}

Request &Master::cyclicSyncInfo(CyclicSyncList &out) {
  Request &result = send(Cmd::GetCyclicSync, IdKind::None, 0);
  result.setCompletion(&onCyclicSyncInfo, &out);
  return result;
}
```

Ответ — 40 байт: 5 записей `{LE16 Cobid, LE16 Timer, LE32 Times}`.
Тест: кадр `sync_misc_orig/log.dev.log` (`3A 01 20` → `3A 2B 20 00 00 …`).

Объём: ~15 строк.

### 6. InstallPDO / RemovePDO: классы 0x13, 0x14

**Чего нет.** Регистрация PDO, при которой mapping читает само устройство
(0x13), и удаление одной mapping-записи в узле (0x14). В библиотеке
используется 0x1C (`installPdo`), где mapping задаётся явно, и 0x1D
(`removePdo`).

**Почему нет.** Поведение «устройство само читает mapping» в записях
трафика не подтверждено; 0x14 перекрывается 0x1D.

**Как сделать.** Обе команды отправляются существующим механизмом:

```cpp
Request &Node::installPdoId(CobId cobId, PdoDirection dir, uint16_t number) {   // 0x13
  Bytes p = cobParams(cobId);
  p.push_back(static_cast<uint8_t>(dir));
  putLe16(p, number);
  return master.send(Cmd::InstallPdo, IdKind::Node, self.value, DataView(p));
}

Request &Node::removePdoEntry(CobId cobId, uint8_t entry) {                      // 0x14
  Bytes p = cobParams(cobId);
  p.push_back(entry);
  return master.send(Cmd::RemovePdo, IdKind::Node, self.value, DataView(p));
}
```

Кадры: `3A 07 13 <node> <cob lo> <cob hi> <RxTx> <no lo> <no hi>`,
`3A 05 14 <node> <cob lo> <cob hi> <entry>`. Тест: `pdo_config_orig`.

Объём: ~15 строк.

### 7. Флаг IsNew у PDO и EMCY

**Чего нет.** Оригинал возвращал `IsNew` (1 — данные пришли с прошлого
чтения, 0 — старые) вместе с данными. Здесь `Link::specialize` снимает
первый байт ответа и отбрасывает его.

**Как сделать.** Сохранить снятый байт в `Request` и вернуть через
`request.flags()`:

- `Link::RequestSlot`: поле `uint8_t flags = 0`; `Request::flags() const`
  читает его; `release()` уже пересоздаёт слот (`*slot = RequestSlot{}`).
- `Link::specialize`: в ветке `hasNoDataFlag` писать `s.flags = body[0]`.
- Необязательный выходной параметр у `Pdo::readLast(out, uint8_t *isNew = nullptr)`
  и `Node::lastEmcy(out, isNew = nullptr)`.

Тест: ответ `[0x01][данные]` → `flags() == 1`, данные без первого байта.

Объём: ~15 строк.

### 8. Ответ устройства на SDO-запись

**Чего нет.** `SDOWriteData` возвращал `RDLen`/`RData` — тело ответа
устройства. Здесь для класса 0x11 `Link::specialize` очищает `data()`.

**Как сделать.** В `specialize` для `isSdoWrite` при `n > 4` оставлять
`body + 4 .. body + n` вместо очистки. Тогда `SdoObject::write` можно
дополнить параметром `Bytes *reply = nullptr`. Поведение оригинала
подтверждается сценарием `w_long` (`w_long_orig/log.api.log`: 97 и 252
байта данных в ответе).

Объём: ~10 строк.

### 9. AddMode = 1 и диапазон сканирования

**Чего нет.** `Master::addNode` всегда шлёт `AddMode = 2`; `Master::scan`
всегда сканирует 1..127.

**Как сделать.**

```cpp
enum class AddMode : uint8_t { Auto = 1, Manual = 2 };     // Types.hpp
Request &Master::addNode(NodeId id, milliseconds delay, milliseconds responseTimeout,
                         AddMode mode = AddMode::Manual);
Request &Master::scan(FixedArray<NodeId, kMaxNodeIds> &out, uint8_t first = 1, uint8_t last = 127);
```

В кадре 0x0A второй байт параметров — `AddMode`, в кадре 0x08 — `{first, last}`.
Правило оригинала: `first > last` или `last == 0` → весь диапазон.

Объём: ~10 строк.

Замечание о значении по умолчанию: в оригинале `AddNode` принимает
`ResTimeout` от вызывающего; 300 мс в `Master::addNode` выбраны мной. При
порте существующего кода передавайте то, что передавали раньше.

### 10. Смена таймаута во время работы

**Чего нет.** Таймаут задаётся один раз — `LinkOptions::timeout` при
создании `Link`. В оригинале `SetFunctionTimeout` менял его в любой момент.

**Как сделать.** `void Link::setTimeout(milliseconds)` (записывает `timeoutMs`) — простой
установщик; `checkTimeouts` на каждом опросе читает поле `timeoutMs`,
поэтому новый срок начнёт действовать для запросов, отправленных после
вызова (для уже ждущих отсчёт продолжится по старому окну). Ограничить
минимум 1 мс. Объём: ~8 строк.

## Необязательные надстройки

### 11. Динамическая библиотека

**Чего нет.** В `CMakeLists.txt` есть опция `CPM_LITE_SHARED`, но она не
проверялась. При включении библиотека соберётся со скрытой видимостью
символов и **без макроса экспорта** — наружу ничего не выйдет.

**Как сделать.** Добавить макрос в новый заголовок `cpm/Export.hpp`:

```cpp
#if defined(_WIN32)
#  if defined(CPM_LITE_EXPORTS)
#    define CPM_LITE_API __declspec(dllexport)
#  else
#    define CPM_LITE_API __declspec(dllimport)
#  endif
#else
#  if defined(CPM_LITE_EXPORTS)
#    define CPM_LITE_API __attribute__((visibility("default")))
#  else
#    define CPM_LITE_API
#  endif
#endif
```

и пометить им каждый публичный класс. Для Windows дополнительно
`target_compile_definitions(cpm_lite PRIVATE CPM_LITE_EXPORTS)`. Проверить
обе сборки и запуск примера, слинкованного с DLL.

Объём: ~20 строк плюс правка 10 заголовков. Замечание: экспортный макрос —
объектный макрос для конфигурации сборки, правилами MISRA разрешён.

### 12. Поток внутри библиотеки

**Чего нет.** Пользователь должен сам вызывать `poll()` не реже периода
keep-alive. Если это неудобно, нужен встроенный поток.

**Как сделать.** `void Master::run(std::stop_token)` на `std::jthread`:

```cpp
void Master::run(std::stop_token st) {
  while (!st.stop_requested()) {
    poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}
```

Требует C++20 (`std::jthread`, `stop_token`) — вне C++17 и вне проверенного
набора правил MISRA. Обязательное условие:
колбэки `setCompletion` и `EventSink` будут вызываться из этого потока —
нужно задокументировать. Требуется C++20; сама библиотека остаётся на C++17,
если поток оформить отдельным компонуемым заголовком `cpm/Runner.hpp`.

Объём: ~25 строк.

### 13. Корутины поверх Request

**Чего нет.** `co_await` на готовность `Request`, чтобы писать
последовательности операций линейно.

**Как сделать.** Минимальный `Task<T>` на `promise_type` без внешних
зависимостей: `co_await request` регистрирует продолжение через
`setCompletion`, `poll()` возобновляет. Требует C++20; оформить отдельным
заголовком `cpm/Async.hpp`, не трогая ядро.

Объём: ~120 строк.

### 14. Отступления от MISRA, оставшиеся в коде

Код приведён по правилам `cpp-safety-coding` (MISRA C++:2023); проверка —
сборка с `-Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Werror`,
cppcheck exhaustive, grep-скан (README, раздел «Соответствие»). Остались
четыре сознательных отступления от advisory-правил:

| Где | Что | Почему оставлено |
|---|---|---|
| `ISerialPort::read(std::uint8_t *dst, std::size_t cap)` | выходной буфер сырым указателем | транспортный интерфейс в духе `read(2)`; шаблонный метод невозможен для виртуального интерфейса |
| `ComPort::open(const char *)`, `EdsFile::load(const char *)`, `toString` | C-строки | интерфейс ОС (`CreateFileA`, `open`, `fopen`); длина ограничена `kPortNameMax`/`kPathMax` |
| `BasicView::slice` | `&items[from]` — адресная арифметика в одном месте | инкапсулирована внутри представления, остальной код индексирует через `operator[]` |
| `ComPortNative.hpp` | условная компиляция `#if defined(_WIN32) … #else … #endif` | конфигурация платформы — разрешённый случай |

Проверка номеров правил коммерческим анализатором (Helix QAC, Coverity и
т.п.) не выполнялась — его в образе `cpm-dev` нет.

## Что реализовать нельзя без новых данных

| Что | Почему |
|---|---|
| Сегментированная **запись** SDO (больше 248 байт) | в протоколе описан только сегментированный приём (`':' 02 22 node` для ответов на чтение). Как прошивка принимает большие записи — неизвестно; нужен дамп трафика утилиты при записи большого объекта |
| Значения байта статуса устройства | в коде оригинала не определены (только 0, `'('`, `0xFF`); нужны руководство к I-7565-CPM или эксперимент |
| Поведение `AddMode = 1` | из кода следует только, что байт уходит в кадре; что делает устройство в режиме «авто», не описано |

Два последних пункта — вопросы к руководству устройства, а не к коду.
