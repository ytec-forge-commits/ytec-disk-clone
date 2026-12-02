#ifdef _MSC_VER
// Windows SDK 10.0.26100 has a value-incompatible SAL annotation on
// RegOpenKeyExW parameter 3, also handled in DiskModel/system_disk.cpp.
#pragma warning(disable : 6553)
#endif

#include "ytec/windowsapp/online_restore_resume_storage.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"

#include <Windows.h>
#include <Wbemidl.h>
#include <winioctl.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace ytec::windowsapp {
namespace {

clonecore::Error native_error(const DWORD code, std::wstring operation) {
  return {.code = clonecore::ErrorCode::query_failed,
          .native_code = code,
          .operation = std::move(operation),
          .message = L"実行中Windowsと保護ボリュームの読取り専用照会を完了できません"};
}

template <typename T>
clonecore::Result<T> failure(const DWORD code, std::wstring operation) {
  return clonecore::Result<T>::failure(native_error(code, std::move(operation)));
}

template <typename T>
struct ComRelease final {
  void operator()(T* value) const noexcept { if (value) { value->Release(); } }
};
template <typename T> using ComPointer = std::unique_ptr<T, ComRelease<T>>;
struct ComApartment final {
  HRESULT status{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
  ~ComApartment() { if (status == S_OK || status == S_FALSE) { CoUninitialize(); } }
};
struct Bstr final {
  BSTR value{};
  explicit Bstr(const wchar_t* text) : value(SysAllocString(text)) {}
  ~Bstr() { SysFreeString(value); }
  Bstr(const Bstr&) = delete;
  Bstr& operator=(const Bstr&) = delete;
};
struct Variant final {
  VARIANT value{};
  Variant() { VariantInit(&value); }
  ~Variant() { VariantClear(&value); }
  Variant(const Variant&) = delete;
  Variant& operator=(const Variant&) = delete;
};

clonecore::Status require_normal_windows_administrator() {
  HKEY pe_key{};
  const LSTATUS pe_status = RegOpenKeyExW(
      HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\MiniNT",
      0U, KEY_QUERY_VALUE, &pe_key);
  if (pe_key) { RegCloseKey(pe_key); }
  if (pe_status != ERROR_FILE_NOT_FOUND && pe_status != ERROR_PATH_NOT_FOUND) {
    return failure<std::monostate>(
        pe_status == ERROR_SUCCESS ? ERROR_NOT_SUPPORTED : static_cast<DWORD>(pe_status),
        L"Windows restore resume actual host");
  }
  SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
  PSID admin_sid{};
  if (!AllocateAndInitializeSid(&authority, 2U, SECURITY_BUILTIN_DOMAIN_RID,
                               DOMAIN_ALIAS_RID_ADMINS, 0U, 0U, 0U, 0U, 0U, 0U,
                               &admin_sid)) {
    return failure<std::monostate>(GetLastError(), L"Windows restore resume admin SID");
  }
  BOOL member = FALSE;
  const BOOL queried = CheckTokenMembership(nullptr, admin_sid, &member);
  const DWORD status = queried ? ERROR_SUCCESS : GetLastError();
  FreeSid(admin_sid);
  if (!queried || !member) {
    return failure<std::monostate>(queried ? ERROR_PRIVILEGE_NOT_HELD : status,
                                  L"Windows restore resume actual administrator");
  }
  return clonecore::success_status();
}

clonecore::Result<std::optional<bool>> read_bool(
    IWbemClassObject& object, const wchar_t* name) {
  Variant property;
  const HRESULT status = object.Get(name, 0L, &property.value, nullptr, nullptr);
  if (FAILED(status)) {
    return failure<std::optional<bool>>(static_cast<DWORD>(status), L"Windows protected volume flag");
  }
  if (property.value.vt == VT_NULL || property.value.vt == VT_EMPTY) {
    return clonecore::Result<std::optional<bool>>::success(std::nullopt);
  }
  if (property.value.vt != VT_BOOL ||
      (property.value.boolVal != VARIANT_TRUE && property.value.boolVal != VARIANT_FALSE)) {
    return failure<std::optional<bool>>(ERROR_INVALID_DATA, L"Windows protected volume Boolean type");
  }
  return clonecore::Result<std::optional<bool>>::success(property.value.boolVal == VARIANT_TRUE);
}

clonecore::Result<std::vector<OnlineRestoreResumeVolumeRoleV1>> query_volume_roles() {
  using Roles = std::vector<OnlineRestoreResumeVolumeRoleV1>;
  ComApartment apartment;
  if (FAILED(apartment.status) && apartment.status != RPC_E_CHANGED_MODE) {
    return failure<Roles>(static_cast<DWORD>(apartment.status), L"Windows volume COM initialization");
  }
  IWbemLocator* locator_raw{};
  HRESULT status = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IWbemLocator, reinterpret_cast<void**>(&locator_raw));
  ComPointer<IWbemLocator> locator(locator_raw);
  if (FAILED(status) || !locator) {
    return failure<Roles>(static_cast<DWORD>(status), L"Windows volume WMI locator");
  }
  Bstr name_space(L"ROOT\\CIMV2");
  if (!name_space.value) { return failure<Roles>(ERROR_OUTOFMEMORY, L"Windows volume namespace"); }
  IWbemServices* services_raw{};
  status = locator->ConnectServer(name_space.value, nullptr, nullptr, nullptr,
                                 WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &services_raw);
  ComPointer<IWbemServices> services(services_raw);
  if (FAILED(status) || !services) {
    return failure<Roles>(static_cast<DWORD>(status), L"Windows local volume WMI connection");
  }
  status = CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                            nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                            nullptr, EOAC_NONE);
  if (FAILED(status)) {
    return failure<Roles>(static_cast<DWORD>(status), L"Windows volume WMI proxy");
  }
  Bstr language(L"WQL");
  Bstr query(L"SELECT DeviceID, DriveType, BootVolume, SystemVolume, PageFilePresent FROM Win32_Volume");
  if (!language.value || !query.value) { return failure<Roles>(ERROR_OUTOFMEMORY, L"Windows volume query"); }
  IEnumWbemClassObject* enumeration_raw{};
  status = services->ExecQuery(language.value, query.value,
                              WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                              nullptr, &enumeration_raw);
  ComPointer<IEnumWbemClassObject> enumeration(enumeration_raw);
  if (FAILED(status) || !enumeration) {
    return failure<Roles>(static_cast<DWORD>(status), L"Windows volume WMI enumeration");
  }
  Roles roles;
  const ULONGLONG started = GetTickCount64();
  for (;;) {
    if (GetTickCount64() - started > 30000U || roles.size() >= 4096U) {
      return failure<Roles>(ERROR_TIMEOUT, L"Windows volume enumeration bound");
    }
    IWbemClassObject* row_raw{};
    ULONG returned{};
    status = enumeration->Next(2000L, 1U, &row_raw, &returned);
    ComPointer<IWbemClassObject> row(row_raw);
    if (status == static_cast<HRESULT>(WBEM_S_FALSE) && returned == 0U && !row) { break; }
    if (status != static_cast<HRESULT>(WBEM_S_NO_ERROR) || returned != 1U || !row) {
      return failure<Roles>(static_cast<DWORD>(status), L"Windows volume complete enumeration");
    }
    Variant type;
    status = row->Get(L"DriveType", 0L, &type.value, nullptr, nullptr);
    if (FAILED(status) || (type.value.vt != VT_I4 && type.value.vt != VT_UI4) ||
        (type.value.vt == VT_I4 && type.value.lVal < 0L)) {
      return failure<Roles>(ERROR_INVALID_DATA, L"Windows volume drive type");
    }
    OnlineRestoreResumeVolumeRoleV1 role{
        .drive_type = type.value.vt == VT_UI4 ? type.value.ulVal
            : static_cast<std::uint32_t>(type.value.lVal),
    };
    auto boot = read_bool(*row, L"BootVolume");
    auto system = read_bool(*row, L"SystemVolume");
    auto pagefile = read_bool(*row, L"PageFilePresent");
    if (!boot || !system || !pagefile) {
      return clonecore::Result<Roles>::failure(!boot ? boot.error() : !system ? system.error() : pagefile.error());
    }
    role.boot_volume = boot.take_value();
    role.system_volume = system.take_value();
    role.pagefile_present = pagefile.take_value();
    if (role.boot_volume.value_or(false) || role.system_volume.value_or(false) ||
        role.pagefile_present.value_or(false)) {
      Variant identifier;
      status = row->Get(L"DeviceID", 0L, &identifier.value, nullptr, nullptr);
      if (FAILED(status) || identifier.value.vt != VT_BSTR || !identifier.value.bstrVal ||
          SysStringLen(identifier.value.bstrVal) != 49U) {
        return failure<Roles>(ERROR_INVALID_DATA, L"Windows protected volume identifier");
      }
      role.volume_guid.assign(identifier.value.bstrVal, 49U);
    }
    roles.push_back(std::move(role));
  }
  return clonecore::Result<Roles>::success(std::move(roles));
}

