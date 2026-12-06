#pragma once

#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/bootrepair/winre_metadata_transaction.h"
#include <Windows.h>
#include <span>

namespace ytec::bootrepair::detail {
[[nodiscard]] bool matches_snapshot_xml(
    std::span<const std::byte> xml, const CloneWinReFileContent& evidence);
[[nodiscard]] clonecore::Result<BcdStoreFileIdentity> metadata_file_identity(HANDLE file);
[[nodiscard]] clonecore::Result<BcdStoreFileIdentity> metadata_file_identity_allow_empty(HANDLE file);
[[nodiscard]] clonecore::Result<WinReMetadataFile>
observe_ntfs_bcd_scratch_member(HANDLE file,std::size_t index);
[[nodiscard]] clonecore::Result<WinReImageSha256> metadata_file_sha256(HANDLE file,std::uint64_t length);
[[nodiscard]] clonecore::Status metadata_rename_no_replace(
    HANDLE file,HANDLE parent,std::wstring_view name);
}  // namespace ytec::bootrepair::detail
