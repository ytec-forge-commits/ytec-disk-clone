#include "ytec/diskmodel/physical_disk.h"
#include "ytec/diskmodel/inventory_formatter.h"

#include <Windows.h>
#include <winioctl.h>
#include <algorithm>
#include <cstring>

namespace ytec::diskmodel {
namespace {

clonecore::Error descriptor_error(const clonecore::ErrorCode code) {
  return {.code = code, .native_code = ERROR_INVALID_DATA,
          .operation = L"opened physical storage descriptor identity",
          .message = L"opened handleのモデル／シリアル末尾が不明、不正、または再識別結果と一致しません"};
}

std::string trim(std::string text) {
  const auto space = [](const unsigned char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
  };
  const auto first = std::find_if_not(text.begin(), text.end(), space);
  const auto last = std::find_if_not(text.rbegin(), text.rend(), space).base();
  return first < last ? std::string(first, last) : std::string{};
}

clonecore::Result<std::string> text_at(
    const std::span<const std::byte> bytes, const DWORD offset) {
  if (offset == 0U) { return clonecore::Result<std::string>::success({}); }
  if (offset < offsetof(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties) || offset >= bytes.size()) {
    return clonecore::Result<std::string>::failure(descriptor_error(clonecore::ErrorCode::invalid_data));
  }
  const char* first = reinterpret_cast<const char*>(bytes.data() + offset);
  const auto* last = static_cast<const char*>(std::memchr(first, '\0', bytes.size() - offset));
  if (!last || last - first > 4096 ||
      !std::all_of(first, last, [](const unsigned char byte) {
        return (byte >= 0x20U && byte <= 0x7EU) || byte == '\t' || byte == '\r' || byte == '\n';
      })) {
    return clonecore::Result<std::string>::failure(descriptor_error(clonecore::ErrorCode::invalid_data));
  }
  return clonecore::Result<std::string>::success(trim(std::string(first, last)));
}

}  // namespace

clonecore::Status validate_opened_physical_descriptor_identity(
    const DiskInfo& expected, const std::span<const std::byte> bytes) {
  if (bytes.size() < sizeof(STORAGE_DEVICE_DESCRIPTOR) || bytes.size() > 1024U * 1024U) {
    return clonecore::Status::failure(descriptor_error(clonecore::ErrorCode::invalid_data));
  }
  STORAGE_DEVICE_DESCRIPTOR descriptor{};
  std::memcpy(&descriptor, bytes.data(), sizeof(descriptor));
  if (descriptor.Size < sizeof(descriptor) || descriptor.Size > bytes.size() ||
      descriptor.Version < offsetof(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties)) {
    return clonecore::Status::failure(descriptor_error(clonecore::ErrorCode::invalid_data));
  }
  auto bounded = bytes.first(descriptor.Size);
  auto vendor = text_at(bounded, descriptor.VendorIdOffset);
  auto product = text_at(bounded, descriptor.ProductIdOffset);
  auto serial = text_at(bounded, descriptor.SerialNumberOffset);
  if (!vendor || !product || !serial) {
    return clonecore::Status::failure(!vendor ? vendor.error() : !product ? product.error() : serial.error());
  }
  const auto model = trim(vendor.value() + (vendor.value().empty() ? "" : " ") + product.value());
  const std::wstring wide_model(model.begin(), model.end());
  if (model.empty() || expected.model != wide_model ||
      expected.serial_suffix != mask_serial_suffix(serial.value())) {
    return clonecore::Status::failure(descriptor_error(clonecore::ErrorCode::identity_mismatch));
  }
  return clonecore::success_status();
}
}  // namespace ytec::diskmodel
