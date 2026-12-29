//=========================================================================//
// ИСХОДЯЩИЙ КАДР (реализация)                                              //
//=========================================================================//

#include "cpm/Frame.hpp"

namespace cpm {

namespace {

constexpr std::uint8_t kCancelTag = 0x60;

std::uint8_t lowByte(std::uint16_t v) {
  return static_cast<std::uint8_t>(v);
}

std::uint8_t highByte(std::uint16_t v) {
  return static_cast<std::uint8_t>(v >> 8u);
}

}  // namespace

bool Frame::payload(Bytes &out, DataView data) {
  const bool fits = data.size() <= kFramePayloadMax;
  if (fits) {
    out.push_back(kMark);
    out.push_back(static_cast<std::uint8_t>(data.size()));
    for (std::size_t i = 0; i < data.size(); i++) {
      out.push_back(data[i]);
    }
  }
  return fits;
}

bool Frame::command(Bytes &out, std::uint8_t cls, IdKind idKind, std::uint16_t id, DataView params) {
  const std::size_t idBytes = static_cast<std::size_t>(idKind);
  const bool fits = params.size() + idBytes + 1 <= kFramePayloadMax;
  if (fits) {
    out.push_back(kMark);
    out.push_back(static_cast<std::uint8_t>(params.size() + idBytes + 1));
    out.push_back(cls);
    if (idBytes >= 1) {
      out.push_back(lowByte(id));
    }
    if (idBytes >= 2) {
      out.push_back(highByte(id));
    }
    for (std::size_t i = 0; i < params.size(); i++) {
      out.push_back(params[i]);
    }
  }
  return fits;
}

void Frame::tagOnly(Bytes &out, std::uint8_t tag) {
  Bytes one;
  one.push_back(tag);
  static_cast<void>(payload(out, DataView(one)));
}

void Frame::cancel(Bytes &out, std::uint8_t cls, IdKind idKind, std::uint16_t id) {
  // Форма отмены определяется классом, а не id команды: у COB-ID-классов она
  // всегда 4-байтная (DynamicPDO 0x33 идёт в кадре с node-id, отменяется по COB-ID).
  const bool cob = idKind == IdKind::Cob || isCobClass(cls);
  out.push_back(kMark);
  out.push_back(static_cast<std::uint8_t>(cob ? 4 : 3));
  out.push_back(kCancelTag);
  out.push_back(cls);
  out.push_back(lowByte(id));
  if (cob) {
    out.push_back(highByte(id));
  }
}

}  // namespace cpm
