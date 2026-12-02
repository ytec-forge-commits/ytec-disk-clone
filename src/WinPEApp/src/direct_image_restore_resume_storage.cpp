#include "ytec/winpeapp/direct_image_restore_resume_storage.h"
#include "ytec/winpeapp/direct_image_create_resume.h"
#include "ytec/winpeapp/active_rescue_media.h"
#include "ytec/diskmodel/physical_disk.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>
namespace ytec::winpeapp {
namespace {
constexpr std::size_t kMaximumPathCharacters = 32U * 1024U;
clonecore::Error storage_error(
    const clonecore::ErrorCode code,
    const DWORD native_code,
    std::wstring operation,
    std::wstring message) {
  return {
      .code = code,
      .native_code = native_code,
      .operation = std::move(operation),
      .message = std::move(message),
  };
}

template <typename T>
clonecore::Result<T> failure(
    const clonecore::ErrorCode code,
    const DWORD native_code,
    std::wstring operation,
    std::wstring message) {
  return clonecore::Result<T>::failure(storage_error(
      code,
      native_code,
      std::move(operation),
      std::move(message)));
}

template <std::size_t Size>
bool all_zero(const std::array<std::byte, Size>& value) noexcept {
  return std::all_of(value.begin(), value.end(), [](const std::byte byte) {
    return byte == std::byte{0};
  });
}

bool equals_ordinal_ignore_case(
    const std::wstring_view left,
    const std::wstring_view right) noexcept {
  return left.size() == right.size() &&
      left.size() <=
          static_cast<std::size_t>((std::numeric_limits<int>::max)()) &&
      CompareStringOrdinal(
          left.data(),
          static_cast<int>(left.size()),
          right.data(),
          static_cast<int>(right.size()),
          TRUE) == CSTR_EQUAL;
}

struct ImageCreateStorageBindingState final {
  std::mutex mutex;
  std::optional<DirectImageCreateResumeStorageProof> selected;
};

clonecore::Result<std::wstring> current_data_directory() {
  std::vector<wchar_t> module(kMaximumPathCharacters, L'\0');
  const DWORD length = GetModuleFileNameW(
      nullptr, module.data(), static_cast<DWORD>(module.size()));
  if (length == 0U || length >= module.size()) {
    return clonecore::Result<std::wstring>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::query_failed,
            L"PE Resume executable path",
            length == 0U ? GetLastError() : ERROR_FILENAME_EXCED_RANGE));
  }
  return clonecore::Result<std::wstring>::success(
      (std::filesystem::path(std::wstring(module.data(), length))
           .parent_path() /
       L"data")
          .wstring());
}

}  // namespace

clonecore::Result<DirectImageRestoreResumeStoragePlatformV1>
make_direct_image_restore_windows_storage_platform_v1() {
  return make_direct_image_restore_resume_storage_platform_v1({
      .observe_path_storage =
          observe_windows_resume_path_storage_domain_v1,
      .observe_locked_target_storage =
          observe_windows_resume_physical_storage_domain_v1,
      .observe_active_rescue_storage = []() {
        auto active = query_active_rescue_media_storage_with_windows_apis();
        if (!active) {
          return clonecore::Result<OpenedResumeStorageDomainV1>::failure(
              active.error());
        }
        if (!active.value().marker_identity_from_open_handle) {
          return failure<OpenedResumeStorageDomainV1>(
              clonecore::ErrorCode::identity_mismatch,
              ERROR_FILE_INVALID,
              L"PE Resume active rescue marker",
              L"active rescue markerをopened handleから識別できません");
        }
        auto domain = active.value().physical_identity
            ? observe_windows_resume_physical_storage_domain_v1(
                  *active.value().physical_identity)
            : observe_windows_resume_path_storage_domain_v1(
                  active.value().marker_path,
                  ResumeStoragePathRole::active_rescue);
        if (!domain) {
          return domain;
        }
        auto rechecked =
            query_active_rescue_media_storage_with_windows_apis();
        if (!rechecked ||
            !rechecked.value().marker_identity_from_open_handle ||
            rechecked.value().drive_type != active.value().drive_type ||
            !equals_ordinal_ignore_case(
                rechecked.value().marker_path,
                active.value().marker_path) ||
            rechecked.value().physical_identity.has_value() !=
                active.value().physical_identity.has_value()) {
          if (!rechecked) {
            return clonecore::Result<
                OpenedResumeStorageDomainV1>::failure(
                rechecked.error());
          }
          return failure<OpenedResumeStorageDomainV1>(
              clonecore::ErrorCode::identity_mismatch,
              ERROR_DEVICE_NOT_CONNECTED,
              L"PE Resume active rescue storage recheck",
              L"opened storage domain照会中にactive rescue markerまたはmedia classが変化しました");
        }
        if (active.value().physical_identity) {
          const auto same = clonecore::validate_stable_identity(
              *active.value().physical_identity,
              *rechecked.value().physical_identity,
              L"PE Resume active rescue physical storage recheck");
          if (!same) {
            return clonecore::Result<
                OpenedResumeStorageDomainV1>::failure(same.error());
          }
        }
        return domain;
      },
  });
}

