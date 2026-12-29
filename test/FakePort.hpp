#ifndef CPM_TEST_FAKEPORT_HPP
#define CPM_TEST_FAKEPORT_HPP

//=========================================================================//
// ТЕСТОВЫЕ ДВОЙНИКИ: порт, устройство, время                               //
//=========================================================================//
// FakePort  — ISerialPort с буферами «в обе стороны»; каждая запись
//             запоминается отдельно, чтобы устройство видело кадры.
// FakeDevice — упрощённая прошивка I-7565-CPM: отвечает на рукопожатие,
//             команды (статусом по таблице или обработчиком), запоминает
//             отмены, keep-alive и запросы следующего сегмента.
// FakeClock — время двигает тест.
// Всё на фиксированных буферах; обработчики — именованные функции с ctx.

#include <array>
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/ByteOrder.hpp"
#include "cpm/Config.hpp"
#include "cpm/Event.hpp"
#include "cpm/IClock.hpp"
#include "cpm/ISerialPort.hpp"
#include "cpm/Types.hpp"

namespace cpm {
namespace test {

constexpr std::size_t kWritesCapacity = 128;
constexpr std::size_t kRxCapacity = 16384;
constexpr std::size_t kCommandsCapacity = 64;
constexpr std::size_t kSmallCapacity = 128;
constexpr std::uint8_t kFrameMark = 0x3A;
constexpr std::size_t kSmallFrame = 8;

// Байтовый буфер из списка значений.
inline Bytes bytes(std::initializer_list<std::uint8_t> values) {
  Bytes b;
  for (const std::uint8_t v : values) {
    b.push_back(v);
  }
  return b;
}

template <std::size_t N>
inline void append(FixedArray<std::uint8_t, N> &dst, DataView src) {
  for (std::size_t i = 0; i < src.size(); i++) {
    dst.push_back(src[i]);
  }
}

class FakeClock : public IClock {
 public:
  std::uint32_t ms = 0;
  void (*onSleep)(void *ctx) = nullptr;  // «за время паузы» устройство успевает ответить
  void *ctx = nullptr;

  std::uint32_t nowMs() override final {
    return ms;
  }
  void sleepFor(milliseconds d) override final {
    ms += static_cast<std::uint32_t>(d.count());
    if (onSleep != nullptr) {
      onSleep(ctx);
    }
  }
};

class FakePort : public ISerialPort {
 public:
  bool openFlag = false;
  bool failWrite = false;
  FixedArray<std::uint8_t, kRxCapacity> toRead;  // устройство -> PC
  FixedArray<Bytes, kWritesCapacity> writes;  // каждая запись библиотеки отдельным элементом
  std::size_t readChunk = kPortReadBuf;  // максимум байт за одно read()

  Error open(const char *, std::uint32_t) override final {
    openFlag = true;
    return Error::None;
  }
  void close() override final {
    openFlag = false;
  }
  bool isOpen() const override final {
    return openFlag;
  }
  bool write(DataView data) override final {
    Bytes w;
    static_cast<void>(assignView(w, data));
    writes.push_back(w);
    return !failWrite;
  }
  std::size_t read(std::uint8_t *dst, std::size_t cap) override final {
    std::size_t k = toRead.size() < cap ? toRead.size() : cap;
    if (k > readChunk) {
      k = readChunk;
    }
    const std::size_t rest = toRead.size() - k;
    for (std::size_t i = 0; i < k; i++) {
      dst[i] = toRead[i];
    }
    // остаток переносится в начало
    FixedArray<std::uint8_t, kRxCapacity> keep{};
    for (std::size_t i = 0; i < rest; i++) {
      keep.push_back(toRead[k + i]);
    }
    toRead = keep;
    return k;
  }

