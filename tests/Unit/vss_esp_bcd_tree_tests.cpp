#include "esp_bcd_tree.h"
#include "esp_loaded_bcd.h"
#include "esp_winre_registration.h"
#include "../Fixtures/esp_bcd_hive_fixture.h"

#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

#include <array>
#include <bit>
#include <cstdlib>
#include <iostream>

using bcd_fixture::Fixture;
using bcd_fixture::put;
using ytec::vssrequester::detail::EspBcdTree;
using ytec::vssrequester::detail::parse_esp_bcd_hive;
using ytec::vssrequester::detail::esp_bcd_hivelist_matches;
using ytec::vssrequester::detail::equal_esp_bcd_observations;
using ytec::vssrequester::detail::EspLoadedBcdView;
using ytec::vssrequester::detail::EspBcdKeyStamp;

namespace {
void check(bool actual, const char* explanation) {
  if (actual) return;
  std::cerr << explanation << '\n';
  std::exit(1);
}

class AllocationAudit final : public std::pmr::memory_resource {
 public:
  std::size_t calls{};
  std::size_t fail_at{};
  std::size_t live{};

 private:
  void* do_allocate(std::size_t size, std::size_t alignment) override {
    if (++calls == fail_at) throw std::bad_alloc();
    auto* result = std::pmr::new_delete_resource()->allocate(size, alignment);
    live += size;
    return result;
  }
  void do_deallocate(void* pointer, std::size_t size, std::size_t alignment) override {
    live -= size;
    std::pmr::new_delete_resource()->deallocate(pointer, size, alignment);
  }
  bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
    return this == &other;
  }
};

constexpr auto active = [](void*) noexcept { return true; };

void expect_equal(const Fixture& fixture, std::span<const std::byte> bytes) {
  auto& memory = *std::pmr::new_delete_resource();
  EspBcdTree parsed(memory);
  check(parse_esp_bcd_hive(fixture.b, parsed, active, nullptr), "a valid complete BCD hive was refused");
  check(parsed.key_count() == 2 && parsed.value_count() == 1, "keys or values missing from the raw tree");
  EspBcdTree expected(memory);
  check(expected.add_key("empty") && expected.add_key("") &&
      expected.add_value("", "", 3, bytes) && expected.seal() &&
      parsed.same_content(expected), "empty key, default value, type or exact bytes differ");
  EspBcdTree missing_key(memory);
  check(missing_key.add_key("") && missing_key.add_value("", "", 3, bytes) &&
      missing_key.seal() && !parsed.same_content(missing_key), "a missing empty key was accepted");
  EspBcdTree changed_type(memory);
  check(changed_type.add_key("") && changed_type.add_key("empty") &&
      changed_type.add_value("", "", 4, bytes) && changed_type.seal() &&
      !parsed.same_content(changed_type), "a changed value type was accepted");
  EspBcdTree changed_payload(memory);
  std::vector<std::byte> changed(bytes.begin(), bytes.end());
  changed.back() ^= std::byte{0x80};
  check(changed_payload.add_key("") && changed_payload.add_key("empty") &&
      changed_payload.add_value("", "", 3, changed) && changed_payload.seal() &&
      !parsed.same_content(changed_payload), "a changed raw value byte was accepted");
  const auto stop = [](void*) noexcept { return false; };
  check(!parsed.same_content(expected, stop, nullptr), "a cancelled comparison reported success");
}

void refuses_invalid_hives() {
  const auto refuse = [](auto mutate, const char* explanation) {
    Fixture fixture;
    mutate(fixture);
    fixture.checksum();
    EspBcdTree parsed(*std::pmr::new_delete_resource());
    check(!parse_esp_bcd_hive(fixture.b, parsed, active, nullptr) &&
        !parsed.same_content(parsed), explanation);
  };
  refuse([](auto& f) { put(f.b, 8, 2); }, "a dirty hive was accepted");
  refuse([](auto& f) { put(f.b, 4096 + f.index + 8, f.root); }, "a cyclic key was accepted");
  refuse([](auto& f) { put(f.b, 4096 + f.index + 8, f.child + 8); }, "a mid-cell pointer was accepted");
  refuse([](auto& f) { put(f.b, 4096 + f.list + 4, f.next); }, "a free cell was accepted as a value");
  refuse([](auto& f) { put(f.b, 4096 + f.child + 20, 123); }, "a mismatched parent was accepted");
  refuse([](auto& f) { put(f.b, 4096 + f.value + 8, 0x80000005); }, "oversized inline value was accepted");
  refuse([](auto& f) { put(f.b, 4096 + f.value + 16, 6); }, "a registry link was accepted");
  refuse([](auto& f) { f.b.push_back(std::byte{}); }, "trailing bytes were accepted");
  Fixture fixture;
  fixture.b[0x1fc] ^= std::byte{1};
  EspBcdTree parsed(*std::pmr::new_delete_resource());
  check(!parse_esp_bcd_hive(fixture.b, parsed, active, nullptr), "an invalid base checksum was accepted");
}

