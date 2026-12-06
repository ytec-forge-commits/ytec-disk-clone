#pragma once

#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/bootrepair/winre_metadata_transaction.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <span>

namespace ytec::bootrepair::detail {
// The launch check runs immediately before CreateProcess; later checks never start a second writer.
[[nodiscard]] std::unique_ptr<IProcessRunner> make_recovery_boot_process_runner(
    std::wstring pinned_executable, std::function<clonecore::Status()> before_launch, std::function<clonecore::Status()> check_owner,
    DWORD interval_ms = 100);
[[nodiscard]] clonecore::Result<clonecore::UniqueHandle> create_private_recovery_efi(
    HANDLE recovery_root, PSECURITY_DESCRIPTOR security);
[[nodiscard]] clonecore::Status verify_empty_recovery_efi(HANDLE owned);
// Enumerates the held directory without following or opening its entries.
[[nodiscard]] clonecore::Status verify_fresh_recovery_boot_root(HANDLE root);
[[nodiscard]] clonecore::Status verify_recovery_boot_names(HANDLE root, HANDLE owned_efi);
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
