#include "ytec/bootrepair/bcd_store_set.h"
#include "ytec/bootrepair/winre_xml.h"

#include <Windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace ytec::bootrepair {

namespace {
std::optional<GUID> parse_canonical_gpt_guid(std::wstring_view text) {
  if(text.size()!=38U || text.front()!=L'{' || text.back()!=L'}')return std::nullopt;
  for(std::size_t i=1U;i<37U;++i){
    if(i==9U||i==14U||i==19U||i==24U){if(text[i]!=L'-')return std::nullopt;}
    else if(std::wstring_view(L"0123456789abcdefABCDEF").find(text[i])==
        std::wstring_view::npos)return std::nullopt;
  }
  GUID parsed{};const std::wstring terminated(text);
  return SUCCEEDED(CLSIDFromString(terminated.c_str(),&parsed)) &&
      !IsEqualGUID(parsed,GUID_NULL)?std::optional<GUID>(parsed):std::nullopt;
}

std::array<std::byte,16> gpt_guid_bytes(const GUID& guid) {
  std::array<std::byte,16> bytes{};
  static_assert(sizeof(GUID)==16U);
  std::memcpy(bytes.data(),&guid,bytes.size());
  return bytes;
}
}  // namespace

clonecore::Result<EspBcdXmlTargetBinding> build_esp_bcd_xml_target_binding(
    const clonecore::StableDiskIdentity& reviewed,
    const diskmodel::DiskInfo& observed,
    const std::array<std::uint64_t,3>& role_offsets) {
  using R=clonecore::Result<EspBcdXmlTargetBinding>;
  const auto reject=[] {return R::failure({
      .code=clonecore::ErrorCode::identity_mismatch,
      .native_code=ERROR_DEVICE_NOT_CONNECTED,
      .operation=L"Build target GPT BCD/XML roles",
      .message=L"対象GPTの安定識別とESP・Windows・回復区画を一意に確認できません。 / Target GPT identity and roles are not unique."});};
  if(reviewed.is_system_disk || observed.is_system_disk || observed.offline!=false ||
      observed.read_only!=false || observed.removable!=false ||
      observed.partition_style!=diskmodel::PartitionStyle::gpt ||
      observed.model!=reviewed.model || observed.size_bytes!=reviewed.size_bytes ||
      observed.logical_sector_size!=reviewed.logical_sector_size ||
      observed.serial_suffix!=reviewed.serial_suffix ||
      observed.device_instance_id!=reviewed.device_instance_id ||
      observed.size_bytes==0U || observed.logical_sector_size==0U ||
      observed.size_bytes%observed.logical_sector_size!=0U ||
      role_offsets[0]==0U || role_offsets[1]==0U || role_offsets[2]==0U ||
      role_offsets[0]==role_offsets[1] || role_offsets[0]==role_offsets[2] ||
      observed.partitions.empty() || observed.partitions.size()>128U)return reject();
  const auto disk_guid=parse_canonical_gpt_guid(observed.disk_identifier);
  const auto digest=reviewed_target_identity_sha256(reviewed);
  if(!disk_guid || !digest)return reject();
  EspBcdXmlTargetBinding binding;
  binding.stable_identity_sha256=digest.value();
  binding.disk_size_bytes=observed.size_bytes;
  binding.disk_guid=gpt_guid_bytes(*disk_guid);
  std::vector<std::array<std::byte,16>> partition_guids;
  partition_guids.reserve(observed.partitions.size());
  for(std::size_t i=0;i<observed.partitions.size();++i){
    const auto& a=observed.partitions[i];
    const auto parsed=parse_canonical_gpt_guid(a.identifier);
    if(a.style!=diskmodel::PartitionStyle::gpt || a.number==0U ||
        a.offset_bytes==0U || a.size_bytes==0U ||
        a.offset_bytes%512U!=0U || a.size_bytes%512U!=0U ||
        a.offset_bytes>observed.size_bytes ||
        a.size_bytes>observed.size_bytes-a.offset_bytes ||
        !parsed || !parse_canonical_gpt_guid(a.type))return reject();
    const auto guid=gpt_guid_bytes(*parsed);
    if(guid==binding.disk_guid ||
        std::find(partition_guids.begin(),partition_guids.end(),guid)!=
            partition_guids.end())return reject();
    partition_guids.push_back(guid);
    for(std::size_t j=0;j<i;++j){
      const auto& b=observed.partitions[j];
      if(a.number==b.number ||
          (a.offset_bytes<b.offset_bytes+b.size_bytes &&
           b.offset_bytes<a.offset_bytes+a.size_bytes))return reject();
    }
  }
  constexpr std::array<std::wstring_view,3> role_types{
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
      L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"};
  for(std::size_t i=0;i<binding.partitions.size();++i){
    if(i==2U && role_offsets[i]==role_offsets[1]){
      binding.partitions[i]=binding.partitions[1];
      continue;
    }
    const diskmodel::PartitionInfo* selected=nullptr;
    for(const auto& partition:observed.partitions){
      if(partition.offset_bytes!=role_offsets[i])continue;
      if(selected || partition.type.size()!=role_types[i].size() ||
          _wcsnicmp(partition.type.c_str(),role_types[i].data(),
              role_types[i].size())!=0)return reject();
      selected=&partition;
    }
    if(!selected)return reject();
    const auto guid=parse_canonical_gpt_guid(selected->identifier);
    if(!guid)return reject();
    binding.partitions[i]={gpt_guid_bytes(*guid),selected->offset_bytes,
        selected->size_bytes};
  }
  return R::success(std::move(binding));
}

clonecore::Status validate_uefi_bcd_rebind_stage_handoff(
    std::span<const std::byte> scratch_bcd_snapshot,
    const UefiWindowsRebindRequest& rebind_request,
    const UefiWindowsRebindPlan& rebind_plan,
    const WinReBcdStagePlan& winre_stage,
    const EspBcdXmlTargetBinding& target) {
  const auto reject=[](std::wstring_view phase) {
    return clonecore::Status::failure({
        .code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_INVALID_DATA,
        .operation=L"UEFI BCD rebind/WinRE stage handoff/"+std::wstring(phase),
        .message=L"BCD再結合とWinRE準備の対象が一致しません。 / BCD rebind and WinRE stage do not select the same target."});};
  auto expected=build_uefi_windows_rebind_plan(scratch_bcd_snapshot,rebind_request);
  if(!expected)return clonecore::Status::failure(expected.error());
  if(rebind_plan.windows_loader_guid!=expected.value().windows_loader_guid ||
      rebind_plan.resume_loader_guid!=expected.value().resume_loader_guid ||
      rebind_plan.command_tails!=expected.value().command_tails ||
      winre_stage.binding.firmware!=BcdBootFirmware::uefi ||
      winre_stage.binding.windows_loader_guid!=rebind_plan.windows_loader_guid ||
      winre_stage.resume_loader_guid!=rebind_plan.resume_loader_guid ||
      !winre_stage.system_partition ||
      *winre_stage.system_partition!=BcdPartitionReference{rebind_request.target_esp} ||
      winre_stage.binding.windows_partition!=
          BcdPartitionReference{rebind_request.target_windows} ||
      target.disk_size_bytes==0U ||
      target.disk_guid!=rebind_request.target_windows.disk_guid ||
      target.partitions[0].partition_guid!=rebind_request.target_esp.partition_guid ||
      target.partitions[1].partition_guid!=rebind_request.target_windows.partition_guid)
    return reject(L"profile");
  const auto* recovery=std::get_if<BcdGptPartitionReference>(
      &winre_stage.binding.recovery_partition);
  if(!recovery ||
      !validate_bcd_partition_reference(
          BcdDeviceReference{.partition=*recovery},*recovery) ||
      recovery->disk_guid!=target.disk_guid ||
      recovery->partition_guid!=target.partitions[2].partition_guid)
    return reject(L"recovery");
  for(const auto& partition:target.partitions){
    if(partition.offset_bytes==0U || partition.length_bytes==0U ||
        partition.offset_bytes%512U!=0U || partition.length_bytes%512U!=0U ||
        partition.offset_bytes>target.disk_size_bytes ||
        partition.length_bytes>target.disk_size_bytes-partition.offset_bytes)
      return reject(L"extent");
  }
  for(std::size_t i=0;i<target.partitions.size();++i){
    for(std::size_t j=0;j<i;++j){
      const auto& a=target.partitions[i];
      const auto& b=target.partitions[j];
      const bool same_guid=a.partition_guid==b.partition_guid;
      const bool same_range=a.offset_bytes==b.offset_bytes &&
          a.length_bytes==b.length_bytes;
      if(i==2U && j==1U && same_guid && same_range)continue;
      if(same_guid || same_range ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))
        return reject(L"overlap "+std::to_wstring(i)+L"/"+std::to_wstring(j));
    }
  }
  return clonecore::success_status();
}

