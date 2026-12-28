//=========================================================================//
// ОШИБКИ БИБЛИОТЕКИ (реализация)                                           //
//=========================================================================//

#include "cpm/Error.hpp"

namespace cpm {

const char *toString(Error e) {
  switch (e) {
    case Error::None:
      return "None";
    case Error::Timeout:
      return "Timeout";
    case Error::SendFailed:
      return "SendFailed";
    case Error::PortClosed:
      return "PortClosed";
    case Error::OpenFailed:
      return "OpenFailed";
    case Error::Cancelled:
      return "Cancelled";
    case Error::PoolExhausted:
      return "PoolExhausted";
    case Error::Busy:
      return "Busy";
    case Error::HandshakeFailed:
      return "HandshakeFailed";
    case Error::NotStarted:
      return "NotStarted";
    case Error::InvalidArgument:
      return "InvalidArgument";
    case Error::Aborted:
      return "Aborted";
    case Error::NoData:
      return "NoData";
    case Error::BadReply:
      return "BadReply";
    case Error::LimitExceeded:
      return "LimitExceeded";
  }
  return "?";
}

}  // namespace cpm