clonecore::Result<DirectImageCreateResumeStoragePlatformV1>
make_direct_image_create_windows_resume_storage_platform_v1() {
  auto state = std::make_shared<ImageCreateStorageBindingState>();
  operationcore::WindowsResumeDataBackingProbe backing =
      [state](
          const std::wstring& data_directory,
          const std::optional<operationcore::ResumeSlotRecord>&) {
        auto data = observe_windows_resume_path_storage_domain_v1(
            data_directory, ResumeStoragePathRole::checkpoint_data);
        if (!data) {
          return clonecore::Result<
              operationcore::WindowsResumeDataBackingProof>::failure(
              data.error());
        }
        bool separated = false;
        {
          std::scoped_lock lock(state->mutex);
          if (state->selected) {
            separated = data.value().persistent_checkpoint_backing &&
                data.value().storage_identity_hash ==
                    state->selected->checkpoint_storage_identity_hash &&
                data.value().storage_identity_hash !=
                    state->selected->source_storage_identity_hash &&
                data.value().storage_identity_hash !=
                    state->selected->destination_storage_identity_hash;
          }
        }
        return clonecore::Result<
            operationcore::WindowsResumeDataBackingProof>::success({
            .backing_storage_identity_hash =
                data.value().storage_identity_hash,
            .identity_from_open_handle =
                data.value().identity_from_open_handles,
            .separated_from_source = separated,
        });
      };
  DirectImageCreateResumeStorageProbe storage =
      [state](
          const DirectImageCreateRequest& request,
          const std::optional<operationcore::ResumeSlotRecord>&) {
        auto data_path = current_data_directory();
        if (!data_path) {
          return clonecore::Result<
              DirectImageCreateResumeStorageProof>::failure(
              data_path.error());
        }
        auto data = observe_windows_resume_path_storage_domain_v1(
            data_path.value(), ResumeStoragePathRole::checkpoint_data);
        auto source_identity = diskmodel::make_stable_disk_identity(
            request.selected_source,
            request.selected_source.is_system_disk);
        if (!data || !source_identity) {
          return clonecore::Result<
              DirectImageCreateResumeStorageProof>::failure(
              data ? source_identity.error() : data.error());
        }
        auto source = observe_windows_resume_physical_storage_domain_v1(
            source_identity.value());
        if (!source) {
          return clonecore::Result<
              DirectImageCreateResumeStorageProof>::failure(
              source.error());
        }
        const std::filesystem::path output(request.final_path);
        if (!output.has_parent_path() || output.parent_path().empty()) {
          return failure<DirectImageCreateResumeStorageProof>(
              clonecore::ErrorCode::invalid_argument,
              ERROR_BAD_PATHNAME,
              L"PE image-create output parent",
              L"完成名を含む既存の絶対保存先ディレクトリが必要です");
        }
        auto destination = observe_windows_resume_path_storage_domain_v1(
            output.parent_path().wstring(),
            ResumeStoragePathRole::image_output_parent);
        if (!destination) {
          return clonecore::Result<
              DirectImageCreateResumeStorageProof>::failure(
              destination.error());
        }
        DirectImageCreateResumeStorageProof proof{
            .checkpoint_storage_identity_hash =
                data.value().storage_identity_hash,
            .source_storage_identity_hash =
                source.value().storage_identity_hash,
            .destination_storage_identity_hash =
                destination.value().storage_identity_hash,
            .all_identities_from_open_handles =
                data.value().identity_from_open_handles &&
                source.value().identity_from_open_handles &&
                destination.value().identity_from_open_handles,
        };
        if (!data.value().persistent_checkpoint_backing ||
            !proof.all_identities_from_open_handles ||
            all_zero(proof.checkpoint_storage_identity_hash) ||
            all_zero(proof.source_storage_identity_hash) ||
            all_zero(proof.destination_storage_identity_hash) ||
            proof.checkpoint_storage_identity_hash ==
                proof.source_storage_identity_hash ||
            proof.checkpoint_storage_identity_hash ==
                proof.destination_storage_identity_hash ||
            proof.source_storage_identity_hash ==
                proof.destination_storage_identity_hash) {
          return failure<DirectImageCreateResumeStorageProof>(
              clonecore::ErrorCode::unsupported_layout,
              ERROR_NOT_SUPPORTED,
              L"PE image-create opened storage separation",
              L"永続data、read-only Source、保存先を3つの別opened-storage domainとして証明できません");
        }
        {
          std::scoped_lock lock(state->mutex);
          state->selected = proof;
        }
        return clonecore::Result<
            DirectImageCreateResumeStorageProof>::success(proof);
      };
  DirectImageCreateResumeSlotPlatformFactory factory =
      [backing](std::vector<operationcore::WindowsResumeOwnedObject> objects) {
        return operationcore::
            make_current_executable_windows_resume_slot_platform(
                backing, std::nullopt, std::move(objects));
      };
  return clonecore::Result<
      DirectImageCreateResumeStoragePlatformV1>::success({
      .prove_data_backing = std::move(backing),
      .prove_image_create_storage = std::move(storage),
      .make_bound_slot_platform = std::move(factory),
  });
}

}  // namespace ytec::winpeapp