clonecore::Status validate_uefi_target_recovery_stage_handoff(
    std::span<const std::byte> scratch_bcd_snapshot,
    const UefiTargetRecoveryScratchRequest& scratch_request,
    const UefiTargetRecoveryScratchPlan& scratch_plan,
    const WinReBcdStagePlan& winre_stage,
    const EspBcdXmlTargetBinding& target) {
  const auto reject=[] {
    return clonecore::Status::failure({
        .code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_INVALID_DATA,
        .operation=L"Target Recovery BCD/WinRE stage handoff",
        .message=L"対象Recoveryの作業BCDとWinRE準備が同じGPT区画を指していません。 / Target Recovery scratch BCD and WinRE stage do not agree on the reviewed GPT roles."});};
  auto expected=build_uefi_target_recovery_scratch_plan(
      scratch_bcd_snapshot,scratch_request);
  if(!expected)return clonecore::Status::failure(expected.error());
  if(scratch_plan.windows_loader_guid!=expected.value().windows_loader_guid ||
      scratch_plan.resume_loader_guid!=expected.value().resume_loader_guid ||
      scratch_plan.command_tails!=expected.value().command_tails ||
      winre_stage.binding.firmware!=BcdBootFirmware::uefi ||
      winre_stage.binding.windows_loader_guid!=scratch_plan.windows_loader_guid ||
      winre_stage.resume_loader_guid!=scratch_plan.resume_loader_guid ||
      winre_stage.binding.windows_partition!=
          BcdPartitionReference{scratch_request.target_windows} ||
      !winre_stage.system_partition ||
      *winre_stage.system_partition!=
          BcdPartitionReference{scratch_request.target_esp} ||
      winre_stage.binding.recovery_partition!=
          BcdPartitionReference{scratch_request.target_recovery} ||
      target.disk_size_bytes==0U ||
      target.disk_guid!=scratch_request.target_windows.disk_guid ||
      target.partitions[0].partition_guid!=scratch_request.target_esp.partition_guid ||
      target.partitions[1].partition_guid!=scratch_request.target_windows.partition_guid ||
      target.partitions[2].partition_guid!=scratch_request.target_recovery.partition_guid)
    return reject();
  for(const auto& part:target.partitions){
    if(part.offset_bytes==0U || part.length_bytes==0U ||
        part.offset_bytes%512U!=0U || part.length_bytes%512U!=0U ||
        part.offset_bytes>target.disk_size_bytes ||
        part.length_bytes>target.disk_size_bytes-part.offset_bytes)
      return reject();
  }
  for(std::size_t i=0;i<target.partitions.size();++i){
    for(std::size_t j=0;j<i;++j){
      const auto& a=target.partitions[i];
      const auto& b=target.partitions[j];
      if(a.partition_guid==b.partition_guid ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))return reject();
    }
  }
  return clonecore::success_status();
}

