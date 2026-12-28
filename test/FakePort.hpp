#ifndef CPM_TEST_FAKEPORT_HPP
#define CPM_TEST_FAKEPORT_HPP

//=========================================================================//
// ТЕСТОВЫЕ ДВОЙНИКИ: порт, устройство, время                               //
//=========================================================================//
// FakePort  — SerialPort с буферами «в обе стороны»; каждая запись
//             запоминается отдельно, чтобы устройство видело кадры.
// FakeDevice — упрощённая прошивка I-7565-CPM: отвечает на рукопожатие,
//             команды (статусом по таблице или обработчиком), запоминает
//             отмены, keep-alive и запросы следующего сегмента.
// FakeClock — время двигает тест.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "cpm/ByteOrder.hpp"
#include "cpm/Clock.hpp"
#include "cpm/SerialPort.hpp"
#include "cpm/Types.hpp"

namespace cpm {
namespace test {

using Bytes = std::vector<uint8_t>;

class FakeClock : public Clock {
 public:
  uint32_t ms = 0;
  std::function<void()> onSleep;  // «за время паузы» устройство успевает ответить
  uint32_t nowMs() override {
    return ms;
  }
  void sleepFor(milliseconds d) override {
    ms += static_cast<uint32_t>(d.count());
    if (onSleep)
      onSleep();
  }
};

class FakePort : public SerialPort {
 public:
  bool openFlag = false;
  bool failWrite = false;
  Bytes toRead;               // устройство -> PC
  std::vector<Bytes> writes;  // каждая запись библиотеки отдельным элементом
  size_t readChunk = 512;     // максимум байт за одно read()

  Error open(const std::string &, uint32_t) override {
    openFlag = true;
    return Error::None;
  }
  void close() override {
    openFlag = false;
  }
  bool isOpen() const override {
    return openFlag;
  }
  bool write(const uint8_t *data, size_t len) override {
    writes.emplace_back(data, data + len);
    return !failWrite;
  }
  size_t read(uint8_t *dst, size_t cap) override {
    size_t k = toRead.size() < cap ? toRead.size() : cap;
    if (k > readChunk)
      k = readChunk;
    for (size_t i = 0; i < k; i++)
      dst[i] = toRead[i];
    toRead.erase(toRead.begin(), toRead.begin() + static_cast<std::ptrdiff_t>(k));
    return k;
  }

  void feed(const Bytes &bytes) {
    toRead.insert(toRead.end(), bytes.begin(), bytes.end());
  }
  // Всё, записанное с момента прошлого вызова, одним буфером.
  Bytes takeWritten() {
    Bytes all;
    for (const auto &w : writes)
      all.insert(all.end(), w.begin(), w.end());
    writes.clear();
    return all;
  }
};

// --- Кадры -----------------------------------------------------------------
inline Bytes frame(Bytes payload) {
  Bytes f;
  f.reserve(payload.size() + 2);
  f.push_back(0x3A);
  f.push_back(static_cast<uint8_t>(payload.size()));
  f.insert(f.end(), payload.begin(), payload.end());
  return f;
}

inline bool isCob(uint8_t cls) {
  return cls >= 0x30 && cls <= 0x3A;
}

// Полезная нагрузка кадра-статуса {cls|0x80, id[, id_hi], x, status}.
inline Bytes statusPayload(uint8_t cls, uint16_t id, uint8_t status) {
  Bytes p{static_cast<uint8_t>(cls | 0x80), static_cast<uint8_t>(id)};
  if (isCob(cls))
    p.push_back(static_cast<uint8_t>(id >> 8));
  p.push_back(0x00);
  p.push_back(status);
  return p;
}

inline Bytes statusFrame(uint8_t cls, uint16_t id, uint8_t status) {
  return frame(statusPayload(cls, id, status));
}

// Полезная нагрузка кадра-данных {cls, id[, id_hi], x, data}.
inline Bytes dataPayload(uint8_t cls, uint16_t id, const Bytes &data) {
  Bytes p{cls, static_cast<uint8_t>(id)};
  if (isCob(cls))
    p.push_back(static_cast<uint8_t>(id >> 8));
  p.push_back(0x00);
  p.insert(p.end(), data.begin(), data.end());
  return p;
}

inline Bytes dataFrame(uint8_t cls, uint16_t id, const Bytes &data) {
  return frame(dataPayload(cls, id, data));
}

// Разобрать поток на полезные нагрузки кадров; неполный хвост игнорируется.
inline std::vector<Bytes> parseFrames(const Bytes &bytes) {
  std::vector<Bytes> out;
  size_t i = 0;
  while (i + 1 < bytes.size()) {
    if (bytes[i] != 0x3A) {
      i++;
      continue;
    }
    const size_t len = bytes[i + 1];
    if (i + 2 + len > bytes.size())
      break;
    out.emplace_back(bytes.begin() + static_cast<std::ptrdiff_t>(i + 2),
                     bytes.begin() + static_cast<std::ptrdiff_t>(i + 2 + len));
    i += 2 + len;
  }
  return out;
}

// Виртуальное устройство.
class FakeDevice {
 public:
  // Обработчик команды: возвращает полезные нагрузки кадров-ответов.
  using Handler = std::function<std::vector<Bytes>(const Bytes &cmd)>;

