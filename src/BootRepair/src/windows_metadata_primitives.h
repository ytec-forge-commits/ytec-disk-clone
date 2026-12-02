#pragma once

#include "ytec/bootrepair/winre_metadata_transaction.h"
#include <Windows.h>

namespace ytec::bootrepair::detail {
[[nodiscard]] clonecore::Result<BcdStoreFileIdentity> metadata_file_identity(HANDLE file);
[[nodiscard]] clonecore::Result<BcdStoreFileIdentity> metadata_file_identity_allow_empty(HANDLE file);
[[nodiscard]] clonecore::Result<WinReMetadataFile>
observe_ntfs_bcd_scratch_member(HANDLE file,std::size_t index);
[[nodiscard]] clonecore::Result<WinReImageSha256> metadata_file_sha256(HANDLE file,std::uint64_t length);
[[nodiscard]] clonecore::Status metadata_rename_no_replace(
    HANDLE file,HANDLE parent,std::wstring_view name);
}  // namespace ytec::bootrepair::detail