clonecore::Status validate_prepared_uefi_bcd_target_binding(
    std::span<const std::byte> bcd_snapshot,
    const WinReBcdStagePlan& stage,
    const EspBcdXmlTargetBinding& target) {
  const auto reject=[] {
    return clonecore::Status::failure({
        .code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_INVALID_DATA,
        .operation=L"Prepared UEFI BCD target GPT binding",
        .message=L"BCDの区画参照と対象GPTが一致しません。 / Prepared BCD does not bind the reviewed target GPT."});};
  if(stage.binding.firmware!=BcdBootFirmware::uefi || !stage.system_partition ||
      target.disk_size_bytes==0U)return reject();
  const auto* system=std::get_if<BcdGptPartitionReference>(&*stage.system_partition);
  const auto* windows=std::get_if<BcdGptPartitionReference>(&stage.binding.windows_partition);
  const auto* recovery=std::get_if<BcdGptPartitionReference>(&stage.binding.recovery_partition);
  if(!system || !windows || !recovery)return reject();
  const auto nonzero=[](const auto& guid){return std::any_of(guid.begin(),guid.end(),
      [](std::byte byte){return byte!=std::byte{};});};
  for(const auto& partition:target.partitions){
    if(!nonzero(partition.partition_guid) || partition.offset_bytes==0U ||
        partition.length_bytes==0U || partition.offset_bytes%512U!=0U ||
        partition.length_bytes%512U!=0U ||
        partition.offset_bytes>target.disk_size_bytes ||
        partition.length_bytes>target.disk_size_bytes-partition.offset_bytes)
      return reject();
  }
  for(std::size_t i=0;i<target.partitions.size();++i){
    const auto& a=target.partitions[i];
    for(std::size_t j=0;j<i;++j){
      const auto& b=target.partitions[j];
      const bool same_guid=a.partition_guid==b.partition_guid;
      const bool same_range=a.offset_bytes==b.offset_bytes &&
          a.length_bytes==b.length_bytes;
      if(i==2U && j==1U && same_guid && same_range)continue;
      if(same_guid || same_range ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))return reject();
    }
  }
  if(!nonzero(target.disk_guid) || !nonzero(target.partitions[0].partition_guid) ||
      !nonzero(target.partitions[1].partition_guid) ||
      !nonzero(target.partitions[2].partition_guid) ||
      system->disk_guid!=target.disk_guid || windows->disk_guid!=target.disk_guid ||
      recovery->disk_guid!=target.disk_guid ||
      system->partition_guid!=target.partitions[0].partition_guid ||
      windows->partition_guid!=target.partitions[1].partition_guid ||
      recovery->partition_guid!=target.partitions[2].partition_guid ||
      system->partition_guid==windows->partition_guid ||
      system->partition_guid==recovery->partition_guid)return reject();
  return validate_prepared_winre_bcd_stage(bcd_snapshot,stage);
}