void checks_allocation_and_cancellation() {
  const Fixture fixture("ri", true);
  AllocationAudit arena;
  AllocationAudit fallback;
  fallback.fail_at = 1;
  auto* previous = std::pmr::set_default_resource(&fallback);
  {
    EspBcdTree parsed(arena);
    check(parse_esp_bcd_hive(fixture.b, parsed, active, nullptr), "allocation audit fixture was refused");
  }
  std::pmr::set_default_resource(previous);
  check(arena.calls > 2 && arena.live == 0 && fallback.calls == 0,
        "all raw tree allocations must use the supplied resource");
  for (std::size_t ordinal = 1; ordinal <= arena.calls; ++ordinal) {
    AllocationAudit limited;
    limited.fail_at = ordinal;
    bool refused = false;
    try {
      EspBcdTree parsed(limited);
      refused = !parse_esp_bcd_hive(fixture.b, parsed, active, nullptr);
    } catch (const std::bad_alloc&) {
      refused = true;
    }
    check(refused && limited.live == 0, "a refused BCD allocation leaked or reported success");
  }
  unsigned checkpoints = 0;
  EspBcdTree parsed(arena);
  const auto cancel = [](void* context) noexcept {
    return ++*static_cast<unsigned*>(context) < 10;
  };
  check(!parse_esp_bcd_hive(fixture.b, parsed, cancel, &checkpoints) &&
      checkpoints == 10 && !parsed.same_content(parsed), "a partial tree escaped after cancellation");
}

void binds_hivelist_to_exact_esp() {
  constexpr std::wstring_view volume = L"\\Device\\HarddiskVolume3";
  constexpr wchar_t matching[] = L"\\device\\HARDDISKVOLUME3\\EFI\\Microsoft\\Boot\\BCD";
  constexpr wchar_t different_disk[] = L"\\Device\\HarddiskVolume4\\EFI\\Microsoft\\Boot\\BCD";
  constexpr wchar_t similar_prefix[] = L"\\Device\\HarddiskVolume30\\EFI\\Microsoft\\Boot\\BCD";
  constexpr wchar_t log[] = L"\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot\\BCD.LOG";
  constexpr wchar_t extra_nul[] = L"\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot\\BCD\0";
  constexpr wchar_t trailing[] = L"\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot\\BCD\0X";
  check(esp_bcd_hivelist_matches(volume, REG_SZ, matching) &&
      esp_bcd_hivelist_matches(volume, REG_SZ, extra_nul), "valid hivelist BCD binding was refused");
  check(!esp_bcd_hivelist_matches(volume, REG_EXPAND_SZ, matching) &&
      !esp_bcd_hivelist_matches(volume, REG_SZ, different_disk) &&
      !esp_bcd_hivelist_matches(volume, REG_SZ, similar_prefix) &&
      !esp_bcd_hivelist_matches(volume, REG_SZ, log) &&
      !esp_bcd_hivelist_matches(volume, REG_SZ, trailing) &&
      !esp_bcd_hivelist_matches(volume, REG_SZ, std::span(matching).first(std::size(matching) - 1)),
      "an incorrect or unterminated hivelist value was accepted");
}

void compares_two_registry_observations() {
  auto& memory = *std::pmr::new_delete_resource();
  const Fixture fixture;
  EspBcdTree disk(memory);
  check(parse_esp_bcd_hive(fixture.b, disk, active, nullptr), "comparison fixture must parse");
  const auto observe = [](EspLoadedBcdView& view) {
    const std::array value{std::byte{0x34}, std::byte{0x12}};
    check(view.tree.add_key("") && view.tree.add_key("empty") &&
        view.tree.add_value("", "", REG_BINARY, value) && view.tree.seal(),
        "observation fixture cannot be built");
    view.stamps.emplace("", EspBcdKeyStamp{.children = 1, .values = 1, .last_write = 1});
    view.stamps.emplace("empty", EspBcdKeyStamp{.last_write = 2});
  };
  EspLoadedBcdView before(memory);
  EspLoadedBcdView after(memory);
  observe(before);
  observe(after);
  check(equal_esp_bcd_observations(before, disk, after, active, nullptr),
      "identical disk content and registry observations did not match");
  auto stamp = after.stamps.find(std::string_view("empty"));
  stamp->second.last_write++;
  check(!equal_esp_bcd_observations(before, disk, after, active, nullptr),
      "changed last-write stamp of unchanged content was accepted");
  after.stamps.erase(stamp);
  check(!equal_esp_bcd_observations(before, disk, after, active, nullptr),
      "missing key stamp was accepted");
}

