#include "ytec/mediabuilder/adk_detection.h"
#include "ytec/clonecore/unique_handle.h"

#include <Windows.h>
#include <winioctl.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <vector>

namespace {

#pragma pack(push, 1)
struct MountPointReparseData final {
  DWORD tag{};
  WORD data_length{};
  WORD reserved{};
  WORD substitute_offset{};
  WORD substitute_length{};
  WORD print_offset{};
  WORD print_length{};
  wchar_t buffer[1]{};
};
#pragma pack(pop)

bool create_owned_junction(const std::filesystem::path& junction,
                          const std::filesystem::path& target) {
  if (!CreateDirectoryW(junction.c_str(), nullptr)) {
    return false;
  }
  ytec::clonecore::UniqueHandle handle(CreateFileW(
      junction.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (!handle.valid()) {
    return false;
  }
  const std::wstring substitute = L"\\??\\" + target.native();
  const auto substitute_bytes = substitute.size() * sizeof(wchar_t);
  const auto print_bytes = target.native().size() * sizeof(wchar_t);
  const auto path_bytes = substitute_bytes + print_bytes + 2U * sizeof(wchar_t);
  if (path_bytes > std::numeric_limits<WORD>::max() - 8U) {
    return false;
  }
  const auto size = offsetof(MountPointReparseData, buffer) + path_bytes;
  std::vector<std::byte> storage(size, std::byte{0});
  auto* data = reinterpret_cast<MountPointReparseData*>(storage.data());
  data->tag = IO_REPARSE_TAG_MOUNT_POINT;
  data->data_length = static_cast<WORD>(8U + path_bytes);
  data->substitute_length = static_cast<WORD>(substitute_bytes);
  data->print_offset = static_cast<WORD>(substitute_bytes + sizeof(wchar_t));
  data->print_length = static_cast<WORD>(print_bytes);
  std::memcpy(data->buffer, substitute.data(), substitute_bytes);
  std::memcpy(reinterpret_cast<std::byte*>(data->buffer) + data->print_offset,
              target.native().data(), print_bytes);
  DWORD returned{};
  return DeviceIoControl(handle.get(), FSCTL_SET_REPARSE_POINT, data,
                         static_cast<DWORD>(size), nullptr, 0, &returned,
                         nullptr) != FALSE;
}

bool test_native_held_hash(ytec::mediabuilder::IAdkEnvironment& environment) {
  // Synthetic files in a new owned directory only; preserve them on exit for
  // inspection. No installed ADK file is opened for writing or changed.
  std::vector<wchar_t> module(32768U, L'\0');
  const auto module_length = GetModuleFileNameW(nullptr, module.data(),
                                               static_cast<DWORD>(module.size()));
  if (module_length == 0U || module_length >= module.size()) {
    std::cerr << "FAIL: cannot locate owned test output directory\n";
    return false;
  }
  const auto work = std::filesystem::path(
      std::wstring(module.data(), module_length)).parent_path() /
      (L"adk-hash-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
       std::to_wstring(GetTickCount64()));
  std::error_code error;
  if (!std::filesystem::create_directory(work, error) || error) {
    std::cerr << "FAIL: cannot create owned hash fixture\n";
    return false;
  }
  const auto real_directory = work / L"real-directory";
  if (!std::filesystem::create_directory(real_directory, error) || error) {
    std::cerr << "FAIL: cannot create owned source directory\n";
    return false;
  }
  const auto file = real_directory / L"source.bin";
  ytec::clonecore::UniqueHandle writer(CreateFileW(
      file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
      FILE_ATTRIBUTE_NORMAL, nullptr));
  constexpr std::array<char, 3> input{'a', 'b', 'c'};
  DWORD written{};
  if (!writer.valid() ||
      !WriteFile(writer.get(), input.data(), static_cast<DWORD>(input.size()),
                 &written, nullptr) || written != input.size() ||
      !FlushFileBuffers(writer.get())) {
    std::cerr << "FAIL: cannot write synthetic hash fixture\n";
    return false;
  }
  const auto held_writer = environment.query_file_sha256(file, input.size());
  if (held_writer || held_writer.error().native_code != ERROR_SHARING_VIOLATION) {
    std::cerr << "FAIL: an active writer was not rejected\n";
    return false;
  }
  writer.reset();
  const auto correct = environment.query_file_sha256(file, input.size());
  const auto short_length = environment.query_file_sha256(file, input.size() - 1U);
  const auto long_length = environment.query_file_sha256(file, input.size() + 1U);
  const auto directory = environment.query_file_sha256(work, input.size());
  const auto missing = environment.query_file_sha256(work / L"missing.bin", 3U);
  const auto relative = environment.query_file_sha256(L"source.bin", 3U);
  const auto alternate = environment.query_file_sha256(file.native() + L":stream", 3U);
  const auto network = environment.query_file_sha256(L"\\\\invalid\\share\\source.bin", 3U);
  if (!correct || correct.value() !=
          "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD" ||
      short_length || short_length.error().native_code != ERROR_BAD_LENGTH ||
      long_length || long_length.error().native_code != ERROR_BAD_LENGTH ||
      directory || missing || relative || alternate || network) {
    std::cerr << "FAIL: native exact-length/hash/path boundary\n";
    return false;
  }
  const auto link = work / L"link.bin";
  if (CreateSymbolicLinkW(link.c_str(), file.c_str(),
                         SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
    if (environment.query_file_sha256(link, input.size())) {
      std::cerr << "FAIL: file reparse point was accepted\n";
      return false;
    }
  } else {
    const auto code = GetLastError();
    if (code != ERROR_PRIVILEGE_NOT_HELD && code != ERROR_INVALID_PARAMETER) {
      std::cerr << "FAIL: unexpected synthetic link creation error=" << code << '\n';
      return false;
    }
    std::cout << "NOT RUN: synthetic file reparse case requires symlink permission\n";
  }
  const auto parent_link = work / L"parent-link";
  if (CreateSymbolicLinkW(parent_link.c_str(), real_directory.c_str(),
                         SYMBOLIC_LINK_FLAG_DIRECTORY |
                             SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
    if (environment.query_file_sha256(parent_link / L"source.bin", input.size())) {
      std::cerr << "FAIL: parent reparse point was accepted\n";
      return false;
    }
  } else {
    const auto code = GetLastError();
    if (code != ERROR_PRIVILEGE_NOT_HELD && code != ERROR_INVALID_PARAMETER) {
      std::cerr << "FAIL: unexpected synthetic directory link error=" << code << '\n';
      return false;
    }
    std::cout << "NOT RUN: synthetic parent reparse case requires symlink permission\n";
  }
  const auto junction = work / L"parent-junction";
  if (!create_owned_junction(junction, real_directory)) {
    std::cerr << "FAIL: cannot create owned parent junction\n";
    return false;
  }
  const auto indirect = environment.query_file_sha256(junction / L"source.bin", 3U);
  if (indirect || indirect.error().native_code != ERROR_REPARSE_TAG_INVALID) {
    std::cerr << "FAIL: a real parent junction was not rejected\n";
    return false;
  }
  std::cout << "PASS: native held ADK hashing and rejection boundaries\n";
  return true;
}

}  // namespace

int main() {
  auto environment = ytec::mediabuilder::make_windows_adk_environment();
  if (!test_native_held_hash(*environment)) {
    return 1;
  }
  const auto roots = ytec::mediabuilder::windows_adk_candidate_roots();
  if (roots.empty()) {
    std::cerr << "FAIL: no bounded Windows ADK candidate roots were produced\n";
    return 1;
  }

  const auto report = ytec::mediabuilder::detect_windows_adk(*environment);
  if (report.candidates.size() != roots.size()) {
    std::cerr << "FAIL: not all bounded ADK candidates were inspected\n";
    return 1;
  }

  if (report.selected_candidate_index) {
    if (*report.selected_candidate_index >= report.candidates.size() ||
        !report.base_layout_ready()) {
      std::cerr << "FAIL: selected ADK candidate is not ready\n";
      return 1;
    }
    std::cout << "PASS: installed ADK/WinPE Add-on passed safe detection\n";
    return 0;
  }

  for (const auto& candidate : report.candidates) {
    if (candidate.base_layout_ready) {
      std::cerr << "FAIL: ready candidate was not selected\n";
      return 1;
    }
    bool has_error = false;
    for (const auto& diagnostic : candidate.diagnostics) {
      if (diagnostic.severity ==
          ytec::mediabuilder::DiagnosticSeverity::error) {
        has_error = true;
        break;
      }
    }
    if (!has_error) {
      std::cerr << "FAIL: incomplete ADK candidate lacks an error diagnostic\n";
      return 1;
    }
  }

  std::cout << "PASS: absent/incomplete ADK failed safely without installation\n";
  return 0;
}