clonecore::Status validate_prepared_uefi_bcd_xml_target_binding(
    std::span<const std::byte> bcd_snapshot,
    std::span<const std::byte> xml_snapshot,
    const WinReBcdStagePlan& stage,
    const EspBcdXmlTargetBinding& target) {
  auto verified=validate_prepared_uefi_bcd_target_binding(bcd_snapshot,stage,target);
  if(!verified)return verified;
  const WinReSourceRegistrationRequest request{
      stage.binding.windows_partition,stage.binding.recovery_partition,
      target.partitions[2].offset_bytes,stage.binding.firmware,
      stage.binding.recovery_directory};
  auto registered=inspect_enabled_source_winre_registration(
      xml_snapshot,bcd_snapshot,request);
  if(!registered)return clonecore::Status::failure(registered.error());
  const auto equal=[](std::wstring_view a,std::wstring_view b){
    return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;};
  if(!equal(registered.value().windows_loader_guid,
            stage.binding.windows_loader_guid)||
      !equal(registered.value().recovery_loader_guid,
             stage.binding.recovery_loader_guid)||
      !equal(registered.value().ramdisk_options_guid,
             stage.binding.ramdisk_options_guid))
    return clonecore::Status::failure({
        .code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_INVALID_DATA,
        .operation=L"Prepared GPT BCD/XML registration",
        .message=L"BCDとWinRE登録が一致しません。 / BCD and WinRE registration differ."});
  return clonecore::success_status();
}