using ytec::vssrequester::detail::EspWinReRegistration;
using ytec::vssrequester::detail::verify_esp_winre_registration;
constexpr GUID disk{0xa1111111, 0x1111, 0x1111, {0x81, 1, 1, 1, 1, 1, 1, 1}};
constexpr GUID windows{0xb2222222, 0x2222, 0x2222, {0x82, 2, 2, 2, 2, 2, 2, 2}};
constexpr GUID recovery{0xc3333333, 0x3333, 0x3333, {0x83, 3, 3, 3, 3, 3, 3, 3}};
constexpr GUID options{0xd4444444, 0x4444, 0x4444, {0x84, 4, 4, 4, 4, 4, 4, 4}};
constexpr GUID foreign{0xe5555555, 0x5555, 0x5555, {0x85, 5, 5, 5, 5, 5, 5, 5}};
constexpr std::wstring_view recovery_id = L"{c3333333-3333-3333-8303-030303030303}";
constexpr std::wstring_view recovery_directory = LR"(\Recovery\WindowsRE)";

constexpr auto bits(GUID id) { return std::bit_cast<std::array<std::byte, 16>>(id); }

std::array<std::byte, 72> gpt_device(GUID partition) {
  std::array<std::byte, 72> bytes{};
  bytes[0] = std::byte{6};
  bytes[8] = std::byte{72};
  const auto disk_bytes = bits(disk);
  const auto part_bytes = bits(partition);
  std::copy(disk_bytes.begin(), disk_bytes.end(), bytes.begin() + 40);
  std::copy(part_bytes.begin(), part_bytes.end(), bytes.begin() + 16);
  return bytes;
}

std::array<std::byte, 88> plain_device(GUID partition) {
  std::array<std::byte, 88> bytes{};
  const auto device = gpt_device(partition);
  std::copy(device.begin(), device.end(), bytes.begin() + 16);
  return bytes;
}

std::vector<std::byte> ramdisk_device(GUID partition) {
  const std::wstring path = LR"(\Recovery\WindowsRE\Winre.wim)";
  std::vector<std::byte> bytes(140U + (path.size() + 1U) * 2U);
  const auto options_bytes = bits(options);
  const auto parent = gpt_device(partition);
  std::copy(options_bytes.begin(), options_bytes.end(), bytes.begin());
  bytes[20] = std::byte{1};
  bytes[24] = static_cast<std::byte>(bytes.size() - 16U);
  bytes[32] = std::byte{3};
  bytes[56] = std::byte{1};
  bytes[60] = static_cast<std::byte>(bytes.size() - 56U);
  bytes[64] = std::byte{5};
  std::copy(parent.begin(), parent.end(), bytes.begin() + 68);
  const auto path_bytes = std::as_bytes(std::span(path));
  std::copy(path_bytes.begin(), path_bytes.end(), bytes.begin() + 140);
  return bytes;
}

enum class Graph { consistent, foreign_osdevice, foreign_sdi, ambiguous, malformed_optional };