  std::vector<Bytes> commands;  // полезные нагрузки всех команд
  std::vector<Bytes> cancels;   // кадры отмены {0x60, cls, id}
  std::vector<Bytes> segNexts;  // {0x22, node}
  std::vector<Bytes> raw;       // всё остальное (keep-alive, shutdown)
  bool answer = true;           // false — устройство молчит
  int handshakes = 0;

  explicit FakeDevice(FakePort &port) : port_(port) {
  }

  void setStatus(uint8_t cls, uint8_t status) {
    status_[cls] = status;
  }

  void on(uint8_t cls, Handler h) {
    handler_[cls] = std::move(h);
  }

  // Ответ на запрос следующего сегмента SDO ({0x22, node}): полезные нагрузки.
  void onSegNext(Handler h) {
    segNext_ = std::move(h);
  }

  // Обработать всё, что библиотека записала в порт с прошлого вызова.
  void step() {
    const Bytes w = port_.takeWritten();
    rx_.insert(rx_.end(), w.begin(), w.end());

    // Рукопожатие — единственные байты не в формате кадров.
    if (!rx_.empty() && rx_[0] == '$') {
      handshakes++;
      port_.feed(Bytes{'!', '0', '0', '7', '5', '6', '5', 'C', 'P', 'M', '\r', '\n'});
      rx_.clear();
    }

    size_t consumed = 0;
    for (const Bytes &p : parseFrames(rx_)) {
      handle(p);
      consumed += 2 + p.size();
    }
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(consumed));
  }

  size_t count(uint8_t cls) const {
    size_t n = 0;
    for (const auto &p : commands)
      n += (!p.empty() && p[0] == cls) ? 1 : 0;
    return n;
  }

  // Последняя команда класса (nullptr — не было).
  const Bytes *last(uint8_t cls) const {
    for (auto it = commands.rbegin(); it != commands.rend(); ++it)
      if (!it->empty() && (*it)[0] == cls)
        return &*it;
    return nullptr;
  }

  // id команды: байт узла или LE16 COB-ID.
  static uint16_t idOf(const Bytes &cmd) {
    if (cmd.size() < 2)
      return 0;
    return isCob(cmd[0]) ? static_cast<uint16_t>(cmd[1] | (cmd[2] << 8)) : cmd[1];
  }

 private:
  void handle(const Bytes &p) {
    if (p.empty())
      return;
    if (p[0] == 0x60) {  // отмена
      cancels.push_back(p);
      return;
    }
    if (p[0] == 0x22) {  // следующий сегмент SDO
      segNexts.push_back(p);
      if (segNext_ && answer)
        for (const Bytes &resp : segNext_(p))
          port_.feed(frame(resp));
      return;
    }
    if (p[0] == 0x40 || p[0] == 0x03) {  // keep-alive, shutdown
      raw.push_back(p);
      return;
    }
    commands.push_back(p);
    if (!answer)
      return;
    const uint8_t cls = p[0];
    const uint16_t id = idOf(p);
    if (handler_[cls]) {
      for (const Bytes &resp : handler_[cls](p))
        port_.feed(frame(resp));
      return;
    }
    port_.feed(statusFrame(cls, id, status_[cls]));
  }

  FakePort &port_;
  Bytes rx_;
  uint8_t status_[256] = {};
  Handler handler_[256];
  Handler segNext_;
};

}  // namespace test
}  // namespace cpm

#endif  // CPM_TEST_FAKEPORT_HPP
