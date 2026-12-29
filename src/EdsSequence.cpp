//=========================================================================//
// НАСТРОЙКА УЗЛА ПО EDS (реализация)                                        //
//=========================================================================//
// Шаг = одна команда. Каждый шаг сам переводит stepNo. Значения читаются из
// EdsFile по одному: секции связи — [base] sub1 (COB-ID), sub2 (тип передачи),
// sub5 (event timer, TPDO); mapping — [base+0x200].

#include "cpm/EdsSequence.hpp"

#include <array>

#include "cpm/ByteOrder.hpp"
#include "cpm/Master.hpp"

namespace cpm {

namespace {

constexpr std::uint16_t kEdsMaxPdoCount = 0x200;
constexpr std::uint32_t kEdsMaxCobId = 0x7FF;
constexpr std::uint32_t kEdsMaxMapping = 8;
constexpr std::size_t kNameMax = 64;
constexpr std::uint8_t kDefaultTxType = 0xFF;

constexpr std::array<char, 16> kHexDigits{{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'}};

bool edsValue(const EdsFile &eds, const char *section, const char *key, TextView &out) {
  return eds.value(viewOfCString(section, kNameMax), viewOfCString(key, kNameMax), out);
}

bool edsNumber(const EdsFile &eds, const char *section, const char *key, std::uint32_t &out) {
  return eds.number(viewOfCString(section, kNameMax), viewOfCString(key, kNameMax), out);
}

// Имя секции объекта словаря: "%04xsub%u" (например, "1400sub1").
void writeSectionName(std::array<char, 16> &name, std::uint16_t index, std::uint8_t sub) {
  std::size_t n = 0;
  for (std::int32_t shift = 12; shift >= 0; shift -= 4) {
    const std::size_t digit = static_cast<std::size_t>((index >> static_cast<std::uint32_t>(shift)) & 0xFu);
    name[n] = kHexDigits[digit];
    n++;
  }
  name[n] = 's';
  name[n + 1] = 'u';
  name[n + 2] = 'b';
  n += 3;
  const std::uint32_t value = sub;
  if (value >= 100) {
    name[n] = kHexDigits[value / 100];
    n++;
  }
  if (value >= 10) {
    name[n] = kHexDigits[(value / 10) % 10];
    n++;
  }
  name[n] = kHexDigits[value % 10];
}

bool sectionNumber(const EdsFile &eds, std::uint16_t index, std::uint8_t sub, std::uint32_t &out) {
  std::array<char, 16> name{};
  writeSectionName(name, index, sub);
  const std::size_t nameLen = 7 + (sub >= 100 ? 3 : (sub >= 10 ? 2 : 1));
  return eds.number(TextView(name.data(), nameLen), viewOfCString("DefaultValue", kNameMax), out);
}

// Один PDO из EDS. end = список закончился (секции sub1 нет); has = PDO
// ставится (COB-ID в 11 битах).
void edsPdo(const EdsFile &eds, std::uint16_t base, PdoDirection dir, PdoMapping &m, bool &end, bool &has) {
  end = false;
  has = false;
  m = PdoMapping{};
  m.direction = dir;

  std::uint32_t cobId = 0;
  if (!sectionNumber(eds, base, 1, cobId)) {
    end = true;
  } else if (cobId >= 1 && cobId <= kEdsMaxCobId) {
    m.cobId = CobId{static_cast<std::uint16_t>(cobId)};

    std::uint32_t txType = 0;
    m.txType = sectionNumber(eds, base, 2, txType) ? static_cast<std::uint8_t>(txType) : kDefaultTxType;
    if (dir == PdoDirection::Tx) {
      std::uint32_t timer = 0;
      m.eventTimer = sectionNumber(eds, base, 5, timer) ? static_cast<std::uint16_t>(timer) : 0;
    }

    const std::uint16_t mapBase = static_cast<std::uint16_t>(base + 0x200u);
    std::uint32_t count = 0;
    if (sectionNumber(eds, mapBase, 0, count) && count >= 1 && count <= kEdsMaxMapping) {
      for (std::uint32_t j = 1; j <= count; j++) {
        std::uint32_t v = 0;
        if (!sectionNumber(eds, mapBase, static_cast<std::uint8_t>(j), v)) {
          break;  // запись не разобралась — PDO ставится с тем, что есть
        }
        m.entries.push_back(v);
      }
    }
    has = true;
  }
  // иначе PDO выключен (cobId == 0) или COB-ID вне 11 бит — пропускается
}

}  // namespace

EdsSequence::EdsSequence(Link &link) : Sequence(link) {
}

Request *EdsSequence::start(Master &m, NodeId id, const EdsFile &file, milliseconds nodeDelay,
                            milliseconds nodeResponseTimeout) {
  Request *result = open();
  if (result != nullptr) {
    master = &m;
    eds = &file;
    node = id;
    delay = nodeDelay;
    responseTimeout = nodeResponseTimeout;
    stepNo = StepNo::AddNode;
    pdoIndex = 0;
  }
  return result;
}

void EdsSequence::pdoStep(PdoDirection dir, Step &step) {
  const std::uint16_t i = pdoIndex;
  const std::uint16_t base = static_cast<std::uint16_t>((dir == PdoDirection::Rx ? 0x1400u : 0x1800u) + i);
  PdoMapping m;
  bool end = false;
  bool has = false;
  edsPdo(*eds, base, dir, m, end, has);
  if (end || i + 1u >= kEdsMaxPdoCount) {  // список закончился — к следующему
    stepNo = dir == PdoDirection::Rx ? StepNo::Tpdo : StepNo::Done;
    pdoIndex = 0;
  } else {
    pdoIndex = static_cast<std::uint16_t>(i + 1u);
  }
  if (has) {
    m.number = static_cast<std::uint16_t>(i + 1u);
    step.request = master->installPdoFrame(node, m);
    step.hasRequest = true;
  }
}

bool EdsSequence::next(Step &step) {
  step = Step{};
  bool proceed = true;
  switch (stepNo) {
    case StepNo::AddNode:
      step.request = master->addNode(node, delay, responseTimeout);
      step.hasRequest = true;
      stepNo = StepNo::NmtStart;
      break;

    case StepNo::NmtStart: {
      // Секция [1000] обязательна: её нет — файл не EDS устройства.
      TextView deviceType;
      if (!edsValue(*eds, "1000", "DefaultValue", deviceType)) {
        finish(Error::InvalidArgument, 0);
        proceed = false;
      } else {
        step.request = master->node(node).nmt(NmtCommand::Start);
        step.hasRequest = true;
        stepNo = StepNo::Sync;
      }
      break;
    }

    case StepNo::Sync: {  // [1005] SYNC COB-ID -> список мастера; секция необязательна
      stepNo = StepNo::Emcy;
      TextView text;
      if (edsValue(*eds, "1005", "DefaultValue", text)) {
        std::uint32_t v = 0;
        if (!edsNumber(*eds, "1005", "DefaultValue", v)) {
          finish(Error::InvalidArgument, 0);
          proceed = false;
        } else {
          step.request = master->node(node).listSyncId(CobId{static_cast<std::uint16_t>(v)});
          step.hasRequest = true;
        }
      }
      break;
    }

    case StepNo::Emcy: {  // [1014] EMCY COB-ID -> список мастера; 0 или > 0x7FF — пропустить
      stepNo = StepNo::Rpdo;
      TextView text;
      if (edsValue(*eds, "1014", "DefaultValue", text)) {
        std::uint32_t v = 0;
        if (!edsNumber(*eds, "1014", "DefaultValue", v)) {
          finish(Error::InvalidArgument, 0);
          proceed = false;
        } else if (v >= 1 && v <= kEdsMaxCobId) {
          step.request = master->node(node).listEmcyId(CobId{static_cast<std::uint16_t>(v)});
          step.hasRequest = true;
        }
      }
      break;
    }

    case StepNo::Rpdo:  // RPDO: [1400+i], mapping [1600+i]
      pdoStep(PdoDirection::Rx, step);
      break;

    case StepNo::Tpdo:  // TPDO: [1800+i], mapping [1A00+i]
      pdoStep(PdoDirection::Tx, step);
      break;

    default:
      finish(Error::None, 0);
      proceed = false;
      break;
  }
  return proceed;
}

}  // namespace cpm
