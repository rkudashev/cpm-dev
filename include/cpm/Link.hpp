#ifndef CPM_LINK_HPP
#define CPM_LINK_HPP

//=========================================================================//
// КАНАЛ ЗАПРОС-ОТВЕТ (УРОВЕНЬ 2)                                           //
//=========================================================================//
// Единственное место, где ходит время: poll() читает порт, собирает кадры,
// раскладывает ответы по запросам, порождает события, шлёт keep-alive и
// запрос следующего сегмента SDO, закрывает просроченные запросы. Внутренних
// потоков нет — poll() вызывает владелец (Master::poll).
//
// Сопоставление ответа запросу: по классу команды; если по этому классу
// несколько запросов в полёте — по id (node-id или COB-ID). Когда запрос
// один, id ответа не проверяется (так уходят особенности оригинала с
// командами 0x05/0x07, у которых запись адресовалась по node-id мастера).
//
// Два служебных кадра, обязательность которых для прошивки не проверена,
// управляются LinkOptions и по умолчанию повторяют оригинал.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "cpm/Clock.hpp"
#include "cpm/Event.hpp"
#include "cpm/FrameReader.hpp"
#include "cpm/Request.hpp"
#include "cpm/SerialPort.hpp"

namespace cpm {

struct LinkOptions {
  // Кадр отмены сразу после каждой команды (оригинал шлёт всегда).
  bool cancelAfterSend = true;
  // Кадр отмены, когда устройство ответило статусом 0x28 «выполняю».
  bool cancelOnProcessing = true;
  // Keep-alive ':' 01 40 каждые keepAlivePeriod (включается Master::start).
  bool keepAlive = true;
  milliseconds keepAlivePeriod{5};
  // Таймаут ожидания ответа, считается от отправки.
  milliseconds timeout{1000};
  // Лимит сегментированного SDO-ответа, байт.
  uint32_t maxSegmentedSize = 16u * 1024u * 1024u;
};

class Link {
 public:
  // poolSize — число дескрипторов запросов (одновременно в полёте и
  // неосвобождённых).
  explicit Link(SerialPort &port, Clock &clock, size_t poolSize = 16, LinkOptions options = LinkOptions{});

  Link(const Link &) = delete;
  Link &operator=(const Link &) = delete;

  // matchId = id в кадре: сопоставление ответа и кадр отмены идут по нему.
  static constexpr uint16_t kMatchFrameId = 0xFFFF;

  // Отправить команду {':', LEN, cls, id, params} и занять дескриптор.
  // При ошибке записи или исчерпанном пуле возвращается уже готовый запрос с
  // соответствующей error(). Не блокирует. matchId отличает id сопоставления
  // от id в кадре (нужно, когда класс COB-ID-овый, а в кадр идёт node-id).
  Request &send(Cmd cmd, IdKind idKind, uint16_t id, const Bytes &params = {}, uint16_t matchId = kMatchFrameId);

  // Записать кадр целиком (без записи ожидания): рукопожатие, 0x03, 0x60...
  bool writeRaw(const uint8_t *data, size_t len);
  bool writeRaw(const Bytes &frame);

  // Один шаг обмена. Возвращает число событий, переданных в EventSink.
  // Читать порт и разбирать ответы — здесь; вызвать не реже keepAlivePeriod.
  size_t poll();

  void setEventSink(EventSink sink);
  void setKeepAliveEnabled(bool enabled);
  bool keepAliveEnabled() const;

  // Число запросов в состоянии Pending.
  size_t pendingCount() const;

  // Завершить все запросы с ошибкой (закрытие порта, shutdown).
  void abortAll(Error error);

  // Запрос «извне протокола»: Pending без команды, таймаута и сопоставления.
  // Используется составными операциями (configureFromEds). nullptr — пул занят.
  Request *begin();

  // Завершить запрос begin() с кодом ошибки и/или статусом устройства.
  void complete(Request &r, Error error, uint8_t status = 0);

  // Уже завершённый запрос с ошибкой — ответ, когда команду отправить нельзя.
  Request &reject(Error error, Cmd cmd = Cmd::Shutdown);

  // Кадр отмены для класса/идентификатора. false — у класса нет кадра отмены.
  static bool buildCancelFrame(Bytes &out, uint8_t cls, IdKind idKind, uint16_t id);

  // Время и порт для рукопожатия (Master::start) — мимо сборщика кадров.
  uint32_t clockNow();
  size_t readRaw(uint8_t *dst, size_t cap);
  void sleepFor(milliseconds ms);

 private:
  friend class Request;

  void onFrame(uint16_t len, const uint8_t *payload);
  void onSegmentedSdo(Request &r, uint16_t len, const uint8_t *payload);
  void specialize(Request &r, uint8_t base, const uint8_t *body, size_t n);
  void handleEvent(uint16_t len, const uint8_t *payload);
  void checkTimeouts();
  void finish(Request &r, uint8_t status, Error error);
  bool sendCancelFrame(const Request &r);
  size_t portReads();

  SerialPort &port_;
  Clock &clock_;
  LinkOptions options_;

  std::vector<std::unique_ptr<Request>> pool_;
  Request rejected_;  // ответ send() при исчерпанном пуле / ошибке записи
  size_t pendingCount_ = 0;

  FrameReader reader_;
  EventSink eventSink_;
  size_t eventsDelivered_ = 0;

  bool keepAliveEnabled_ = false;
  uint32_t lastKeepAliveMs_ = 0;
  bool polling_ = false;  // повторный вход в poll() из колбэка
};

}  // namespace cpm

#endif  // CPM_LINK_HPP