clonecore::Result<std::vector<std::byte>> prepare_uefi_bcd_xml_same_snapshot(
    std::span<const std::byte> prepared_bcd,
    const WinReBcdStagePlan& stage,
    const EspBcdXmlTargetBinding& target,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    std::span<const std::byte> source_xml,
    std::span<const std::byte> target_prior_xml,
    const std::array<WinReMetadataFile,3>& target_recovery_inputs) {
  using R=clonecore::Result<std::vector<std::byte>>;
  const auto mismatch=[] {return R::failure({
      .code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,
      .operation=L"Same-snapshot GPT BCD/XML preparation",
      .message=L"VSS世代、回復入力または対象登録が一致しません。 / VSS epoch, recovery inputs or target registration differ."});};
  if(active_snapshot_set_id.empty() ||
      active_snapshot_set_id.size()!=source_content.snapshot_set_id.size() ||
      _wcsnicmp(active_snapshot_set_id.data(),source_content.snapshot_set_id.data(),
          active_snapshot_set_id.size())!=0)
    return mismatch();
  auto checked=verify_clone_source_winre_snapshot_content(
      source_content,target_recovery_inputs);
  if(!checked)return R::failure(checked.error());
  if(source_xml.empty() || source_xml.size()!=source_content.files[0].length ||
      target_prior_xml.size()!=source_xml.size() ||
      !std::equal(source_xml.begin(),source_xml.end(),target_prior_xml.begin()))
    return mismatch();
  checked=validate_prepared_uefi_bcd_target_binding(prepared_bcd,stage,target);
  if(!checked)return R::failure(checked.error());
  auto prior=inspect_winre_xml_binding(source_xml);
  if(!prior)return R::failure(prior.error());
  auto next=build_winre_xml_target_binding(
      stage.binding,target.partitions[2].offset_bytes);
  if(!next)return R::failure(next.error());
  auto rewritten=rewrite_winre_xml_for_target(
      target_prior_xml,prior.value(),next.value());
  if(!rewritten)return R::failure(rewritten.error());
  checked=validate_prepared_uefi_bcd_xml_target_binding(
      prepared_bcd,rewritten.value(),stage,target);
  if(!checked)return R::failure(checked.error());
  return rewritten;
}

clonecore::Result<std::array<std::byte,32>> reviewed_target_identity_sha256(
    const clonecore::StableDiskIdentity& target) {
  using R=clonecore::Result<std::array<std::byte,32>>;
  const auto reject=[] {return R::failure({
      .code=clonecore::ErrorCode::invalid_data,
      .native_code=ERROR_INVALID_DATA,
      .operation=L"GPT target stable identity digest",
      .message=L"対象の安定識別を確認できません。 / The target stable identity is invalid."});};
  const auto clean_wide=[](std::wstring_view value) {
    return value.size()<=4096U && value.find(L'\0')==std::wstring_view::npos;};
  if(target.is_system_disk || target.model.empty() ||
      !clean_wide(target.model) || !clean_wide(target.device_instance_id) ||
      target.serial_suffix.size()>256U ||
      target.serial_suffix.find('\0')!=std::string::npos ||
      (target.serial_suffix.empty() && target.device_instance_id.empty()) ||
      target.size_bytes==0U || target.logical_sector_size==0U ||
      target.size_bytes%target.logical_sector_size!=0U)return reject();
  static_assert(sizeof(wchar_t)==2U);
  std::vector<UCHAR> material;
  material.reserve(8U+4U+target.model.size()*2U+8U+4U+4U+
      target.serial_suffix.size()+4U+target.device_instance_id.size()*2U);
  constexpr std::array<UCHAR,8> domain{'Y','T','E','-','T','G','T','1'};
  material.insert(material.end(),domain.begin(),domain.end());
  const auto u32=[&](std::uint32_t value){for(unsigned i=0;i<4U;++i)
    material.push_back(static_cast<UCHAR>((value>>(i*8U))&255U));};
  const auto u64=[&](std::uint64_t value){for(unsigned i=0;i<8U;++i)
    material.push_back(static_cast<UCHAR>((value>>(i*8U))&255U));};
  const auto wide=[&](std::wstring_view value){
    u32(static_cast<std::uint32_t>(value.size()));
    for(wchar_t unit:value){
      material.push_back(static_cast<UCHAR>(unit&255U));
      material.push_back(static_cast<UCHAR>((unit>>8U)&255U));
    }};
  wide(target.model);
  u64(target.size_bytes);
  u32(target.logical_sector_size);
  u32(static_cast<std::uint32_t>(target.serial_suffix.size()));
  material.insert(material.end(),target.serial_suffix.begin(),target.serial_suffix.end());
  wide(target.device_instance_id);
  struct Handles final {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    std::vector<UCHAR> object;
    ~Handles(){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0U);}
  } handles;
  const auto failed=[](NTSTATUS status){return R::failure({
      .code=clonecore::ErrorCode::io_failed,
      .native_code=static_cast<unsigned long>(status),
      .operation=L"GPT target stable identity SHA-256",
      .message=L"対象識別のdigestを計算できません。 / The target identity digest failed."});};
  auto status=BCryptOpenAlgorithmProvider(&handles.algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0U);
  if(!BCRYPT_SUCCESS(status))return failed(status);
  ULONG object_length{},digest_length{},returned{};
  status=BCryptGetProperty(handles.algorithm,BCRYPT_OBJECT_LENGTH,
      reinterpret_cast<PUCHAR>(&object_length),sizeof(object_length),&returned,0U);
  if(!BCRYPT_SUCCESS(status)||returned!=sizeof(object_length)||object_length==0U)return failed(status);
  status=BCryptGetProperty(handles.algorithm,BCRYPT_HASH_LENGTH,
      reinterpret_cast<PUCHAR>(&digest_length),sizeof(digest_length),&returned,0U);
  if(!BCRYPT_SUCCESS(status)||returned!=sizeof(digest_length)||digest_length!=32U)return failed(status);
  handles.object.resize(object_length);
  status=BCryptCreateHash(handles.algorithm,&handles.hash,handles.object.data(),object_length,nullptr,0U,0U);
  if(!BCRYPT_SUCCESS(status))return failed(status);
  status=BCryptHashData(handles.hash,material.data(),static_cast<ULONG>(material.size()),0U);
  if(!BCRYPT_SUCCESS(status))return failed(status);
  std::array<std::byte,32> digest{};
  status=BCryptFinishHash(handles.hash,reinterpret_cast<PUCHAR>(digest.data()),
      static_cast<ULONG>(digest.size()),0U);
  if(!BCRYPT_SUCCESS(status))return failed(status);
  return R::success(digest);
}

