#include "esp_native_files.h"
#include "esp_loaded_bcd.h"

#include <bcrypt.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace ytec::vssrequester::detail {
namespace {
constexpr auto no_slot = std::numeric_limits<std::size_t>::max();
constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr DWORD file_flags = FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED;
constexpr std::size_t max_relative_path = 1024;
constexpr unsigned max_depth = 16;
constexpr std::uint64_t max_file = 16U << 20;
constexpr std::size_t max_rows = 4096;
constexpr std::wstring_view boot_bcd = L"efi/microsoft/boot/bcd";
constexpr std::wstring_view boot_bcd_log = L"efi/microsoft/boot/bcd.log";

bool same_path(std::wstring_view a, std::wstring_view b) noexcept {
  return a.size() == b.size() && !a.empty() &&
      CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
          static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::uint64_t value64(DWORD high, DWORD low) noexcept {
  return (static_cast<std::uint64_t>(high) << 32) | low;
}

bool valid_component(std::wstring_view name) noexcept {
  if (name.empty() || name.size() > 255 || name.back() == L'.' || name.back() == L' ') return false;
  constexpr std::wstring_view forbidden = L"\\/:*?\"<>|";
  return std::all_of(name.begin(), name.end(), [&](wchar_t c) {
    return c >= 32 && c < 127 && forbidden.find(c) == std::wstring_view::npos;
  });
}

DWORD observe_handle(HANDLE handle, std::wstring_view expected_path, DWORD serial,
    bool is_directory, std::uint64_t length, EspFileStamp& stamp,
    EspFileViewStage& stage) noexcept {
  stage = EspFileViewStage::device_metadata;
  BY_HANDLE_FILE_INFORMATION info{};
  FILE_STANDARD_INFO standard{};
  if (!GetFileInformationByHandle(handle, &info) ||
      !GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard))) {
    return GetLastError();
  }
  stage = EspFileViewStage::identity;
  if (info.dwVolumeSerialNumber != serial || standard.DeletePending ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0 ||
      ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != is_directory ||
      (standard.Directory != FALSE) != is_directory ||
      (!is_directory && (standard.EndOfFile.QuadPart < 0 ||
          static_cast<std::uint64_t>(standard.EndOfFile.QuadPart) != length ||
          value64(info.nFileSizeHigh, info.nFileSizeLow) != length))) return ERROR_INVALID_DATA;
  std::array<wchar_t, max_relative_path + 128> final_buffer{};
  stage = EspFileViewStage::final_path;
  const auto size = GetFinalPathNameByHandleW(handle, final_buffer.data(),
      static_cast<DWORD>(final_buffer.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
  if (size == 0) return GetLastError();
  if (size >= final_buffer.size()) return ERROR_BUFFER_OVERFLOW;
  std::wstring_view final(final_buffer.data(), size);
  if (is_directory && expected_path.ends_with(L'\\')) {
    expected_path.remove_suffix(1);
    if (final.ends_with(L'\\')) final.remove_suffix(1);
  }
  if (!same_path(final, expected_path)) return ERROR_INVALID_DATA;
  stamp = {{info.dwVolumeSerialNumber, value64(info.nFileIndexHigh, info.nFileIndexLow)},
      value64(info.ftCreationTime.dwHighDateTime, info.ftCreationTime.dwLowDateTime),
      value64(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime),
      info.dwFileAttributes};
  return ERROR_SUCCESS;
}

bool agrees_with_listing(const WIN32_FIND_DATAW& entry, const EspFileStamp& stamp) noexcept {
  return entry.dwFileAttributes == stamp.attributes &&
      value64(entry.ftCreationTime.dwHighDateTime, entry.ftCreationTime.dwLowDateTime) == stamp.created &&
      value64(entry.ftLastWriteTime.dwHighDateTime, entry.ftLastWriteTime.dwLowDateTime) == stamp.last_write;
}

DWORD cng_error(NTSTATUS status) noexcept {
  return status < 0 ? ERROR_CAN_NOT_COMPLETE : ERROR_SUCCESS;
}

class FileView final {
 public:
  FileView(EspFileLedger& ledger, bool second, EspNativeFileResources& resources,
      std::pmr::memory_resource& memory, std::span<std::byte> scratch,
      EspReadOpenedFile read, EspFileCheckpoint checkpoint, void* context, DWORD serial,
      EspFileViewStage& stage)
      : ledger_(ledger), second_(second), resources_(resources), memory_(memory), scratch_(scratch),
        read_(read), checkpoint_(checkpoint), context_(context), serial_(serial), stage_(stage) {}

  DWORD collect(std::wstring_view alias) {
    stage_ = EspFileViewStage::source;
    if (!active()) return ERROR_CANCELLED;
    std::array<wchar_t, 128> nt_buffer{};
    const auto nt_volume = resolve_esp_nt_volume(alias, nt_buffer);
    if (nt_volume.empty() || serial_ == 0 || scratch_.empty() || !read_) return ERROR_INVALID_PARAMETER;

    stage_ = EspFileViewStage::algorithm;
    EspNativeSha256 sha256(resources_);
    if (const auto status = sha256.open(memory_); status != ERROR_SUCCESS) return status;
    std::pmr::wstring full(alias, &memory_);
    std::pmr::wstring nt(nt_volume, &memory_);
    std::pmr::wstring relative(L"", &memory_);
    full += L'\\';
    nt += L'\\';
    const auto result = walk(full, nt, relative, 0, nullptr, sha256);
    const auto cleanup = sha256.close();
    if (result != ERROR_SUCCESS) return result;
    stage_ = EspFileViewStage::close;
    return cleanup;
  }

 private:
  using Kind = EspNativeFileResources::HandleKind;
  bool active() const noexcept { return checkpoint_ && checkpoint_(context_); }

  bool begin_observation(std::wstring_view path, const EspFileObservation& observation) noexcept {
    stage_ = EspFileViewStage::pairing;
    return !second_ || ledger_.begin_second(path, observation.access, observation.open_error,
        observation.length, observation.stamp);
  }

  bool end_observation(std::wstring_view path, const EspFileObservation& observation) {
    stage_ = EspFileViewStage::pairing;
    return second_ ? ledger_.finish_second(observation.digest) : ledger_.record_first(path, observation);
  }

  DWORD file_hash(HANDLE file, std::uint64_t length, EspNativeSha256& sha256, EspFileDigest& digest) {
    stage_ = EspFileViewStage::hashing;
    if (const auto status = sha256.begin(); status != ERROR_SUCCESS) return status;
    for (std::uint64_t offset = 0; offset < length;) {
      if (!active()) return ERROR_CANCELLED;
      const auto count = static_cast<std::size_t>((std::min)(length - offset,
          static_cast<std::uint64_t>(scratch_.size())));
      stage_ = EspFileViewStage::bytes;
      if (!read_(context_, file, offset, count, false)) return ERROR_READ_FAULT;
      const auto bytes = scratch_.first(count);
      if (second_ && !ledger_.compare_bytes(bytes)) return ERROR_INVALID_DATA;
      if (const auto status = sha256.append(bytes); status != ERROR_SUCCESS) return status;
      offset += count;
    }
    stage_ = EspFileViewStage::eof;
    if (!read_(context_, file, length, 0, true)) return ERROR_READ_FAULT;
    return sha256.finish(digest);
  }

  DWORD observe_file(const std::pmr::wstring& path, std::wstring_view nt,
      std::wstring_view relative, const WIN32_FIND_DATAW& listed, EspNativeSha256& sha256) {
    stage_ = EspFileViewStage::file_open;
    EspFileObservation observation{.access = EspFileAccess::readable,
        .length = value64(listed.nFileSizeHigh, listed.nFileSizeLow), .digest = {}};
    if (observation.length > max_file) return ERROR_FILE_TOO_LARGE;
    EspNativeFileResources::Handle scoped(resources_, Kind::file);
    if (!scoped.ready()) return ERROR_TOO_MANY_OPEN_FILES;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
        file_flags, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      const auto error = GetLastError();
      if (error != ERROR_SHARING_VIOLATION) return error;
      if (same_path(relative, boot_bcd)) observation.access = EspFileAccess::loaded_bcd;
      else if (same_path(relative, boot_bcd_log)) observation.access = EspFileAccess::locked_bcd_log;
      else return error;
      observation.open_error = error;
      file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, share, nullptr, OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      if (file == INVALID_HANDLE_VALUE) return GetLastError();
    }
    scoped.attach(file);
    auto result = observe_handle(file, nt, serial_, false, observation.length, observation.stamp, stage_);
    if (result != ERROR_SUCCESS) return result;
    stage_ = EspFileViewStage::listed_metadata;
    if (!agrees_with_listing(listed, observation.stamp) || !begin_observation(relative, observation)) {
      return ERROR_INVALID_DATA;
    }
    if (observation.access == EspFileAccess::readable) {
      result = file_hash(file, observation.length, sha256, observation.digest);
      if (result != ERROR_SUCCESS) return result;
    }
    EspFileStamp after{};
    result = observe_handle(file, nt, serial_, false, observation.length, after, stage_);
    if (result != ERROR_SUCCESS) return result;
    scoped.close();
    if (const auto cleanup = resources_.cleanup_failure(); cleanup.error != ERROR_SUCCESS) {
      return cleanup.error;
    }
    if (!active()) return ERROR_CANCELLED;
    stage_ = EspFileViewStage::stable_stamp;
    return after == observation.stamp && end_observation(relative, observation) ?
        ERROR_SUCCESS : ERROR_INVALID_DATA;
  }

  DWORD walk(std::pmr::wstring& path, std::pmr::wstring& nt, std::pmr::wstring& relative,
      unsigned depth, const WIN32_FIND_DATAW* listed, EspNativeSha256& sha256) {
    stage_ = EspFileViewStage::directory_open;
    if (!active()) return ERROR_CANCELLED;
    if (depth > max_depth || relative.size() > max_relative_path) return ERROR_BUFFER_OVERFLOW;
    EspNativeFileResources::Handle directory(resources_, Kind::file);
    if (!directory.ready()) return ERROR_TOO_MANY_OPEN_FILES;
    const HANDLE dir = CreateFileW(path.c_str(), GENERIC_READ, share & ~FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (dir == INVALID_HANDLE_VALUE) return GetLastError();
    directory.attach(dir);
    EspFileObservation observation{.access = EspFileAccess::directory, .digest = {}};
    auto result = observe_handle(dir, nt, serial_, true, 0, observation.stamp, stage_);
    if (result != ERROR_SUCCESS) return result;
    // Establish the directory's L1 stamp before enumerating its children; no
    // directory stream remains active while the child streams are compared.
    stage_ = EspFileViewStage::listed_metadata;
    if (listed && (!agrees_with_listing(*listed, observation.stamp) ||
        !begin_observation(relative, observation) || !end_observation(relative, observation))) {
      return ERROR_INVALID_DATA;
    }
    result = enumerate(path, nt, relative, depth, sha256);
    if (result != ERROR_SUCCESS) return result;
    EspFileStamp after{};
    result = observe_handle(dir, nt, serial_, true, 0, after, stage_);
    if (result != ERROR_SUCCESS) return result;
    directory.close();
    if (const auto cleanup = resources_.cleanup_failure(); cleanup.error != ERROR_SUCCESS) {
      return cleanup.error;
    }
    stage_ = EspFileViewStage::stable_stamp;
    return observation.stamp == after && active() ? ERROR_SUCCESS : ERROR_INVALID_DATA;
  }

  DWORD enumerate(std::pmr::wstring& path, std::pmr::wstring& nt, std::pmr::wstring& relative,
      unsigned depth, EspNativeSha256& sha256) {
    stage_ = EspFileViewStage::enumeration;
    std::pmr::wstring wildcard(path, &memory_);
    if (!wildcard.ends_with(L'\\')) wildcard += L'\\';
    wildcard += L'*';
    EspNativeFileResources::Handle search(resources_, Kind::find);
    if (!search.ready()) return ERROR_TOO_MANY_OPEN_FILES;
    WIN32_FIND_DATAW entry{};
    const auto handle = FindFirstFileW(wildcard.c_str(), &entry);
    if (handle == INVALID_HANDLE_VALUE) {
      const auto error = GetLastError();
      return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
    }
    search.attach(handle);
    for (;;) {
      stage_ = EspFileViewStage::enumeration;
      if (!active()) return ERROR_CANCELLED;
      const auto chars = std::span(entry.cFileName);
      const auto end = std::find(chars.begin(), chars.end(), L'\0');
      if (end == chars.end()) return ERROR_INVALID_DATA;
      const std::wstring_view name(chars.data(), static_cast<std::size_t>(end - chars.begin()));
      if (name != L"." && name != L"..") {
        if (!valid_component(name) || ++rows_ > max_rows ||
            (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return ERROR_INVALID_DATA;
        const bool child_directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const auto prior_full = path.size();
        const auto prior_nt = nt.size();
        const auto prior_relative = relative.size();
        if (!relative.empty()) {
          path += L'\\';
          nt += L'\\';
          relative += L'/';
        }
        path += name;
        nt += name;
        relative += name;
        if (relative.size() > max_relative_path) return ERROR_BUFFER_OVERFLOW;
        const auto result = child_directory ? walk(path, nt, relative, depth + 1, &entry, sha256) :
            observe_file(path, nt, relative, entry, sha256);
        if (result != ERROR_SUCCESS) return result;
        path.resize(prior_full);
        nt.resize(prior_nt);
        relative.resize(prior_relative);
      }
      if (!FindNextFileW(handle, &entry)) {
        const auto error = GetLastError();
        if (error != ERROR_NO_MORE_FILES) return error;
        search.close();
        return resources_.cleanup_failure().error;
      }
    }
  }

  EspFileLedger& ledger_;
  bool second_;
  EspNativeFileResources& resources_;
  std::pmr::memory_resource& memory_;
  std::span<std::byte> scratch_;
  EspReadOpenedFile read_;
  EspFileCheckpoint checkpoint_;
  void* context_;
  DWORD serial_;
  EspFileViewStage& stage_;
  std::size_t rows_{};
};
}

EspNativeFileResources::Handle::Handle(EspNativeFileResources& resources, HandleKind kind) noexcept
    : resources_(resources), slot_(no_slot) {
  if (resources.cleanup_.outstanding != 0) return;
  for (std::size_t i = 0; i < resources.handles_.size(); ++i) {
    auto& slot = resources.handles_[i];
    if (slot.in_use) continue;
    slot = {nullptr, kind, true};
    slot_ = i;
    break;
  }
}

EspNativeFileResources::Handle::~Handle() { close(); }
bool EspNativeFileResources::Handle::ready() const noexcept { return slot_ != no_slot; }
void* EspNativeFileResources::Handle::get() const noexcept {
  return ready() ? resources_.handles_[slot_].value : nullptr;
}
void EspNativeFileResources::Handle::attach(void* value) noexcept {
  if (ready()) resources_.handles_[slot_].value = value;
}

void EspNativeFileResources::Handle::close() noexcept {
  if (!ready()) return;
  const auto index = std::exchange(slot_, no_slot);
  auto& slot = resources_.handles_[index];
  DWORD error = ERROR_SUCCESS;
  if (slot.value) {
    switch (slot.kind) {
      case HandleKind::file:
        if (!CloseHandle(slot.value)) error = GetLastError();
        break;
      case HandleKind::find:
        if (!FindClose(slot.value)) error = GetLastError();
        break;
      case HandleKind::hash:
        error = cng_error(BCryptDestroyHash(slot.value));
        break;
      case HandleKind::algorithm:
        if (std::any_of(resources_.handles_.begin(), resources_.handles_.end(), [](const auto& live) {
              return live.in_use && live.value && live.kind == HandleKind::hash;
            })) error = ERROR_BUSY;
        else error = cng_error(BCryptCloseAlgorithmProvider(slot.value, 0));
        break;
    }
  }
  if (error == ERROR_SUCCESS) {
    slot = {};
  } else {
    if (resources_.cleanup_.outstanding == 0) {
      resources_.cleanup_.error = error;
      resources_.cleanup_.slot = static_cast<std::uint32_t>(index);
    }
    ++resources_.cleanup_.outstanding;
  }
}

std::span<unsigned char> EspNativeFileResources::hash_object(std::pmr::memory_resource& memory,
    DWORD size) {
  if (cleanup_.outstanding != 0) return {};
  if (!hash_storage_) hash_storage_.emplace(0, &memory);
  hash_storage_->resize(size);
  return *hash_storage_;
}

void EspNativeFileResources::release_hash_object() noexcept {
  if (std::none_of(handles_.begin(), handles_.end(), [](const auto& slot) {
    return slot.in_use && slot.kind == HandleKind::hash;
  })) hash_storage_.reset();
}

EspNativeSha256::EspNativeSha256(EspNativeFileResources& resources) noexcept
    : resources_(resources), algorithm_(resources, EspNativeFileResources::HandleKind::algorithm) {}

EspNativeSha256::~EspNativeSha256() { static_cast<void>(close()); }

DWORD EspNativeSha256::open(std::pmr::memory_resource& memory) {
  if (!algorithm_.ready()) return ERROR_TOO_MANY_OPEN_FILES;
  BCRYPT_ALG_HANDLE provider{};
  if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 || !provider)
    return ERROR_CAN_NOT_COMPLETE;
  algorithm_.attach(provider);
  DWORD length{}, returned{};
  if (BCryptGetProperty(provider, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length),
      sizeof(length), &returned, 0) < 0 || returned != sizeof(length) ||
      length == 0 || length > (1U << 20)) return ERROR_INVALID_DATA;
  storage_ = resources_.hash_object(memory, length);
  return storage_.size() == length ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

DWORD EspNativeSha256::begin() {
  if (!algorithm_.get() || hash_ || storage_.empty()) return ERROR_INVALID_STATE;
  hash_.emplace(resources_, EspNativeFileResources::HandleKind::hash);
  if (!hash_->ready()) return ERROR_TOO_MANY_OPEN_FILES;
  BCRYPT_HASH_HANDLE state{};
  if (BCryptCreateHash(algorithm_.get(), &state, storage_.data(),
      static_cast<ULONG>(storage_.size()), nullptr, 0, 0) < 0 || !state) return ERROR_CAN_NOT_COMPLETE;
  hash_->attach(state);
  return ERROR_SUCCESS;
}

DWORD EspNativeSha256::append(std::span<const std::byte> bytes) noexcept {
  if (!hash_ || !hash_->get() || bytes.size() > (1U << 20)) return ERROR_INVALID_PARAMETER;
  return cng_error(BCryptHashData(hash_->get(),
      reinterpret_cast<PUCHAR>(const_cast<std::byte*>(bytes.data())), static_cast<ULONG>(bytes.size()), 0));
}

DWORD EspNativeSha256::finish(EspFileDigest& digest) noexcept {
  if (!hash_ || !hash_->get()) return ERROR_INVALID_STATE;
  const auto status = BCryptFinishHash(hash_->get(), reinterpret_cast<PUCHAR>(digest.data()),
      static_cast<ULONG>(digest.size()), 0);
  hash_.reset();
  const auto error = cng_error(status);
  return error == ERROR_SUCCESS ? resources_.cleanup_failure().error : error;
}

DWORD EspNativeSha256::close() noexcept {
  hash_.reset();
  algorithm_.close();
  resources_.release_hash_object();
  storage_ = {};
  return resources_.cleanup_failure().error;
}

DWORD collect_esp_file_view(std::wstring_view source_alias, DWORD volume_serial,
    EspFileLedger& ledger, bool second, EspNativeFileResources& resources,
    std::pmr::memory_resource& memory, std::span<std::byte> scratch,
    EspReadOpenedFile read, EspFileCheckpoint checkpoint, void* context,
    EspFileViewStage& stage) {
  return FileView(ledger, second, resources, memory, scratch, read, checkpoint, context,
      volume_serial, stage).collect(source_alias);
}
}
