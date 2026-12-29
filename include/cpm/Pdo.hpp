#ifndef CPM_PDO_HPP
#define CPM_PDO_HPP

//=========================================================================//
// PDO (УРОВЕНЬ 4)                                                          //
//=========================================================================//
// Лёгкий дескриптор процесса данных по COB-ID. Создаётся Master::pdo().
// Данные PDO устройство хранит у себя: readLast()/remote() читают последний
// образ (remote() — после RTR).

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Link.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

class Pdo {
 public:
  Pdo(Master &master, CobId cobId);

  CobId id() const {
    return cob;
  }

  // Последние данные PDO (класс 0x38). Пока PDO не приходил — Error::NoData.
  Request &readLast();  // результат — request.get(Bytes &)

  // Записать data по смещению offset в образ PDO (класс 0x30) с подтверждением.
  Request &write(DataView data, std::uint8_t offset = 0);

  // То же без подтверждения (бывший PDOWrite_Fast): false — ошибка записи.
  bool writeFast(DataView data, std::uint8_t offset = 0);

  // RTR-запрос: устройство шлёт запрос и возвращает ответ PDO (класс 0x31).
  Request &remote();  // результат — request.get(Bytes &)

  // RTR-запрос без ожидания ответа (бывший PDORemote_Fast).
  bool remoteFast();

  // Параметры передачи PDO в устройстве.
  Request &setTxType(std::uint8_t txType);      // класс 0x35
  Request &setEventTimer(milliseconds timer);   // класс 0x36
  Request &setInhibitTime(milliseconds time);   // класс 0x3A
  Request &setUsedEntries(std::uint8_t entry);  // класс 0x34
  Request &changeId(CobId newId);               // класс 0x32 (ответ адресуется новому COB-ID)

  // Описание PDO: номер, направление, тип передачи, event timer, mapping (класс 0x37).
  Request &info();  // результат — request.get(PdoMapping &); cobId — из запроса

 private:
  Master &master;
  CobId cob;
};

// Данные одного PDO из ответа Cmd::GetMultiPdoData.
struct PdoData {
  CobId cobId{0};
  std::uint8_t isNew = 0;
  FixedArray<std::uint8_t, kPdoDataMax> data;
};

// Запрос Master::readPdos: cobIds заполняет вызывающий (до kMaxPdosPerRead),
// results — request.get(io) после готовности.
struct PdoRead {
  FixedArray<CobId, kMaxPdosPerRead> cobIds;
  FixedArray<PdoData, kMaxPdosPerRead> results;
};

}  // namespace cpm

#endif  // CPM_PDO_HPP