clonecore::Result<DISK_EXTENT> observe_single_extent(const HANDLE volume) {
  alignas(VOLUME_DISK_EXTENTS) std::array<std::byte, sizeof(VOLUME_DISK_EXTENTS)> buffer{};
  DWORD returned{};
  if (!DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0U,
                       buffer.data(), static_cast<DWORD>(buffer.size()), &returned, nullptr)) {
    return failure<DISK_EXTENT>(GetLastError(), L"Windows protected volume extents");
  }
  const auto* extents = reinterpret_cast<const VOLUME_DISK_EXTENTS*>(buffer.data());
  if (returned < offsetof(VOLUME_DISK_EXTENTS, Extents) + sizeof(DISK_EXTENT) ||
      returned > buffer.size() || extents->NumberOfDiskExtents != 1U ||
      extents->Extents[0].StartingOffset.QuadPart < 0 || extents->Extents[0].ExtentLength.QuadPart <= 0) {
    return failure<DISK_EXTENT>(ERROR_NOT_SUPPORTED, L"Windows protected volume single physical extent");
  }
  STORAGE_DEVICE_NUMBER device{};
  returned = 0U;
  if (!DeviceIoControl(volume, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0U,
                       &device, sizeof(device), &returned, nullptr)) {
    return failure<DISK_EXTENT>(GetLastError(), L"Windows protected volume independent device number");
  }
  if (returned != sizeof(device) || device.DeviceType != FILE_DEVICE_DISK ||
      device.DeviceNumber != extents->Extents[0].DiskNumber || device.PartitionNumber == 0U ||
      device.PartitionNumber == MAXDWORD) {
    return failure<DISK_EXTENT>(ERROR_INVALID_DATA, L"Windows protected volume extent/device agreement");
  }
  return clonecore::Result<DISK_EXTENT>::success(extents->Extents[0]);
}

