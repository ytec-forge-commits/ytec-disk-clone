#include "ytec/bootrepair/winre_diagnostic.h"
#include <cstddef>
#include <cstdint>
#include <string_view>

// The production parser is compiled in a separate instrumented twin. This
// harness never links the native diagnostic/process/image-probe implementation.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,std::size_t size) {
  if(size>65537U) {return 0;}
  static_cast<void>(ytec::bootrepair::parse_reagentc_enablement(
      std::string_view(reinterpret_cast<const char*>(data),size)));
  return 0;
}