  void feed(DataView data) {
    for (std::size_t i = 0; i < data.size(); i++) {
      toRead.push_back(data[i]);
    }
  }
};

// --- Кадры -----------------------------------------------------------------

// ':' LEN payload.
inline Bytes frameOf(DataView payload) {
  Bytes f;
  f.push_back(kFrameMark);
  f.push_back(static_cast<std::uint8_t>(payload.size()));
  append(f, payload);
  return f;
}

inline bool isCob(std::uint8_t cls) {
  return cls >= 0x30 && cls <= 0x3A;
}

// Полезная нагрузка кадра-статуса {cls|0x80, id[, id_hi], x, status}.
inline Bytes statusPayload(std::uint8_t cls, std::uint16_t id, std::uint8_t status) {
  Bytes p;
  p.push_back(static_cast<std::uint8_t>(cls | 0x80u));
  p.push_back(static_cast<std::uint8_t>(id));
  if (isCob(cls)) {
    p.push_back(static_cast<std::uint8_t>(id >> 8u));
  }
  p.push_back(0x00);
  p.push_back(status);
  return p;
}

inline Bytes statusFrame(std::uint8_t cls, std::uint16_t id, std::uint8_t status) {
  return frameOf(DataView(statusPayload(cls, id, status)));
}

// Полезная нагрузка кадра-данных {cls, id[, id_hi], x, data}.
inline Bytes dataPayload(std::uint8_t cls, std::uint16_t id, DataView data) {
  Bytes p;
  p.push_back(cls);
  p.push_back(static_cast<std::uint8_t>(id));
  if (isCob(cls)) {
    p.push_back(static_cast<std::uint8_t>(id >> 8u));
  }
  p.push_back(0x00);
  append(p, data);
  return p;
}

inline Bytes dataFrame(std::uint8_t cls, std::uint16_t id, DataView data) {
  return frameOf(DataView(dataPayload(cls, id, data)));
}

// --- Приёмники и обработчики -----------------------------------------------

// Собранные кадры сборщика (для тестов FrameReader).
struct FrameLog {
  FixedArray<Bytes, 16> frames;
};

inline void collectFrame(DataView payload, void *ctx) {
  Bytes b;
  static_cast<void>(assignView(b, payload));
  static_cast<FrameLog *>(ctx)->frames.push_back(b);
}

// Доставленные события.
struct EventLog {
  FixedArray<Event, 32> events;
};

inline void collectEvent(const Event &e, void *ctx) {
  static_cast<EventLog *>(ctx)->events.push_back(e);
}

// Обработчик команды устройства: пусть ответит кадром с полезной нагрузкой ctx.
using Handler = void (*)(FakePort &port, DataView cmd, void *ctx);

// Ответить одним кадром; ctx — const Bytes* с полезной нагрузкой ответа.
inline void replyBytes(FakePort &port, DataView, void *ctx) {
  const Bytes reply = frameOf(DataView(*static_cast<const Bytes *>(ctx)));
  port.feed(DataView(reply));
}

// Виртуальное устройство.
class FakeDevice {
 public:
  FixedArray<Bytes, kCommandsCapacity> commands;  // полезные нагрузки всех команд
  FixedArray<FixedArray<std::uint8_t, kSmallFrame>, kSmallCapacity> cancels;   // кадры отмены {0x60, cls, id}
  FixedArray<FixedArray<std::uint8_t, kSmallFrame>, kSmallCapacity> segNexts;  // {0x22, node}
  FixedArray<FixedArray<std::uint8_t, kSmallFrame>, kSmallCapacity> raw;  // всё остальное (keep-alive, shutdown)
  bool answer = true;                                                     // false — устройство молчит
  int handshakes = 0;

  explicit FakeDevice(FakePort &port) : port_(port) {
  }

  FakeDevice(const FakeDevice &) = delete;
  FakeDevice &operator=(const FakeDevice &) = delete;

  void setStatus(std::uint8_t cls, std::uint8_t status) {
    status_[cls] = status;
  }

  void on(std::uint8_t cls, Handler h, void *ctx = nullptr) {
    handler_[cls] = h;
    ctx_[cls] = ctx;
  }

  // Обработчик запроса следующего сегмента SDO ({0x22, node}).
  void onSegNext(Handler h, void *ctx = nullptr) {
    segNext_ = h;
    segNextCtx_ = ctx;
  }