clonecore::Result<restoreresume::OpenedResumeStorageDomainV1> open_protected_volume_domain(
    const std::wstring& identifier) {
  using Domain = restoreresume::OpenedResumeStorageDomainV1;
  if (identifier.size() != 49U || !identifier.starts_with(L"\\\\?\\Volume{") ||
      !identifier.ends_with(L"}\\") || identifier.find(L'\0') != std::wstring::npos) {
    return failure<Domain>(ERROR_BAD_PATHNAME, L"Windows protected volume canonical GUID");
  }
  GUID parsed{};
  const auto guid = identifier.substr(10U, 38U);
  if (FAILED(CLSIDFromString(guid.c_str(), &parsed)) || parsed == GUID{}) {
    return failure<Domain>(ERROR_INVALID_DATA, L"Windows protected volume GUID syntax");
  }
  const auto device_path = identifier.substr(0U, identifier.size() - 1U);
  clonecore::UniqueHandle volume(CreateFileW(device_path.c_str(), 0U,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!volume) { return failure<Domain>(GetLastError(), L"Windows protected volume read-only open"); }
  auto before = observe_single_extent(volume.get());
  if (!before) { return clonecore::Result<Domain>::failure(before.error()); }
  auto inventory = diskmodel::make_windows_disk_inventory_provider();
  if (!inventory) { return failure<Domain>(ERROR_OUTOFMEMORY, L"Windows protected physical inventory"); }
  auto disks = inventory->enumerate();
  if (!disks || !disks.value().issues.empty()) {
    return disks ? failure<Domain>(ERROR_INVALID_DATA, L"Windows protected inventory diagnostics")
        : clonecore::Result<Domain>::failure(disks.error());
  }
  const auto matches = [&](const diskmodel::DiskInfo& disk) {
    return disk.disk_number == before.value().DiskNumber;
  };
  if (std::count_if(disks.value().disks.begin(), disks.value().disks.end(), matches) != 1) {
    return failure<Domain>(ERROR_DEVICE_NOT_CONNECTED, L"Windows protected volume unique inventory mapping");
  }
  const auto disk = std::find_if(disks.value().disks.begin(), disks.value().disks.end(), matches);
  auto identity = diskmodel::make_stable_disk_identity(*disk, disk->is_system_disk);
  if (!identity) { return clonecore::Result<Domain>::failure(identity.error()); }
  auto domain = restoreresume::observe_windows_resume_physical_storage_domain_v1(identity.value());
  if (!domain) { return domain; }
  auto after = observe_single_extent(volume.get());
  if (!after) { return clonecore::Result<Domain>::failure(after.error()); }
  if (before.value().DiskNumber != after.value().DiskNumber ||
      before.value().StartingOffset.QuadPart != after.value().StartingOffset.QuadPart ||
      before.value().ExtentLength.QuadPart != after.value().ExtentLength.QuadPart) {
    return failure<Domain>(ERROR_DEVICE_NOT_CONNECTED, L"Windows protected opened volume backing drift");
  }
  return domain;
}

}  // namespace

