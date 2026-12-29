#ifndef CPM_EDSSEQUENCE_HPP
#define CPM_EDSSEQUENCE_HPP

//=========================================================================//
// НАСТРОЙКА УЗЛА ПО EDS — ЦЕПОЧКА КОМАНД                                   //
//=========================================================================//
// AddNode -> NMT Start -> SYNC COB-ID -> EMCY COB-ID -> RPDO [1400+i] ->
// TPDO [1800+i] -> InstallPdoList для каждого. Ошибка любого шага —
// результат всей цепочки. Поток и «липкий» статус оригинального EDS_Load не
// нужны. Шаги читают EDS по мере необходимости; eds должен жить до
// завершения цепочки.

#include "cpm/Eds.hpp"
#include "cpm/Sequence.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

class EdsSequence : public Sequence {
 public:
  explicit EdsSequence(Link &link);

  // Запустить цепочку. nullptr — пул канала занят или цепочка уже идёт
  // (проверки аргументов и состояние мастера — в Master::configureFromEds).
  Request *start(Master &master, NodeId node, const EdsFile &eds, milliseconds delay, milliseconds responseTimeout);

 protected:
  bool next(Step &step) override final;

 private:
  enum class StepNo : std::uint8_t {
    AddNode,
    NmtStart,
    Sync,
    Emcy,
    Rpdo,
    Tpdo,
    Done
  };

  // PDO из EDS для направления dir: RPDO — [1400+i], TPDO — [1800+i].
  void pdoStep(PdoDirection dir, Step &step);

  Master *master = nullptr;
  const EdsFile *eds = nullptr;
  NodeId node{0};
  milliseconds delay{0};
  milliseconds responseTimeout{0};
  StepNo stepNo = StepNo::AddNode;
  std::uint16_t pdoIndex = 0;  // i в [1400+i] / [1800+i]
};

}  // namespace cpm

#endif  // CPM_EDSSEQUENCE_HPP
