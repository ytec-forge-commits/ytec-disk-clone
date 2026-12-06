#include "ytec/bootrepair/winre_metadata_windows.h"
#include "../../src/BootRepair/src/windows_metadata_primitives.h"
#include "ytec/clonecore/unique_handle.h"

#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;

void check(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

class Guard final : public bootrepair::IWinReRegistrationTargetGuard {
 public:
  clonecore::Status revalidate_target() override {
    ++calls;
    return clonecore::Status::failure({
        .code = clonecore::ErrorCode::verification_failed,
        .operation = L"Synthetic guard refusal"});
  }
  unsigned calls{};
};

bootrepair::WindowsEspBcdStoreMembersRequest request() {
  bootrepair::WindowsEspBcdStoreMembersRequest result;
  result.target.disk_number = 71;
  result.target.size_bytes = 64ULL * 1024 * 1024;
  result.directory.volume_name = L"\\\\?\\Volume{00000000-0000-0000-0000-000000000071}\\";
  result.directory.volume_serial_number = 71;
  result.directory.location = {71, 1024 * 1024, 32ULL * 1024 * 1024, L"FAT32"};
  result.directory.relative_directory = L"EFI\\Microsoft\\Boot";
  return result;
}

void invalid_scope_refuses_before_guard_or_io() {
  auto input = request();
  Guard guard;
  input.directory.location.file_system = L"NTFS";
  check(!bootrepair::open_windows_esp_bcd_store_members(input, guard),
        "Non-FAT32 ESP must refuse");
  check(guard.calls == 0, "Invalid filesystem must refuse before guard or I/O");
  input = request();
  input.directory.relative_directory = L"EFI\\Foreign\\Boot";
  check(!bootrepair::open_windows_esp_bcd_store_members(input, guard),
        "Foreign directory must refuse");
  check(guard.calls == 0, "Invalid path must refuse before guard or I/O");
}

void valid_scope_requires_guard_before_io() {
  Guard guard;
  auto input = request();
  check(!bootrepair::open_windows_esp_bcd_store_members(input, guard),
        "Guard refusal must prevent target access");
  check(guard.calls == 1, "Guard must run before target access");
}

bootrepair::WindowsTargetRecoveryBcdScratchRequest recovery_scratch_request() {
  bootrepair::WindowsTargetRecoveryBcdScratchRequest input;
  input.recovery=request();
  input.recovery.directory.volume_name=
      L"\\\\?\\Volume{00000000-0000-0000-0000-000000000073}\\";
  input.recovery.directory.volume_serial_number=73;
  input.recovery.directory.location={71,51ULL*1024*1024,
      8ULL*1024*1024,L"NTFS"};
  input.reviewed_target.disk_size_bytes=input.recovery.target.size_bytes;
  input.reviewed_target.stable_identity_sha256[0]=std::byte{0x41};
  input.reviewed_target.disk_guid[0]=std::byte{0x11};
  input.reviewed_target.partitions[0]={
      {std::byte{0x21}},1ULL*1024*1024,32ULL*1024*1024};
  input.reviewed_target.partitions[1]={
      {std::byte{0x22}},34ULL*1024*1024,16ULL*1024*1024};
  input.reviewed_target.partitions[2]={
      {std::byte{0x23}},51ULL*1024*1024,8ULL*1024*1024};
  return input;
}

void target_recovery_scratch_requires_one_reviewed_gpt() {
  auto input=recovery_scratch_request();
  check(bootrepair::validate_windows_target_recovery_bcd_scratch_request(input).has_value(),
      "BCD scratch may live only on the reviewed target Recovery partition");
  auto invalid=input;
  invalid.recovery.directory.location.starting_offset+=512U;
  check(!bootrepair::validate_windows_target_recovery_bcd_scratch_request(invalid),
      "An unreviewed Recovery extent must refuse before access");
  invalid=input;
  invalid.reviewed_target.partitions[2]=input.reviewed_target.partitions[1];
  check(!bootrepair::validate_windows_target_recovery_bcd_scratch_request(invalid),
      "Recovery scratch cannot alias the Windows partition");
  invalid=input;
  invalid.recovery.directory.relative_directory=L"EFI\\Other\\Boot";
  check(!bootrepair::validate_windows_target_recovery_bcd_scratch_request(invalid),
      "Recovery scratch must use the fixed BCDBoot directory");
  Guard guard;
  check(!bootrepair::open_windows_target_recovery_bcd_scratch_members(invalid,guard) &&
      guard.calls==0,"Invalid scratch must refuse before target access");
  check(!bootrepair::open_windows_target_recovery_bcd_scratch_members(input,guard) &&
      guard.calls==1,"A lost target guard must prevent Recovery scratch access");
}

void target_recovery_work_copy_requires_same_target_esp() {
  bootrepair::WindowsTargetRecoveryBcdWorkCopyRequest input;
  input.transaction_id[0]=std::byte{0x74};
  input.scratch=recovery_scratch_request();
  input.target=request();
  input.scratch.recovery.target.model=L"Synthetic fixed target";
  input.scratch.recovery.target.logical_sector_size=512U;
  input.scratch.recovery.target.serial_suffix="SYNTHETIC-71";
  input.target.target=input.scratch.recovery.target;
  check(bootrepair::validate_windows_target_recovery_bcd_work_copy_request(
      input).has_value(),"One target GPT can hold Recovery scratch and ESP work");
  auto invalid=input;invalid.transaction_id={};
  check(!bootrepair::validate_windows_target_recovery_bcd_work_copy_request(
      invalid),"Zero transaction ID must not create a private work copy");
  invalid=input;invalid.target.target.disk_number=72;
  check(!bootrepair::validate_windows_target_recovery_bcd_work_copy_request(
      invalid),"A foreign ESP disk must refuse before target access");
  invalid=input;invalid.target.directory.location.starting_offset+=512U;
  check(!bootrepair::validate_windows_target_recovery_bcd_work_copy_request(
      invalid),"An unreviewed ESP extent must refuse");
  Guard guard;
  check(!bootrepair::prepare_windows_target_recovery_bcd_work_copy(
      invalid,guard) && guard.calls==0,
      "Invalid same-target handoff must refuse before target access");
  check(!bootrepair::prepare_windows_target_recovery_bcd_work_copy(
      input,guard) && guard.calls==1,
      "Target guard loss must prevent private ESP work creation");
  class ForeignRunCopy final:public bootrepair::IWindowsEspBcdRunCopy {
   public:
    explicit ForeignRunCopy(int& observed_calls):calls(observed_calls){}
    const std::wstring& run_directory() const noexcept override{return path;}
    const bootrepair::BcdStoreMemberSet& copied_members() const noexcept override{
      return members;}
    const bootrepair::WindowsEspBcdTargetRoles& target_roles() const noexcept override{
      return roles;}
    clonecore::Result<std::vector<std::byte>> bcd_snapshot() override{
      return clonecore::Result<std::vector<std::byte>>::success({});}
    clonecore::Status revalidate() override{++calls;return clonecore::success_status();}
    std::wstring path;
    bootrepair::BcdStoreMemberSet members{};
    bootrepair::WindowsEspBcdTargetRoles roles{};
    int& calls;
  };
  bootrepair::WindowsTargetRecoveryBcdExecutionRequest execution;
  execution.scratch.target_recovery={input.scratch.reviewed_target.disk_guid,
      input.scratch.reviewed_target.partitions[2].partition_guid};
  execution.scratch.target_windows={input.scratch.reviewed_target.disk_guid,
      input.scratch.reviewed_target.partitions[1].partition_guid};
  execution.scratch.target_esp={input.scratch.reviewed_target.disk_guid,
      input.scratch.reviewed_target.partitions[0].partition_guid};
  int calls{};
  auto fake=std::make_unique<ForeignRunCopy>(calls);
  check(!bootrepair::prepare_windows_esp_bcd_edited_store(
      std::move(fake),execution,guard) && calls==0 &&
      guard.calls==1,
      "Recovery editor rejects a foreign run-copy owner before target I/O");
}

void target_private_template_seed_requires_one_reviewed_gpt() {
  bootrepair::WindowsEspBcdTemplateSeedRequest seed;
  seed.transaction_id[0]=std::byte{0x72};
  seed.target=request();
  seed.windows_root.volume_name=
      L"\\\\?\\Volume{00000000-0000-0000-0000-000000000072}\\";
  seed.windows_root.location={71,34ULL*1024*1024,16ULL*1024*1024,L"NTFS"};
  seed.windows_root.volume_serial_number=72;
  seed.reviewed_target.disk_size_bytes=seed.target.target.size_bytes;
  seed.reviewed_target.disk_guid[0]=std::byte{0x11};
  seed.reviewed_target.partitions[0]={
      {std::byte{0x21}},seed.target.directory.location.starting_offset,
      seed.target.directory.location.extent_length};
  seed.reviewed_target.partitions[1]={
      {std::byte{0x22}},seed.windows_root.location.starting_offset,
      seed.windows_root.location.extent_length};
  seed.reviewed_target.partitions[2]=seed.reviewed_target.partitions[1];
  check(bootrepair::validate_windows_esp_bcd_template_seed_request(seed).has_value(),
      "One target GPT may supply its own Windows template and ESP private stage");
  auto invalid=seed;invalid.transaction_id={};
  check(!bootrepair::validate_windows_esp_bcd_template_seed_request(invalid),
      "A zero transaction ID cannot name a private target stage");
  invalid=seed;invalid.windows_root.volume_name=seed.target.directory.volume_name;
  check(!bootrepair::validate_windows_esp_bcd_template_seed_request(invalid),
      "Windows template and ESP may not alias one volume");
  invalid=seed;invalid.windows_root.location.disk_number=72;
  check(!bootrepair::validate_windows_esp_bcd_template_seed_request(invalid),
      "The template may not come from a foreign disk");
  invalid=seed;invalid.reviewed_target.partitions[0].partition_guid[0]^=std::byte{1};
  invalid.reviewed_target.partitions[0].offset_bytes+=512U;
  check(!bootrepair::validate_windows_esp_bcd_template_seed_request(invalid),
      "Reviewed ESP extent may not drift from the exact volume binding");
  invalid=seed;invalid.reviewed_target.partitions[2].offset_bytes+=512U;
  check(!bootrepair::validate_windows_esp_bcd_template_seed_request(invalid),
      "Recovery may only equal Windows exactly or occupy a distinct extent");
  Guard guard;
  invalid=seed;invalid.transaction_id={};
  check(!bootrepair::prepare_windows_esp_bcd_template_seed(invalid,guard),
      "Invalid template seed must refuse before file or guard access");
  check(guard.calls==0,"Invalid template seed must not enter the target guard");
  check(!bootrepair::prepare_windows_esp_bcd_template_seed(seed,guard),
      "A lost target guard must prevent private ESP directory creation");
  check(guard.calls==1,"Valid template seed must enter the target guard before I/O");
}

void recovery_workspace_requires_distinct_targets_and_live_guard() {
  auto input=recovery_scratch_request();
  const auto windows=request().directory.volume_name;
  const auto& recovery=input.recovery.directory.volume_name;
  Guard guard;
  const auto verify=[&](const std::wstring& w,const std::wstring& r){
    return bootrepair::verify_windows_recovery_boot_workspace(
        input.recovery.target,input.reviewed_target,w,r,guard);
  };
  check(!verify(windows,windows),"An aliased root must refuse");
  check(!verify(L"W:\\",recovery),"A drive letter cannot identify Windows");
  check(!verify(windows,L"R:\\"),"A drive letter cannot identify Recovery");
  input.recovery.target.is_system_disk=true;
  check(!verify(windows,recovery),"The system disk cannot be the target");
  input.recovery.target.is_system_disk=false;
  auto& recovery_offset=input.reviewed_target.partitions[2].offset_bytes;
  const auto saved=recovery_offset;
  recovery_offset=input.reviewed_target.partitions[1].offset_bytes;
  check(!verify(windows,recovery),"Recovery must be a dedicated extent");
  recovery_offset=saved;
  check(guard.calls==0,"Invalid scope must fail before inventory or guard access");
  check(!verify(windows,recovery) && guard.calls==1,
      "Loss of target ownership must refuse before opening either volume");
}

void recovery_writer_requires_source_content_and_owner_before_io() {
  auto input=recovery_scratch_request();
  const auto windows=request().directory.volume_name;
  const auto recovery=input.recovery.directory.volume_name;
  ytec::bootrepair::CloneSourceWinReSnapshotContent source;
  Guard guard;
  auto provision=[&] {
    return bootrepair::provision_windows_recovery_boot_workspace(
        input.recovery.target,input.reviewed_target,windows,recovery,source,guard);
  };
  check(!provision() && guard.calls==0,"Missing VSS evidence must refuse before touching the target");
  source.snapshot_set_id=L"{9de9991e-09e3-483d-b822-a02770ae5532}";
  for(auto& file:source.files){file.length=1;file.sha256[0]=std::byte{1};}
  check(!provision() && guard.calls==1,"A lost owner must prevent acquiring a Recovery workspace");
}

void recovery_boot_root_requires_all_four_names_to_be_absent() {
  const auto root=std::filesystem::current_path() /
      (L"recovery-preflight-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  check(std::filesystem::create_directory(root),"Create unique synthetic Recovery root");
  struct Cleanup {
    std::filesystem::path root;
    ~Cleanup(){std::error_code error;std::filesystem::remove(root,error);}
  } cleanup{root};
  clonecore::UniqueHandle dir(CreateFileW(root.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  check(static_cast<bool>(dir),"Hold synthetic root for read-only inspection");
  check(bootrepair::detail::verify_fresh_recovery_boot_root(dir.get()).has_value(),"Empty root must pass");
  for(const auto leaf:{L"Recovery",L"efi",L"BOOT",L"bootmgr",L"BOOTMGR.EFI"}){
    const auto object=root/leaf;
    const bool directory=std::wstring_view(leaf)==L"efi";
    if(directory)check(std::filesystem::create_directory(object),"Create collision directory");
    else {
      clonecore::UniqueHandle file(CreateFileW(object.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr));
      check(static_cast<bool>(file),"Create fixture without replacing an existing object");
      const char mark='R';DWORD written{};
      check(WriteFile(file.get(),&mark,1,&written,nullptr) && written==1,"Write sentinel");
    }
    const auto proof=bootrepair::detail::verify_fresh_recovery_boot_root(dir.get());
    if(std::wstring_view(leaf)==L"Recovery")check(proof.has_value(),"Unrelated Recovery data must pass");
    else check(!proof && proof.error().native_code==ERROR_ALREADY_EXISTS,"Every BCDBoot collision must be refused");
    if(directory)check(std::filesystem::is_directory(object),"Preserve the collision directory");
    else {
      clonecore::UniqueHandle file(CreateFileW(object.c_str(),GENERIC_READ,FILE_SHARE_READ,
          nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      char bytes[2]{};DWORD read{};
      check(file && ReadFile(file.get(),bytes,sizeof(bytes),&read,nullptr) && read==1 && bytes[0]=='R',
          "Inspection must preserve the sentinel contents");
    }
    check(std::filesystem::remove(object),"Remove only the fixture just created");
  }
  check(!bootrepair::detail::verify_fresh_recovery_boot_root(INVALID_HANDLE_VALUE),"Unknown root must refuse");

  SECURITY_DESCRIPTOR descriptor{};
  check(InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION), "Set up fixture ACL");
  clonecore::UniqueHandle writer_root(CreateFileW(root.c_str(), FILE_ADD_SUBDIRECTORY | FILE_LIST_DIRECTORY,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  check(static_cast<bool>(writer_root), "Open the synthetic root for reservation");
  const auto efi = root / L"EFI";
  {
    auto reserved = bootrepair::detail::create_private_recovery_efi(writer_root.get(), &descriptor);
    check(reserved.has_value(), "Reserve exactly one new directory");
    check(!bootrepair::detail::create_private_recovery_efi(writer_root.get(), &descriptor),
        "A second owner cannot reserve the existing directory");
    check(bootrepair::detail::verify_recovery_boot_names(dir.get(), reserved.value().get()).has_value(),
        "Resolve the creator's exact EFI identity");
    check(!bootrepair::detail::verify_recovery_boot_names(dir.get(), dir.get()),
        "A different directory handle cannot claim the same EFI");
    check(bootrepair::detail::verify_empty_recovery_efi(reserved.value().get()).has_value(),
        "New reservation is empty");
    check(std::filesystem::create_directory(efi / L"foreign"), "Create one unexpected child");
    check(!bootrepair::detail::verify_empty_recovery_efi(reserved.value().get()),
        "Existing contents prevent launch");
    check(std::filesystem::remove(efi / L"foreign"), "Remove the exact fixture child");
  }
  check(std::filesystem::remove(efi), "Remove the empty fixture reservation");
}

void empty_log_has_a_stable_hashed_identity() {
  const auto directory = std::filesystem::current_path().wstring();
  wchar_t path[MAX_PATH]{};
  check(GetTempFileNameW(directory.c_str(), L"esp", 0, path) != 0,
        "Create one disposable empty sidecar fixture");
  {
    clonecore::UniqueHandle file(CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    check(static_cast<bool>(file), "Open exact empty fixture");
    check(!bootrepair::detail::metadata_file_identity(file.get()),
          "BCD identity still rejects an empty primary BCD");
    auto before = bootrepair::detail::metadata_file_identity_allow_empty(file.get());
    check(before && before.value().length == 0,
          "A zero length LOG can have a held file identity");
    auto digest = bootrepair::detail::metadata_file_sha256(file.get(), 0);
    check(static_cast<bool>(digest), "Hash the held empty LOG");
    auto after = bootrepair::detail::metadata_file_identity_allow_empty(file.get());
    check(after && bootrepair::equivalent_bcd_store_file_identity(
          before.value(), after.value()), "Empty LOG identity must remain stable");
    auto scratch_log=bootrepair::detail::observe_ntfs_bcd_scratch_member(
        file.get(),1U);
    check(scratch_log && scratch_log.value().identity.length==0U &&
          scratch_log.value().identity.volume_serial_number==
              before.value().volume_serial_number &&
          scratch_log.value().sha256==digest.value(),
          "NTFS Recovery scratch must retain an empty LOG with its full serial");
    check(!bootrepair::detail::observe_ntfs_bcd_scratch_member(file.get(),0U),
          "An empty BCD primary must never be accepted as a LOG");
    check(digest.value()[0] == std::byte{0xe3} &&
          digest.value()[1] == std::byte{0xb0},
          "Empty LOG SHA-256 must have the known prefix");
  }
  check(DeleteFileW(path) != FALSE, "Remove only the disposable fixture");
}

bootrepair::EspBcdXmlPreparation fresh_record_plan() {
  bootrepair::EspBcdXmlPreparation plan;
  plan.transaction_id[0] = std::byte{0x41};
  plan.target.stable_identity_sha256[0] = std::byte{0x42};
  plan.target.disk_guid[0] = std::byte{0x43};
  plan.target.disk_size_bytes = 512ULL * 1024 * 1024;
  for (std::size_t i = 0; i < 3; ++i)
    plan.target.partitions[i].partition_guid[0] =
        std::byte{static_cast<std::uint8_t>(i + 1)};
  plan.target.partitions[0].offset_bytes = 1024 * 1024;
  plan.target.partitions[0].length_bytes = 256ULL * 1024 * 1024;
  plan.target.partitions[1].offset_bytes = 258ULL * 1024 * 1024;
  plan.target.partitions[1].length_bytes = 128ULL * 1024 * 1024;
  plan.target.partitions[2].offset_bytes = 387ULL * 1024 * 1024;
  plan.target.partitions[2].length_bytes = 64ULL * 1024 * 1024;
  const auto file = [](unsigned id, unsigned serial, std::uint64_t length) {
    bootrepair::WinReMetadataFile value;
    value.identity.volume_serial_number = serial;
    value.identity.file_id[0] = std::byte{static_cast<std::uint8_t>(id)};
    value.identity.length = length;
    value.sha256[0] = std::byte{static_cast<std::uint8_t>(id)};
    return value;
  };
  plan.prior_bcd[0] = file(1, 71, 8192);
  plan.staged_bcd[0] = file(2, 71, 8192);
  plan.prior_xml = file(3, 72, 4096);
  plan.staged_xml = file(4, 72, 4096);
  return plan;
}

void fresh_record_store_rejects_before_target_io() {
  Guard guard;
  auto input = request();
  bootrepair::EspBcdXmlPreparation invalid;
  check(!bootrepair::open_windows_esp_bcd_xml_record_store(
            invalid, input.target, input.directory, guard),
        "Invalid five-role plan must not open a journal");
  check(guard.calls == 0, "Invalid plan must refuse before target I/O");
  auto valid = fresh_record_plan();
  check(bootrepair::validate_esp_bcd_xml_preparation(valid).has_value(),
        "Synthetic journal plan has a valid pure shape");
  input.target.size_bytes = valid.target.disk_size_bytes;
  input.directory.location.extent_length =
      valid.target.partitions[0].length_bytes;
  check(!bootrepair::open_windows_esp_bcd_xml_record_store(
            valid, input.target, input.directory, guard),
        "Target guard refusal must prevent native journal acquisition");
  check(guard.calls == 1, "Guard must run before native journal I/O");
}


void five_role_session_rejects_before_target_io() {
  Guard guard;
  auto input = request();
  auto valid = fresh_record_plan();
  input.target.size_bytes = valid.target.disk_size_bytes;
  input.directory.location.extent_length = valid.target.partitions[0].length_bytes;
  bootrepair::WinReMetadataDirectoryBinding xml;
  xml.volume_name = L"\\\\?\\Volume{00000000-0000-0000-0000-000000000072}\\";
  xml.volume_serial_number = 72;
  xml.location = {71, valid.target.partitions[2].offset_bytes,
      valid.target.partitions[2].length_bytes, L"NTFS"};
  xml.relative_directory = L"Recovery\\WindowsRE";
  std::array bindings{input.directory, xml};

  auto invalid = valid;
  invalid.transaction_id = {};
  check(!bootrepair::open_windows_esp_bcd_xml_session(
            invalid, input.target, bindings, guard),
        "Invalid plan must refuse without disk I/O");
  check(guard.calls == 0, "Invalid plan must refuse before guard");

  bindings[1].location.starting_offset += 512;
  check(!bootrepair::open_windows_esp_bcd_xml_session(
            valid, input.target, bindings, guard),
        "XML binding outside reviewed partition must refuse");
  check(guard.calls == 0, "Invalid XML range must refuse before guard");

  bindings[1].location.starting_offset -= 512;
  check(!bootrepair::open_windows_esp_bcd_xml_session(
            valid, input.target, bindings, guard),
        "Guard refusal must stop native file acquisition");
  check(guard.calls == 1, "Guard must run before native file I/O");
  valid.recovery_xml = bootrepair::EspRecoveryXmlReplacement{valid.prior_xml, valid.staged_xml};
  valid.recovery_xml->prior.identity.volume_serial_number = 73;
  valid.recovery_xml->staged.identity.volume_serial_number = 73;
  check(!bootrepair::open_windows_esp_bcd_xml_session(valid,input.target,bindings,guard) &&
        guard.calls==1, "Two directory bindings must refuse a dual XML plan before I/O");
  auto recovery=xml;
  recovery.volume_name=L"\\\\?\\Volume{00000000-0000-0000-0000-000000000073}\\";
  recovery.volume_serial_number=73;
  xml.location.starting_offset=valid.target.partitions[1].offset_bytes;
  xml.location.extent_length=valid.target.partitions[1].length_bytes;
  xml.relative_directory=L"Windows\\System32\\Recovery";
  std::array triple{input.directory,xml,recovery};
  check(!bootrepair::open_windows_esp_bcd_xml_session(valid,input.target,triple,guard) &&
        guard.calls==2,"Three exact bindings reach the synthetic guard before native I/O");
  std::swap(triple[1],triple[2]);
  check(!bootrepair::open_windows_esp_bcd_xml_session(valid,input.target,triple,guard) &&
        guard.calls==2,"Swapped NTFS roles refuse before native I/O");
}

class ForeignEditedStore final : public bootrepair::IWindowsEspBcdEditedStore {
 public:
  const std::wstring& edit_directory() const noexcept override { return path_; }
  const bootrepair::BcdStoreMemberSet& members() const noexcept override { return files_; }
  const bootrepair::WinReBcdStagePlan& winre_plan() const noexcept override { return plan_; }
  const bootrepair::WindowsEspBcdTargetRoles& target_roles() const noexcept override { return roles_; }
  clonecore::Result<std::vector<std::byte>> bcd_snapshot() override {
    return clonecore::Result<std::vector<std::byte>>::success({});
  }
  clonecore::Status revalidate() override { return clonecore::success_status(); }
 private:
  std::wstring path_;
  bootrepair::BcdStoreMemberSet files_{};
  bootrepair::WinReBcdStagePlan plan_{};
  bootrepair::WindowsEspBcdTargetRoles roles_{};
};
class ForeignTemplateSeed final:public bootrepair::IWindowsEspBcdTemplateSeed {
 public:
  const bootrepair::WindowsEspBcdTemplateSeedRequest& reviewed_request() const noexcept override {
    return request_;
  }
  const std::wstring& seed_directory() const noexcept override{return path_;}
  const bootrepair::BcdStoreMemberSet& prior_live_members() const noexcept override{
    return members_;
  }
  clonecore::Result<std::vector<std::byte>> template_snapshot() override {
    return clonecore::Result<std::vector<std::byte>>::success({});
  }
  clonecore::Status revalidate() override{return clonecore::success_status();}
 private:
  bootrepair::WindowsEspBcdTemplateSeedRequest request_;
  std::wstring path_;
  bootrepair::BcdStoreMemberSet members_{};
};
void foreign_template_seed_cannot_run_bcdedit() {
  Guard guard;
  auto seed=std::make_unique<ForeignTemplateSeed>();
  bootrepair::UefiPrivateTemplateRequest request;
  check(!bootrepair::prepare_windows_esp_bcd_template_bound_store(
      std::move(seed),request,guard),
      "A foreign seed cannot invoke the target-only BCDEdit executor");
  check(guard.calls==0,"A foreign seed must refuse before target I/O");
}
class ForeignTemplateBound final:public bootrepair::IWindowsEspBcdTemplateBoundStore {
 public:
  const std::wstring& edit_directory() const noexcept override{return path_;}
  const bootrepair::BcdStoreMemberSet& members() const noexcept override{return members_;}
  const bootrepair::UefiPrivateTemplatePlan& plan() const noexcept override{return plan_;}
  clonecore::Result<std::vector<std::byte>> bcd_snapshot() override {
    return clonecore::Result<std::vector<std::byte>>::success({});
  }
  clonecore::Status revalidate() override{return clonecore::success_status();}
 private:
  std::wstring path_;
  bootrepair::BcdStoreMemberSet members_{};
  bootrepair::UefiPrivateTemplatePlan plan_{};
};
void foreign_template_bound_cannot_register_winre() {
  Guard guard;
  auto bound=std::make_unique<ForeignTemplateBound>();
  bootrepair::WindowsEspBcdTemplateWinReRequest request;
  check(!bootrepair::prepare_windows_esp_bcd_template_winre_store(
      std::move(bound),request,guard),
      "A foreign private BCD cannot invoke WinRE BCDEdit");
  check(guard.calls==0,"Foreign private BCD must refuse before target I/O");
}
class ForeignRecovery final : public bootrepair::IWindowsWinReRecoveryInputs {
 public:
  std::span<const std::byte> xml_snapshot() const noexcept override { return {}; }
  clonecore::Status revalidate() override { return clonecore::success_status(); }
};
class ForeignSource final : public bootrepair::ICloneSourceWinReSnapshot {
 public:
  const std::array<bootrepair::WinReMetadataFile,3>& files() const noexcept override { return files_; }
  std::span<const std::byte> xml_snapshot() const noexcept override { return {}; }
  clonecore::Status revalidate() override { return clonecore::success_status(); }
 private:
  std::array<bootrepair::WinReMetadataFile,3> files_{};
};
class ForeignBootStage final : public bootrepair::IWindowsEspBcdXmlStagedPair {
 public:
  const bootrepair::EspBcdXmlPreparation& preparation() const noexcept override { return plan; }
  clonecore::Status revalidate() override { return clonecore::success_status(); }
 private:
  bootrepair::EspBcdXmlPreparation plan{};
};

void foreign_boot_stage_cannot_start_product_publication() {
  ForeignSource source;
  Guard guard;
  const auto result = bootrepair::open_windows_target_recovery_boot_publication(
      std::make_unique<ForeignBootStage>(), source, L"{da5c0011-1111-4111-8111-111111111111}",
      {}, {}, guard);
  check(!result && result.error().native_code == ERROR_INVALID_PARAMETER && guard.calls == 0,
      "A self-reported stage cannot enter the native product publication");
}

void foreign_coherent_context_refuses_before_guard() {
  ForeignEditedStore stage;
  ForeignRecovery target;
  ForeignSource source;
  Guard guard;
  unsigned source_checks{};
  bootrepair::CloneSourceWinReSnapshotContent content;
  const bootrepair::CloneSourceSnapshotGuard active=[&]{
    ++source_checks;return clonecore::success_status();};
  check(!bootrepair::prepare_windows_esp_bcd_xml_from_owned_snapshot(
      stage,source,content,L"{da5c0011-1111-4111-8111-111111111111}",
      active,target,guard),"Foreign stage and recovery contexts must refuse");
  check(source_checks==0 && guard.calls==0,
      "Foreign contexts must not enter source or target guard");
}
}  // namespace

int main() {
  try {
    invalid_scope_refuses_before_guard_or_io();
    valid_scope_requires_guard_before_io();
    target_recovery_scratch_requires_one_reviewed_gpt();
    target_recovery_work_copy_requires_same_target_esp();
    target_private_template_seed_requires_one_reviewed_gpt();
    foreign_template_seed_cannot_run_bcdedit();
    foreign_template_bound_cannot_register_winre();
    recovery_writer_requires_source_content_and_owner_before_io();
    recovery_workspace_requires_distinct_targets_and_live_guard();
    recovery_boot_root_requires_all_four_names_to_be_absent();
    empty_log_has_a_stable_hashed_identity();
    fresh_record_store_rejects_before_target_io();
    five_role_session_rejects_before_target_io();
    foreign_coherent_context_refuses_before_guard();
    foreign_boot_stage_cannot_start_product_publication();
    std::cout << "Windows ESP BCD member hold: PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Windows ESP BCD member hold: FAIL: " << error.what() << '\n';
    return 1;
  }
}
