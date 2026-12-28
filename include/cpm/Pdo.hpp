#ifndef CPM_PDO_HPP
#define CPM_PDO_HPP

//=========================================================================//
// PDO (УРОВЕНЬ 4)                                                          //
//=========================================================================//
// Лёгкий дескриптор процесса данных по COB-ID. Создаётся Master::pdo().
// Данные PDO устройство хранит у себя: readLast()/read() читают последний
// образ, remote() просит устройство отправить RTR и дождаться ответа.

#include "cpm/Request.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

class Pdo {
 public:
  Pdo(Master &master, CobId cobId);

  CobId id() const {
    return cobId_;
  }

  // Последние данные PDO (класс 0x38). Пока PDO не приходил — Error::NoData.
  Request &readLast(Bytes &out);

  // Записать data по смещению offset в образ PDO (класс 0x30) с подтверждением.
  Request &write(const Bytes &data, uint8_t offset = 0);

  // То же без подтверждения (бывший PDOWrite_Fast): false — ошибка записи.
  bool writeFast(const Bytes &data, uint8_t offset = 0);

  // RTR-запрос: устройство шлёт запрос и возвращает ответ PDO (класс 0x31).
  Request &remote(Bytes &out);

  // RTR-запрос без ожидания ответа (бывший PDORemote_Fast).
  bool remoteFast();

  // Параметры передачи PDO в устройстве.
  Request &setTxType(uint8_t txType);          // класс 0x35
  Request &setEventTimer(milliseconds timer);  // класс 0x36
  Request &setInhibitTime(milliseconds time);  // класс 0x3A
  Request &setUsedEntries(uint8_t entry);      // класс 0x34
  Request &changeId(CobId newId);              // класс 0x32 (ответ адресуется новому COB-ID)

  // Описание PDO: номер, направление, тип передачи, event timer, mapping (класс 0x37).
  Request &info(PdoMapping &out);

 private:
  Master &master_;
  CobId cobId_;
};

// Одна строка ответа Cmd::GetMultiPdoData.
struct PdoData {
  CobId cobId;
  uint8_t isNew = 0;
  Bytes data;
};

}  // namespace cpm

#endif  // CPM_PDO_HPP