void make_winre_graph(EspBcdTree& tree, Graph mutation) {
  check(tree.add_key("") && tree.add_key("objects"), "WinRE object container must be built");
  const auto object = [&](std::string_view id, std::byte class_byte, std::byte role_byte) {
    const auto key = "objects\\" + std::string(id);
    const std::array type{role_byte, std::byte{}, class_byte, std::byte{0x10}};
    const std::array device_options{std::byte{}, std::byte{}, std::byte{}, std::byte{0x30}};
    check(tree.add_key(key) && tree.add_key(key + "\\description") &&
        tree.add_value(key + "\\description", "type", REG_DWORD,
            role_byte == std::byte{} ? device_options : type) &&
        tree.add_key(key + "\\elements"), "BCD object must be built");
    return key + "\\elements\\";
  };
  const auto element = [&](const std::string& prefix, const char* id, DWORD type,
                           std::span<const std::byte> bytes) {
    check(tree.add_key(prefix + id) && tree.add_value(prefix + id, "element", type, bytes),
        "BCD element must be built");
  };
  const auto text = [&](const std::string& prefix, const char* id, DWORD type,
                        std::wstring_view value, std::size_t terminators = 1) {
    std::wstring raw(value);
    raw.append(terminators, L'\0');
    element(prefix, id, type, std::as_bytes(std::span(raw)));
  };
  const auto loader = [&](const std::string& prefix, bool is_recovery) {
    text(prefix, "12000002", REG_SZ, LR"(\Windows\System32\winload.efi)");
    text(prefix, "22000002", REG_SZ, LR"(\Windows)", is_recovery ? 2 : 1);
  };
  const auto yes = std::array{std::byte{1}};
  const auto add_windows = [&](std::string_view id) {
    const auto prefix = object(id, std::byte{0x20}, std::byte{3});
    loader(prefix, false);
    element(prefix, "11000001", REG_BINARY, plain_device(windows));
    element(prefix, "21000001", REG_BINARY,
        plain_device(mutation == Graph::foreign_osdevice ? foreign : windows));
    element(prefix, "16000009", REG_BINARY, yes);
    text(prefix, "14000008", REG_MULTI_SZ, recovery_id, 2);
    if (mutation == Graph::malformed_optional)
      check(tree.add_key(prefix + "26000022"), "Malformed optional element must exist");
  };
  add_windows("{b2222222-2222-2222-8202-020202020202}");
  if (mutation == Graph::ambiguous) add_windows("{e5555555-5555-5555-8505-050505050505}");
  const auto r = object("{c3333333-3333-3333-8303-030303030303}", std::byte{0x20}, std::byte{3});
  loader(r, true);
  const auto ram = ramdisk_device(recovery);
  element(r, "11000001", REG_BINARY, ram);
  element(r, "21000001", REG_BINARY, ram);
  element(r, "26000022", REG_BINARY, yes);
  const auto o = object("{d4444444-4444-4444-8404-040404040404}", std::byte{}, std::byte{});
  element(o, "31000003", REG_BINARY, plain_device(mutation == Graph::foreign_sdi ? foreign : recovery));
  text(o, "32000004", REG_SZ, LR"(\Recovery\WindowsRE\boot.sdi)");
  check(tree.seal(), "Complete WinRE graph must seal");
}

void verifies_winre_registration_against_independent_gpt_and_xml() {
  const EspWinReRegistration expected{disk, windows, recovery, recovery_id, recovery_directory};
  EspBcdTree tree(*std::pmr::new_delete_resource());
  make_winre_graph(tree, Graph::consistent);
  check(verify_esp_winre_registration(tree, expected, active, nullptr), "Consistent GPT source registration was refused");
  auto changed = expected;
  changed.recovery_loader = L"{e5555555-5555-5555-8505-050505050505}";
  check(!verify_esp_winre_registration(tree, changed, active, nullptr), "Different XML recovery registration was accepted");
  changed = expected;
  changed.disk = foreign;
  check(!verify_esp_winre_registration(tree, changed, active, nullptr), "Different GPT disk was accepted");
  unsigned checkpoints = 0;
  const auto cancel = [](void* context) noexcept { return ++*static_cast<unsigned*>(context) < 3; };
  check(!verify_esp_winre_registration(tree, expected, cancel, &checkpoints) &&
      checkpoints == 3, "Cancelled graph inspection returned success or skipped checkpoints");
  for (const auto mutation : {Graph::foreign_osdevice, Graph::foreign_sdi, Graph::ambiguous,
                              Graph::malformed_optional}) {
    EspBcdTree bad(*std::pmr::new_delete_resource());
    make_winre_graph(bad, mutation);
    check(!verify_esp_winre_registration(bad, expected, active, nullptr), "Inconsistent sealed graph passed");
  }
}
}

int main() {
#if defined(_MSC_VER) && defined(_DEBUG)
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _set_abort_behavior(0, _CALL_REPORTFAULT);
#endif
  const std::array inline_value{std::byte{0x34}, std::byte{0x12}};
  for (const auto* index : {"li", "lf", "lh", "ri"}) expect_equal(Fixture(index), inline_value);
  const std::array external_value{std::byte{1}, std::byte{2}, std::byte{3},
      std::byte{4}, std::byte{5}, std::byte{6}};
  expect_equal(Fixture("li", true), external_value);
  refuses_invalid_hives();
  checks_allocation_and_cancellation();
  binds_hivelist_to_exact_esp();
  compares_two_registry_observations();
  verifies_winre_registration_against_independent_gpt_and_xml();
  std::cout << "PASS whole BCD tree, exact content, corruption and memory boundaries\n";
}