clonecore::Status verify_esp_bcd_xml_lookup_readback(
    const WinReMetadataFile& reviewed, const WinReMetadataFile& held,
    const WinReMetadataFile& lookup, bool fat32) {
  const auto& expected=reviewed.identity;
  const auto& current=held.identity;
  const bool reviewed_content=expected.volume_serial_number==current.volume_serial_number &&
      expected.length==current.length &&
      expected.last_write_time==current.last_write_time &&
      reviewed.sha256==held.sha256 &&
       // NTFS updates change-time for an owned rename. The stable file ID,
       // content, and independent current-handle readback still bind the object.
       (fat32 || expected.file_id==current.file_id);
  if(!reviewed_content ||
      !equivalent_bcd_store_file_identity(current,lookup.identity) ||
      held.sha256!=lookup.sha256)
    return clonecore::Status::failure({
        .code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_FILE_INVALID,
        .operation=L"ESP BCD/XML independent namespace readback",
        .message=L"保持ファイルと別ハンドルの内容または識別が一致しません。 / Held file and independent namespace readback differ."});
  return clonecore::success_status();
}

clonecore::Status validate_bcd_store_member_set(
    const BcdStoreMemberSet& files) {
  const auto reject = [] {
    return clonecore::Status::failure({
        .code = clonecore::ErrorCode::verification_failed,
        .native_code = ERROR_INVALID_DATA,
        .operation = L"Target ESP BCD/LOG member set",
        .message = L"BCDとLOG群の範囲・識別・同一ボリュームを確認できません。 / The BCD/LOG member set is not verified."});
  };
  if (!files[0]) return reject();
  const auto volume = files[0]->identity.volume_serial_number;
  if (volume == 0) return reject();
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (!files[i]) continue;
    const auto& file = *files[i];
    const std::uint64_t limit = i == 0 ? 16ULL * 1024 * 1024
                                        : 64ULL * 1024 * 1024;
    if ((i == 0 && file.identity.length < 4096) ||
        file.identity.length > limit ||
        file.identity.volume_serial_number != volume ||
        std::all_of(file.identity.file_id.begin(), file.identity.file_id.end(),
                    [](std::byte value) { return value == std::byte{}; }) ||
        std::all_of(file.sha256.begin(), file.sha256.end(),
                    [](std::byte value) { return value == std::byte{}; }))
      return reject();
    for (std::size_t prior = 0; prior < i; ++prior)
      if (files[prior] && file.identity.file_id == files[prior]->identity.file_id)
        return reject();
  }
  return clonecore::success_status();
}

