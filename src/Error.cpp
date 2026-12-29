//=========================================================================//
// ОШИБКИ БИБЛИОТЕКИ (реализация)                                           //
//=========================================================================//

#include "cpm/Error.hpp"

namespace cpm {

const char *toString(Error e) {
  const char *result = "?";
  switch (e) {
    case Error::None:
      result = "None";
      break;
    case Error::Timeout:
      result = "Timeout";
      break;
    case Error::SendFailed:
      result = "SendFailed";
      break;
    case Error::PortClosed:
      result = "PortClosed";
      break;
    case Error::OpenFailed:
      result = "OpenFailed";
      break;
    case Error::Cancelled:
      result = "Cancelled";
      break;
    case Error::PoolExhausted:
      result = "PoolExhausted";
      break;
    case Error::Busy:
      result = "Busy";
      break;
    case Error::HandshakeFailed:
      result = "HandshakeFailed";
      break;
    case Error::NotStarted:
      result = "NotStarted";
      break;
    case Error::InvalidArgument:
      result = "InvalidArgument";
      break;
    case Error::Aborted:
      result = "Aborted";
      break;
    case Error::NoData:
      result = "NoData";
      break;
    case Error::BadReply:
      result = "BadReply";
      break;
    case Error::LimitExceeded:
      result = "LimitExceeded";
      break;
    default:
      break;  // все значения перечисления перечислены выше
  }
  return result;
}

}  // namespace cpm