clonecore::Result<OnlineRestoreResumeHostStorageV1>
observe_online_restore_resume_windows_host_storage_v1() {
  try {
  auto host = require_normal_windows_administrator();
  if (!host) { return clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(host.error()); }
  std::vector<wchar_t> directory(32768U);
  const UINT length = GetSystemWindowsDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
  if (length == 0U || length >= directory.size()) {
    return failure<OnlineRestoreResumeHostStorageV1>(length == 0U ? GetLastError() : ERROR_FILENAME_EXCED_RANGE,
                                                    L"Windows actual system directory");
  }
  auto running = restoreresume::observe_windows_resume_path_storage_domain_v1(
      std::wstring(directory.data(), length), restoreresume::ResumeStoragePathRole::protected_host_directory);
  if (!running) { return clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(running.error()); }
  auto roles = query_volume_roles();
  if (!roles) { return clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(roles.error()); }
  auto identifiers = evaluate_online_restore_resume_protected_volumes_v1(roles.value());
  if (!identifiers) { return clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(identifiers.error()); }
  OnlineRestoreResumeHostStorageV1 observation{
      .environment = operationcore::OperationEnvironment::windows,
      .administrator = true,
      .running_windows = running.take_value(),
  };
  for (const auto& identifier : identifiers.value()) {
    auto opened = open_protected_volume_domain(identifier);
    if (!opened || !opened.value().identity_from_open_handles) {
      return opened ? failure<OnlineRestoreResumeHostStorageV1>(ERROR_INVALID_DATA, L"Windows protected opened domain")
          : clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(opened.error());
    }
    observation.protected_storage.push_back(opened.value().storage_identity_hash);
  }
  std::sort(observation.protected_storage.begin(), observation.protected_storage.end());
  observation.protected_storage.erase(
      std::unique(observation.protected_storage.begin(), observation.protected_storage.end()),
      observation.protected_storage.end());
  observation.complete_protected_volume_query = true;
  observation.all_protected_identities_from_open_handles = true;
  return clonecore::Result<OnlineRestoreResumeHostStorageV1>::success(std::move(observation));
  } catch (const std::bad_alloc&) {
    return failure<OnlineRestoreResumeHostStorageV1>(ERROR_NOT_ENOUGH_MEMORY, L"Windows protected storage allocation");
  }
}

clonecore::Result<OnlineRestoreResumeStoragePlatformV1>
make_online_restore_resume_windows_storage_platform_v1() {
  return make_online_restore_resume_storage_platform_v1({
      .observe_host = observe_online_restore_resume_windows_host_storage_v1,
      .observe_path = restoreresume::observe_windows_resume_path_storage_domain_v1,
      .observe_target = restoreresume::observe_windows_resume_physical_storage_domain_v1,
  });
}

}  // namespace ytec::windowsapp