clonecore::Status validate_esp_bcd_xml_preparation(
    const EspBcdXmlPreparation& plan) {
  const auto reject=[] {return clonecore::Status::failure({
      .code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,
      .operation=L"Target ESP BCD/LOG and XML preparation",
      .message=L"対象の旧・準備済みBCD/LOGとXMLを一組として確認できません。 / The old and staged BCD/LOG and XML objects are not a verified preparation."});};
  const auto nonzero=[](const auto& bytes) {
    return std::any_of(bytes.begin(),bytes.end(),
        [](std::byte value){return value!=std::byte{};});};
  const auto& target=plan.target;
  if(!nonzero(target.stable_identity_sha256) || !nonzero(target.disk_guid) ||
      target.disk_size_bytes==0U)return reject();
  for(const auto& partition:target.partitions){
    if(!nonzero(partition.partition_guid) || partition.offset_bytes==0U ||
        partition.length_bytes==0U || partition.offset_bytes%512U!=0U ||
        partition.length_bytes%512U!=0U ||
        partition.offset_bytes>target.disk_size_bytes ||
        partition.length_bytes>target.disk_size_bytes-partition.offset_bytes)
      return reject();
  }
  for(std::size_t i=0;i<target.partitions.size();++i){
    const auto& a=target.partitions[i];
    for(std::size_t j=0;j<i;++j){
      const auto& b=target.partitions[j];
      const bool same_guid=a.partition_guid==b.partition_guid;
      const bool same_range=a.offset_bytes==b.offset_bytes &&
          a.length_bytes==b.length_bytes;
      if(i==2U && j==1U && same_guid && same_range)continue;
      if(same_guid || same_range ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))return reject();
    }
  }
  if(!nonzero(plan.transaction_id) ||
      !validate_bcd_store_member_set(plan.prior_bcd) ||
      !validate_bcd_store_member_set(plan.staged_bcd) ||
      plan.prior_bcd[0]->identity.volume_serial_number!=
          plan.staged_bcd[0]->identity.volume_serial_number)return reject();
  for(const auto& old_file:plan.prior_bcd) {
    if(!old_file)continue;
    for(const auto& staged_file:plan.staged_bcd) {
      if(staged_file && old_file->identity.file_id==staged_file->identity.file_id)
        return reject();
    }
  }
  const auto xml_valid=[&](const WinReMetadataFile& file){
    return file.identity.volume_serial_number!=0U &&
        file.identity.length>0U && file.identity.length<=256ULL*1024ULL &&
        nonzero(file.identity.file_id) && nonzero(file.sha256);};
  if(!xml_valid(plan.prior_xml) || !xml_valid(plan.staged_xml) ||
      plan.prior_xml.identity.volume_serial_number!=
          plan.staged_xml.identity.volume_serial_number ||
      plan.prior_xml.identity.file_id==plan.staged_xml.identity.file_id)
    return reject();
  return clonecore::success_status();
}