  // Обработать всё, что библиотека записала в порт с прошлого вызова.
  void step() {
    for (std::size_t i = 0; i < port_.writes.size(); i++) {
      append(rx, DataView(port_.writes[i]));
    }
    port_.writes.clear();

    // Рукопожатие — единственные байты не в формате кадров.
    if (!rx.empty() && rx[0] == '$') {
      handshakes++;
      port_.feed(DataView(bytes({'!', '0', '0', '7', '5', '6', '5', 'C', 'P', 'M', '\r', '\n'})));
      rx.clear();
    } else {
      std::size_t i = 0;
      bool scanning = true;
      while (scanning) {
        while (i < rx.size() && rx[i] != kFrameMark) {
          i++;
        }
        if (i + 1 >= rx.size()) {
          scanning = false;
        } else {
          const std::size_t len = rx[i + 1];
          if (i + 2 + len > rx.size()) {
            scanning = false;  // кадр не целиком — дождаться следующей записи
          } else {
            Bytes p;
            for (std::size_t j = 0; j < len; j++) {
              p.push_back(rx[i + 2 + j]);
            }
            handle(DataView(p));
            i += 2 + len;
          }
        }
      }
      // неполный хвост остаётся в накопителе
      FixedArray<std::uint8_t, kRxCapacity> rest{};
      for (std::size_t j = i; j < rx.size(); j++) {
        rest.push_back(rx[j]);
      }
      rx = rest;
    }
  }

  std::size_t count(std::uint8_t cls) const {
    std::size_t n = 0;
    for (std::size_t i = 0; i < commands.size(); i++) {
      if (!commands[i].empty() && commands[i][0] == cls) {
        n++;
      }
    }
    return n;
  }

  // Последняя команда класса (nullptr — не было).
  const Bytes *last(std::uint8_t cls) const {
    const Bytes *result = nullptr;
    for (std::size_t i = 0; i < commands.size(); i++) {
      if (!commands[i].empty() && commands[i][0] == cls) {
        result = &commands[i];
      }
    }
    return result;
  }

  // id команды: байт узла или LE16 COB-ID.
  static std::uint16_t idOf(DataView cmd) {
    std::uint16_t id = 0;
    if (cmd.size() >= 2) {
      id = isCob(cmd[0]) ? static_cast<std::uint16_t>(cmd[1] | (cmd[2] << 8u)) : cmd[1];
    }
    return id;
  }

 private:
  void smallPush(FixedArray<FixedArray<std::uint8_t, kSmallFrame>, kSmallCapacity> &list, DataView p) {
    FixedArray<std::uint8_t, kSmallFrame> item;
    static_cast<void>(assignView(item, p));
    list.push_back(item);
  }

  void handle(DataView p) {
    if (!p.empty()) {
      if (p[0] == 0x60) {  // отмена
        smallPush(cancels, p);
      } else if (p[0] == 0x22) {  // следующий сегмент SDO
        smallPush(segNexts, p);
        if (segNext_ != nullptr && answer) {
          segNext_(port_, p, segNextCtx_);
        }
      } else if (p[0] == 0x40 || p[0] == 0x03) {  // keep-alive, shutdown
        smallPush(raw, p);
      } else {
        Bytes cmd;
        static_cast<void>(assignView(cmd, p));
        commands.push_back(cmd);
        if (answer) {
          const std::uint8_t cls = p[0];
          if (handler_[cls] != nullptr) {
            handler_[cls](port_, p, ctx_[cls]);
          } else {
            const Bytes reply = statusFrame(cls, idOf(p), status_[cls]);
            port_.feed(DataView(reply));
          }
        }
      }
    }
  }

  FakePort &port_;
  FixedArray<std::uint8_t, kRxCapacity> rx;
  std::array<std::uint8_t, 256> status_{};
  std::array<Handler, 256> handler_{};
  std::array<void *, 256> ctx_{};
  Handler segNext_ = nullptr;
  void *segNextCtx_ = nullptr;
};

}  // namespace test
}  // namespace cpm

#endif  // CPM_TEST_FAKEPORT_HPP
