#include "zaima/zaima.h"

extern "C" const char* zaima_get_version(void) {
  return ZAIMA_VERSION_STRING;
}

extern "C" const char* zaima_status_string(ZaimaStatus status) {
  switch (status) {
    case ZAIMA_OK:
      return "ok";
    case ZAIMA_ERR_INVALID_ARG:
      return "invalid argument";
    case ZAIMA_ERR_UNSUPPORTED:
      return "unsupported";
    case ZAIMA_ERR_OUT_OF_MEMORY:
      return "out of memory";
    case ZAIMA_ERR_IO:
      return "i/o error";
    case ZAIMA_ERR_BACKEND:
      return "backend error";
    case ZAIMA_ERR_INTERNAL:
      return "internal error";
    case ZAIMA_ERR_CANCELLED:
      return "cancelled";
    case ZAIMA_ERR_ENGINE:
      return "engine error";
  }
  return "unknown status";
}