clonecore::Status verify_esp_bcd_xml_target_binding(
    const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& reviewed,
    const diskmodel::DiskInfo& observed) {
  const auto reject=[] {return clonecore::Status::failure({
      .code=clonecore::ErrorCode::identity_mismatch,
      .native_code=ERROR_DEVICE_NOT_CONNECTED,
      .operation=L"GPT BCD/XML target binding",
      .message=L"対象の安定識別またはGPT区画が取引計画と一致しません。 / The target identity or GPT roles differ from the transaction plan."});};
  const auto built=build_esp_bcd_xml_target_binding(reviewed,observed,{
      plan.target.partitions[0].offset_bytes,
      plan.target.partitions[1].offset_bytes,
      plan.target.partitions[2].offset_bytes});
  if(!built || built.value().stable_identity_sha256!=plan.target.stable_identity_sha256 ||
      built.value().disk_size_bytes!=plan.target.disk_size_bytes ||
      built.value().disk_guid!=plan.target.disk_guid)return reject();
  for(std::size_t i=0;i<plan.target.partitions.size();++i){
    const auto& a=built.value().partitions[i];
    const auto& b=plan.target.partitions[i];
    if(a.partition_guid!=b.partition_guid || a.offset_bytes!=b.offset_bytes ||
        a.length_bytes!=b.length_bytes)return reject();
  }
  if(!validate_esp_bcd_xml_preparation(plan) || reviewed.is_system_disk ||
      observed.is_system_disk || observed.offline!=false ||
      observed.read_only!=false || observed.removable!=false ||
      observed.partition_style!=diskmodel::PartitionStyle::gpt ||
      observed.model!=reviewed.model || observed.size_bytes!=reviewed.size_bytes ||
      observed.logical_sector_size!=reviewed.logical_sector_size ||
      observed.serial_suffix!=reviewed.serial_suffix ||
      observed.device_instance_id!=reviewed.device_instance_id ||
      observed.size_bytes!=plan.target.disk_size_bytes)return reject();
  const auto digest=reviewed_target_identity_sha256(reviewed);
  if(!digest || digest.value()!=plan.target.stable_identity_sha256)return reject();
  const auto parse_guid=[](std::wstring_view text)->std::optional<GUID> {
    if(text.size()!=38U || text.front()!=L'{' || text.back()!=L'}')return std::nullopt;
    for(std::size_t i=1U;i<37U;++i){
      if(i==9U||i==14U||i==19U||i==24U){if(text[i]!=L'-')return std::nullopt;}
      else if(std::wstring_view(L"0123456789abcdefABCDEF").find(text[i])==
          std::wstring_view::npos)return std::nullopt;
    }
    GUID parsed{};const std::wstring terminated(text);
    return SUCCEEDED(CLSIDFromString(terminated.c_str(),&parsed)) &&
        !IsEqualGUID(parsed,GUID_NULL)?std::optional<GUID>(parsed):std::nullopt;
  };
  const auto guid_matches=[&](std::wstring_view text,
      const std::array<std::byte,16>& expected) {
    const auto parsed=parse_guid(text);
    return parsed && std::memcmp(&*parsed,expected.data(),expected.size())==0;
  };
  if(!guid_matches(observed.disk_identifier,plan.target.disk_guid))return reject();
  for(std::size_t i=0;i<observed.partitions.size();++i){
    const auto& a=observed.partitions[i];
    if(a.style!=diskmodel::PartitionStyle::gpt || a.number==0U ||
        a.offset_bytes==0U || a.size_bytes==0U ||
        a.offset_bytes%512U!=0U || a.size_bytes%512U!=0U ||
        a.offset_bytes>observed.size_bytes ||
        a.size_bytes>observed.size_bytes-a.offset_bytes ||
        !parse_guid(a.identifier))return reject();
    for(std::size_t j=0;j<i;++j){
      const auto& b=observed.partitions[j];
      if(a.number==b.number || _wcsicmp(a.identifier.c_str(),b.identifier.c_str())==0 ||
          (a.offset_bytes<b.offset_bytes+b.size_bytes &&
           b.offset_bytes<a.offset_bytes+a.size_bytes))return reject();
    }
  }
  constexpr std::array<std::wstring_view,3> role_types{
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
      L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"};
  for(std::size_t i=0;i<plan.target.partitions.size();++i){
    const auto& expected=plan.target.partitions[i];
    const bool same_as_windows=i==2U &&
        expected.partition_guid==plan.target.partitions[1].partition_guid &&
        expected.offset_bytes==plan.target.partitions[1].offset_bytes &&
        expected.length_bytes==plan.target.partitions[1].length_bytes;
    std::size_t matches{};
    for(const auto& partition:observed.partitions){
      if(partition.style!=diskmodel::PartitionStyle::gpt ||
          partition.offset_bytes!=expected.offset_bytes ||
          partition.size_bytes!=expected.length_bytes ||
          !guid_matches(partition.identifier,expected.partition_guid))continue;
      const auto type=same_as_windows?role_types[1]:role_types[i];
      if(partition.type.size()!=type.size() ||
          _wcsnicmp(partition.type.c_str(),type.data(),type.size())!=0)return reject();
      ++matches;
    }
    if(matches!=1U)return reject();
  }
  return clonecore::success_status();
}

}  // namespace ytec::bootrepair
