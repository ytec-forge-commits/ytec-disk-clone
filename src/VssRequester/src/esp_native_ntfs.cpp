#include "esp_native_ntfs.h"
#include "esp_ntfs_roles.h"
#include "ytec/bootrepair/winre_xml.h"

#include <Objbase.h>
#include <winioctl.h>

#include <algorithm>
#include <cstring>

namespace ytec::vssrequester::detail {
namespace {

constexpr std::wstring_view global_root = LR"(\\?\GLOBALROOT)";
constexpr std::wstring_view shadow_prefix = LR"(\\?\GLOBALROOT\Device\HarddiskVolumeShadowCopy)";
constexpr std::array<std::uint64_t, 4> file_limits{64ULL << 10, 32ULL << 30, 64ULL << 20, 64ULL << 10};
constexpr std::size_t hash_chunk = 1U << 20;
using Kind = EspNativeFileResources::HandleKind;

DWORD running_windows_volume(std::span<wchar_t> name) noexcept {
  std::array<wchar_t, MAX_PATH> windows{}, root{};
  const auto length = GetSystemWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
  if (length == 0U) return GetLastError();
  if (length >= windows.size()) return ERROR_BUFFER_OVERFLOW;
  if (!GetVolumePathNameW(windows.data(), root.data(), static_cast<DWORD>(root.size())))
    return GetLastError();
  const std::wstring_view directory(windows.data(), length);
  const std::wstring_view mount(root.data());
  if (!mount.ends_with(L'\\') || mount.size() >= directory.size() ||
      !equal_ntfs_path(directory.substr(0, mount.size()), mount) ||
      !equal_ntfs_path(directory.substr(mount.size()), L"Windows")) return ERROR_INVALID_DATA;
  if (!GetVolumeNameForVolumeMountPointW(root.data(), name.data(), static_cast<DWORD>(name.size())))
    return GetLastError();
  return ERROR_SUCCESS;
}

bool standard_shadow_path(std::wstring_view path) noexcept {
  if (path.size() <= shadow_prefix.size() || path.size() > shadow_prefix.size() + 10U ||
      !equal_ntfs_path(path.substr(0, shadow_prefix.size()), shadow_prefix)) return false;
  const auto suffix = path.substr(shadow_prefix.size());
  return suffix.front() >= L'1' && suffix.front() <= L'9' &&
      std::all_of(suffix.begin(), suffix.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

}

EspNtfsInputs::Node::Node(EspNativeFileResources& handles, std::wstring_view full_path,
    std::pmr::memory_resource& memory)
    : path(full_path, &memory), handle(handles, Kind::file) {}

EspNtfsInputs::Volume::Volume(EspNativeFileResources& handles, std::size_t index) noexcept
    : handle(handles, Kind::file), source_index(index) {}

EspNtfsInputs::EspNtfsInputs(EspNativeFileResources& handles, std::shared_ptr<esp_memory::Domain> domain,
    const EspSourceObservation& source, const EspNtfsSnapshotSet& set, std::span<std::byte> scratch,
    EspReadOpenedFile read, EspFileCheckpoint checkpoint, void* context) noexcept
    : handles_(handles), domain_(std::move(domain)), source_(source), set_(set), scratch_(scratch),
      read_(read), checkpoint_(checkpoint), context_(context) {}

bool EspNtfsInputs::active() const noexcept { return checkpoint_ && checkpoint_(context_); }

DWORD EspNtfsInputs::verify_volume(const Volume& volume) const noexcept {
  if (!active()) return ERROR_CANCELLED;
  GET_LENGTH_INFORMATION length{};
  DWORD returned{};
  if (!DeviceIoControl(volume.handle.get(), IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0,
      &length, sizeof(length), &returned, nullptr)) return GetLastError();
  if (returned != sizeof(length) || length.Length.QuadPart <= 0 ||
      static_cast<std::uint64_t>(length.Length.QuadPart) != source_.volumes[volume.source_index].partition.length)
    return ERROR_INVALID_DATA;
  return active() ? ERROR_SUCCESS : ERROR_CANCELLED;
}

DWORD EspNtfsInputs::open_volume(std::size_t role, std::size_t source_index) {
  stage_ = EspNtfsStage::volume;
  if (!active()) return ERROR_CANCELLED;
  const auto& path = set_.mappings[source_index].snapshot_device_path;
  if (!standard_shadow_path(path)) return ERROR_INVALID_NAME;
  auto& volume = volumes_[role].emplace(handles_, source_index);
  if (!volume.handle.ready()) return ERROR_TOO_MANY_OPEN_FILES;
  const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
      nullptr, OPEN_EXISTING, 0, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return GetLastError();
  volume.handle.attach(handle);
  return verify_volume(volume);
}

DWORD EspNtfsInputs::open_node(Node& node, bool directory) const noexcept {
  if (!active()) return ERROR_CANCELLED;
  if (!node.handle.ready()) return ERROR_TOO_MANY_OPEN_FILES;
  const DWORD access = directory ? FILE_READ_ATTRIBUTES : GENERIC_READ;
  const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS :
      FILE_FLAG_OVERLAPPED | FILE_FLAG_SEQUENTIAL_SCAN);
  const auto handle = CreateFileW(node.path.c_str(), access, FILE_SHARE_READ,
      nullptr, OPEN_EXISTING, flags, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return GetLastError();
  node.handle.attach(handle);
  return active() ? ERROR_SUCCESS : ERROR_CANCELLED;
}

DWORD EspNtfsInputs::observe(const Node& node, bool directory, Stamp& stamp) const noexcept {
  if (!active()) return ERROR_CANCELLED;
  const auto handle = node.handle.get();
  FILE_ATTRIBUTE_TAG_INFO attributes{};
  FILE_STANDARD_INFO standard{};
  FILE_BASIC_INFO basic{};
  FILE_ID_INFO id{};
  if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes)) ||
      !GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard)) ||
      !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) ||
      !GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id))) return GetLastError();
  if (id.VolumeSerialNumber == 0 || std::all_of(std::begin(id.FileId.Identifier),
      std::end(id.FileId.Identifier), [](auto byte) { return byte == 0; }) ||
      standard.DeletePending || ((standard.Directory != FALSE) != directory) ||
      (((attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory) ||
      (attributes.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0 ||
      (!directory && (standard.NumberOfLinks != 1 || standard.EndOfFile.QuadPart <= 0)))
    return ERROR_INVALID_DATA;

  std::array<wchar_t, 128> path{};
  const auto size = GetFinalPathNameByHandleW(handle, path.data(), static_cast<DWORD>(path.size()),
      FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
  if (size == 0) return GetLastError();
  if (size >= path.size()) return ERROR_BUFFER_OVERFLOW;
  auto expected = std::wstring_view(node.path).substr(global_root.size());
  auto actual = std::wstring_view(path.data(), size);
  if (directory && expected.ends_with(L'\\')) {
    expected.remove_suffix(1);
    if (actual.ends_with(L'\\')) actual.remove_suffix(1);
  }
  if (!equal_ntfs_path(actual, expected)) return ERROR_INVALID_NAME;
  stamp = {.serial=id.VolumeSerialNumber,
      .length=directory ? 0 : static_cast<std::uint64_t>(standard.EndOfFile.QuadPart),
      .created=basic.CreationTime.QuadPart, .last_write=basic.LastWriteTime.QuadPart,
      .changed=basic.ChangeTime.QuadPart, .attributes=attributes.FileAttributes,
      .links=standard.NumberOfLinks};
  std::copy(std::begin(id.FileId.Identifier), std::end(id.FileId.Identifier), stamp.identity.begin());
  return active() ? ERROR_SUCCESS : ERROR_CANCELLED;
}

DWORD EspNtfsInputs::hold_ancestors(Volume& volume, std::wstring_view directory) {
  stage_ = EspNtfsStage::ancestor;
  auto& memory = *domain_->resource(esp_memory::Category::Ntfs);
  std::pmr::wstring path(set_.mappings[volume.source_index].snapshot_device_path, &memory);
  path += L'\\';
  for (bool first = true;; first = false) {
    auto retained = std::find_if(ancestors_.begin(), ancestors_.end(), [&](const auto& ancestor) {
      return !ancestor || equal_ntfs_path(ancestor->path, path);
    });
    if (retained == ancestors_.end()) return ERROR_TOO_MANY_OPEN_FILES;
    if (*retained) {
      Stamp actual;
      if (const auto error = observe(**retained, true, actual); error != ERROR_SUCCESS) return error;
      if (actual != (*retained)->stamp) return ERROR_FILE_INVALID;
    } else {
      auto& node = retained->emplace(handles_, path, memory);
      if (const auto error = open_node(node, true); error != ERROR_SUCCESS) return error;
      if (const auto error = observe(node, true, node.stamp); error != ERROR_SUCCESS) return error;
    }
    if (first) {
      std::array<wchar_t, 32> filesystem{};
      if (!GetVolumeInformationByHandleW((*retained)->handle.get(), nullptr, 0, nullptr, nullptr,
          nullptr, filesystem.data(), static_cast<DWORD>(filesystem.size()))) return GetLastError();
      if (!equal_ntfs_path(filesystem.data(), L"NTFS")) return ERROR_UNRECOGNIZED_VOLUME;
      if (volume.serial != 0 && volume.serial != (*retained)->stamp.serial) return ERROR_FILE_INVALID;
      volume.serial = (*retained)->stamp.serial;
    } else if (volume.serial != (*retained)->stamp.serial) {
      return ERROR_FILE_INVALID;
    }
    if (directory.empty()) break;
    const auto separator = directory.find(L'\\', 1);
    const auto component = directory.substr(0, separator);
    path.append(first ? component.substr(1) : component);
    directory.remove_prefix(component.size());
  }
  return active() ? ERROR_SUCCESS : ERROR_CANCELLED;
}

DWORD EspNtfsInputs::hold_file(std::size_t index, const Volume& volume,
    std::wstring_view directory, std::wstring_view name, EspNativeSha256& hash) {
  stage_ = EspNtfsStage::file;
  auto& memory = *domain_->resource(esp_memory::Category::Ntfs);
  std::pmr::wstring path(set_.mappings[volume.source_index].snapshot_device_path, &memory);
  path += directory;
  path += name;
  auto& node = files_[index].emplace(handles_, path, memory);
  if (const auto error = open_node(node, false); error != ERROR_SUCCESS) {
    if(index!=3U || error!=ERROR_FILE_NOT_FOUND)return error;
    // Some registered Recovery partitions contain only WIM and SDI. Their
    // already-held shadow directory identifies the missing fixed leaf.
    files_[index].reset();
    return ERROR_SUCCESS;
  }
  stage_ = EspNtfsStage::stamp;
  if (const auto error = observe(node, false, node.stamp); error != ERROR_SUCCESS) return error;
  if (node.stamp.serial != volume.serial || node.stamp.length > file_limits[index])
    return ERROR_FILE_INVALID;
  for (const auto& prior : std::span(files_).first(index)) {
    if (prior->stamp.serial == node.stamp.serial && prior->stamp.identity == node.stamp.identity)
      return ERROR_FILE_INVALID;
  }
  stage_ = EspNtfsStage::hash;
  if (const auto error = hash.begin(); error != ERROR_SUCCESS) return error;
  if (index == 0U) {
    xml_ = esp_memory::control<XmlBytes>(domain_, &memory);
    xml_->resize(static_cast<std::size_t>(node.stamp.length));
  }
  for (std::uint64_t offset = 0; offset < node.stamp.length;) {
    if (!active()) return ERROR_CANCELLED;
    const auto count = static_cast<std::size_t>((std::min)(node.stamp.length - offset,
        static_cast<std::uint64_t>((std::min)(scratch_.size(), hash_chunk))));
    if (!read_(context_, node.handle.get(), offset, count, false)) return ERROR_READ_FAULT;
    auto bytes = std::span<const std::byte>(scratch_.first(count));
    if (index == 0U) {
      auto retained = std::span(*xml_).subspan(static_cast<std::size_t>(offset), count);
      std::copy(bytes.begin(), bytes.end(), retained.begin());
      bytes = retained;
    }
    if (const auto error = hash.append(bytes); error != ERROR_SUCCESS) return error;
    offset += count;
  }
  if (!read_(context_, node.handle.get(), node.stamp.length, 0, true)) return ERROR_READ_FAULT;
  if (const auto error = hash.finish(digests_[index]); error != ERROR_SUCCESS) return error;
  stage_ = EspNtfsStage::stamp;
  Stamp after;
  if (const auto error = observe(node, false, after); error != ERROR_SUCCESS) return error;
  return after == node.stamp ? ERROR_SUCCESS : ERROR_FILE_INVALID;
}

DWORD EspNtfsInputs::acquire() {
  stage_ = EspNtfsStage::epoch;
  if (scratch_.empty() || !read_ || !active() || !set_.revalidate ||
      !set_.revalidate(set_.context)) return ERROR_INVALID_STATE;
  stage_ = EspNtfsStage::windows_role;
  std::array<wchar_t, 64> windows{};
  if (const auto error = running_windows_volume(windows); error != ERROR_SUCCESS) return error;
  const auto win = esp_ntfs_windows_role(set_.mappings, source_.volumes, source_.esp.disk_number,
      windows.data());
  if (!win) return ERROR_NOT_FOUND;
  windows_index_ = *win;
  if (const auto error = open_volume(0, *win); error != ERROR_SUCCESS) return error;
  if (const auto error = hold_ancestors(*volumes_[0], winre_system_directory); error != ERROR_SUCCESS)
    return error;
  stage_ = EspNtfsStage::hash;
  EspNativeSha256 hash(handles_);
  auto& memory = *domain_->resource(esp_memory::Category::Ntfs);
  if (const auto error = hash.open(memory); error != ERROR_SUCCESS) return error;
  if (const auto error = hold_file(0, *volumes_[0], winre_system_directory, LR"(\ReAgent.xml)", hash);
      error != ERROR_SUCCESS) return error;
  stage_ = EspNtfsStage::xml;
  bootrepair::WinReXmlSnapshotFields fields;
  if (!bootrepair::inspect_winre_xml_snapshot({xml_, xml_->data()}, xml_->size(),
      *domain_->resource(esp_memory::Category::Control), memory, fields, checkpoint_, context_))
    return ERROR_XML_PARSE_ERROR;
  stage_ = EspNtfsStage::recovery_role;
  EspNtfsLocation location{.mbr_signature=fields.mbr_signature, .offset=fields.partition_offset,
      .directory=fields.location_path.data()};
  if (FAILED(CLSIDFromString(fields.location_guid.data(), &location.disk_id))) return ERROR_INVALID_DATA;
  const auto recovery = esp_ntfs_recovery_role(source_.volumes, source_.esp.disk_number, source_.disk_id,
      windows_index_, location);
  if (!recovery) return ERROR_NOT_FOUND;
  const bool separate = recovery->index != *win;
  if (separate) {
    if (const auto error = open_volume(1, recovery->index); error != ERROR_SUCCESS) return error;
  }
  auto& volume = *volumes_[separate ? 1 : 0];
  if (const auto error = hold_ancestors(volume, recovery->directory); error != ERROR_SUCCESS) return error;
  if (const auto error = hold_file(1, volume, recovery->directory, LR"(\Winre.wim)", hash);
      error != ERROR_SUCCESS) return error;
  if (const auto error = hold_file(2, volume, recovery->directory, LR"(\boot.sdi)", hash);
      error != ERROR_SUCCESS) return error;
  if(separate && equal_ntfs_path(recovery->directory,winre_recovery_directory)){
    if(const auto error=hold_file(3,volume,recovery->directory,LR"(\ReAgent.xml)",hash);
        error!=ERROR_SUCCESS)return error;
  }
  if (const auto error = hash.close(); error != ERROR_SUCCESS) return error;
  stage_ = EspNtfsStage::final_check;
  if (const auto error = revalidate(); error != ERROR_SUCCESS) return error;
  recovery_index_ = recovery->index;
  recovery_loader_ = fields.recovery_bcd_guid;
  recovery_directory_ = recovery->directory;
  ready_ = true;
  return ERROR_SUCCESS;
}

std::optional<EspWinReRegistration> EspNtfsInputs::registration() const noexcept {
  if (!ready_ || windows_index_ >= source_.volumes.size() ||
      recovery_index_ >= source_.volumes.size()) return std::nullopt;
  return EspWinReRegistration{source_.disk_id, source_.volumes[windows_index_].partition.id,
      source_.volumes[recovery_index_].partition.id, recovery_loader_.data(),
      recovery_directory_};
}

std::optional<esp_native_acquisition::EspNtfsEvidence>
EspNtfsInputs::evidence() const noexcept {
  using Evidence=esp_native_acquisition::EspNtfsEvidence;
  if (!registration() || revalidate()!=ERROR_SUCCESS ||
      recovery_loader_.back()!=L'\0' ||
      std::wstring_view(recovery_loader_.data()).size()!=38U ||
      recovery_directory_.empty() ||
      recovery_directory_.size()>=Evidence{}.recovery_directory.size())
    return std::nullopt;
  Evidence result{};
  static_assert(sizeof(GUID)==result.disk_id.size());
  std::memcpy(result.disk_id.data(),&source_.disk_id,sizeof(GUID));
  std::memcpy(result.esp_partition_id.data(),&source_.esp.partition.id,sizeof(GUID));
  std::memcpy(result.windows_partition_id.data(),
      &source_.volumes[windows_index_].partition.id,sizeof(GUID));
  std::memcpy(result.recovery_partition_id.data(),
      &source_.volumes[recovery_index_].partition.id,sizeof(GUID));
  result.recovery_loader_id=recovery_loader_;
  std::copy(recovery_directory_.begin(),recovery_directory_.end(),
      result.recovery_directory.begin());
  for (std::size_t i=0;i<result.files.size();++i) {
    if (!files_[i] || files_[i]->stamp.length==0U ||
        std::all_of(digests_[i].begin(),digests_[i].end(),
            [](std::byte value){return value==std::byte{};})) return std::nullopt;
    result.files[i]={files_[i]->stamp.length,digests_[i]};
  }
  if(files_[3]){
    if(files_[3]->stamp.length==0U || std::ranges::all_of(digests_[3],
        [](std::byte value){return value==std::byte{};}))return std::nullopt;
    result.recovery_xml=Evidence::File{files_[3]->stamp.length,digests_[3]};
  }
  return result;
}

DWORD EspNtfsInputs::revalidate() const noexcept {
  if (!active() || !set_.revalidate(set_.context)) return ERROR_INVALID_STATE;
  std::array<wchar_t, 64> windows{};
  if (const auto error = running_windows_volume(windows); error != ERROR_SUCCESS) return error;
  if (esp_ntfs_windows_role(set_.mappings, source_.volumes, source_.esp.disk_number,
      windows.data()) != windows_index_) return ERROR_INVALID_DATA;
  for (const auto& volume : volumes_) {
    if (!volume) continue;
    if (const auto error = verify_volume(*volume); error != ERROR_SUCCESS) return error;
  }
  for (const auto& ancestor : ancestors_) {
    if (!ancestor) break;
    Stamp actual;
    if (const auto error = observe(*ancestor, true, actual); error != ERROR_SUCCESS) return error;
    if (actual != ancestor->stamp) return ERROR_FILE_INVALID;
  }
  for (std::size_t i=0;i<files_.size();++i) {
    const auto& file=files_[i];
    if (!file) {
      if(i==3U)continue;
      return ERROR_INVALID_STATE;
    }
    Stamp actual;
    if (const auto error = observe(*file, false, actual); error != ERROR_SUCCESS) return error;
    if (actual != file->stamp) return ERROR_FILE_INVALID;
  }
  return active() && set_.revalidate(set_.context) ? ERROR_SUCCESS : ERROR_INVALID_STATE;
}

}
