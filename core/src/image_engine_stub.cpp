#include "image_engine.hpp"

namespace zaima::engine {

ZaimaStatus process_image(const ZaimaJob&, ZaimaProgressCallback, void*, const eco::Settings&) {
  return ZAIMA_ERR_UNSUPPORTED;
}

}  // namespace zaima::engine
