#include "esp_bcd_tree.h"
#include "../Fixtures/esp_bcd_hive_fixture.h"

#include <cstdlib>

namespace {
void inspect(std::span<const std::byte> bytes) {
  using namespace ytec::vssrequester::detail;
  EspBcdTree tree(*std::pmr::new_delete_resource());
  const auto active = [](void*) noexcept { return true; };
  if (parse_esp_bcd_hive(bytes, tree, active, nullptr) &&
      (tree.key_count() == 0 || !tree.same_content(tree, active, nullptr))) {
    std::abort();
  }
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0) return 0;
  inspect(std::as_bytes(std::span(data, size)));
  if (size > 192) return 0;

  bcd_fixture::Fixture fixture((data[0] & 1) == 0 ? "li" : "ri", (data[0] & 2) != 0);
  // Compact mutation programs reach nested checks without shipping a real hive.
  for (std::size_t i = 1; i + 2 < size; i += 3) {
    const auto offset = (static_cast<std::size_t>(data[i]) |
        (static_cast<std::size_t>(data[i + 1]) << 8)) % fixture.b.size();
    fixture.b[offset] ^= static_cast<std::byte>(data[i + 2]);
  }
  if ((data[0] & 4) != 0) fixture.checksum();
  inspect(fixture.b);
  return 0;
}
