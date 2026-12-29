//=========================================================================//
// РАЗБОР ОТВЕТОВ (реализация)                                              //
//=========================================================================//
// Каждая функция проверяет длину тела до первой записи в out: false — out
// не тронут. Границы полей — по таблице команд (protocol.md §4).

#include "cpm/Decode.hpp"

#include "cpm/ByteOrder.hpp"

namespace cpm {

namespace {

constexpr std::size_t kNodeMaskBytes = 16;
constexpr std::size_t kEmcyDataLen = 8;
constexpr std::size_t kPdoInfoHeader = 7;

}  // namespace

bool decode(DataView d, std::uint16_t id, bool ok, std::uint8_t &out) {
  const bool fits = ok && !d.empty();
  if (fits) {
    out = d[0];
  }
  static_cast<void>(id);
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, std::uint16_t &out) {
  const bool fits = ok && d.size() >= 2;
  if (fits) {
    out = getLe16(d, 0);
  }
  static_cast<void>(id);
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, CobId &out) {
  const bool fits = ok && d.size() >= 2;
  if (fits) {
    out = CobId{getLe16(d, 0)};
  }
  static_cast<void>(id);
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, NmtState &out) {
  const bool fits = ok && !d.empty();
  if (fits) {
    out = static_cast<NmtState>(d[0]);
  }
  static_cast<void>(id);
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, EmcyEvent &out) {
  const bool fits = ok;
  if (fits) {
    // Link уже снял флаг IsNew: d — 8 байт EMCY (короткое тело — сколько есть).
    out.node = NodeId{static_cast<std::uint8_t>(id)};
    const std::size_t n = d.size() < kEmcyDataLen ? d.size() : kEmcyDataLen;
    for (std::size_t i = 0; i < n; i++) {
      out.data[i] = d[i];
    }
  }
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, NodeList &out) {
  const bool fits = ok && d.size() >= kNodeMaskBytes;
  if (fits) {
    // Бит i байта b = узел b*8+i+1.
    out.clear();
    for (std::size_t b = 0; b < kNodeMaskBytes; b++) {
      for (std::size_t i = 0; i < 8; i++) {
        if ((d[b] & (1u << i)) != 0) {
          out.push_back(NodeId{static_cast<std::uint8_t>(b * 8 + i + 1)});
        }
      }
    }
  }
  static_cast<void>(id);
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, PdoIdList &out) {
  const bool fits = ok;
  if (fits) {
    out.clear();
    const std::size_t count = d.size() / 2;
    for (std::size_t i = 0; i < count; i++) {
      out.push_back(CobId{getLe16(d, i * 2)});
    }
  }
  static_cast<void>(id);
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, Bytes &out) {
  static_cast<void>(id);
  return ok && assignView(out, d);
}

bool decode(DataView d, std::uint16_t id, bool ok, SdoData &out) {
  static_cast<void>(id);
  return ok && assignView(out, d);
}

bool decode(DataView d, std::uint16_t id, bool ok, PdoMapping &out) {
  const std::size_t cnt = ok && d.size() >= kPdoInfoHeader ? d[6] : 0;
  const bool fits = ok && d.size() >= kPdoInfoHeader && cnt <= out.entries.kCapacity && d.size() >= kPdoInfoHeader + cnt * 4;
  if (fits) {
    out.cobId = CobId{static_cast<std::uint16_t>(id)};
    out.number = getLe16(d, 0);
    out.direction = static_cast<PdoDirection>(d[2]);
    out.txType = d[3];
    out.eventTimer = getLe16(d, 4);
    out.entries.clear();
    for (std::size_t i = 0; i < cnt; i++) {
      out.entries.push_back(getLe32(d, kPdoInfoHeader + i * 4));
    }
  }
  return fits;
}

bool decode(DataView d, std::uint16_t id, bool ok, PdoRead &io) {
  // Ответ: [n][IsNew[n]][DLen[n]][данные...] — n = запрошенное число.
  const std::size_t n = io.cobIds.size();
  const bool fits = ok && n >= 1 && d.size() >= 1 + 2 * n;
  std::size_t off = 1 + 2 * n;
  bool complete = fits;
  // Сначала — проверить длины всех PDO, только потом писать results.
  for (std::size_t i = 0; complete && i < n; i++) {
    const std::size_t len = d[1 + n + i];
    complete = len <= kPdoDataMax && off + len <= d.size();
    off += len;
  }
  if (complete) {
    off = 1 + 2 * n;
    io.results.clear();
    for (std::size_t i = 0; i < n; i++) {
      PdoData e;
      e.cobId = io.cobIds[i];
      e.isNew = d[1 + i];
      const std::size_t len = d[1 + n + i];
      for (std::size_t j = 0; j < len; j++) {
        e.data.push_back(d[off + j]);
      }
      off += len;
      io.results.push_back(e);
    }
  }
  static_cast<void>(id);
  return complete;
}

}  // namespace cpm
