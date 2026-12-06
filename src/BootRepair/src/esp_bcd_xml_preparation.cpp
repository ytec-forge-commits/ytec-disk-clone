#include "ytec/bootrepair/bcd_store_set.h"

#include <Windows.h>
#include <algorithm>

namespace ytec::bootrepair {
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
  const auto valid_pair=[&](const WinReMetadataFile& prior,const WinReMetadataFile& staged){
    return xml_valid(prior) && xml_valid(staged) &&
        prior.identity.volume_serial_number==staged.identity.volume_serial_number &&
        prior.identity.file_id!=staged.identity.file_id;};
  if(!valid_pair(plan.prior_xml,plan.staged_xml))return reject();
  if(plan.recovery_xml){
    const auto& recovery=*plan.recovery_xml;
    if(target.partitions[1].partition_guid==target.partitions[2].partition_guid ||
        !valid_pair(recovery.prior,recovery.staged))return reject();
    // File IDs are volume-relative. Refuse ambiguous cross-role identities
    // even if two independently observed volumes have the same serial.
    for(const auto* other:{&plan.prior_xml,&plan.staged_xml})
      for(const auto* file:{&recovery.prior,&recovery.staged})
        if(file->identity.volume_serial_number==other->identity.volume_serial_number &&
            file->identity.file_id==other->identity.file_id)return reject();
  }
  return clonecore::success_status();
}

}  // namespace ytec::bootrepair
