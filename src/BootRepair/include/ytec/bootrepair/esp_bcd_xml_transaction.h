#pragma once

#include "ytec/bootrepair/esp_bcd_xml_record.h"

#include <functional>
#include <memory>

namespace ytec::bootrepair {

enum class EspBcdXmlRole : std::uint8_t { bcd, log, log1, log2, xml, recovery_xml };
enum class EspBcdXmlPosition : std::uint8_t { live, staged, backup };
using EspBcdXmlSnapshot =
    std::array<std::array<std::optional<WinReMetadataFile>,3>,6>;

// One live publication attempt. The first failed ownership check revokes
// subsequent operations, including rollback through nested native handles.
class EspBcdXmlPublicationGuard final : public IWinReRegistrationTargetGuard {
 public:
  explicit EspBcdXmlPublicationGuard(std::function<clonecore::Status()> check);
  EspBcdXmlPublicationGuard(const EspBcdXmlPublicationGuard&) = delete;
  EspBcdXmlPublicationGuard& operator=(const EspBcdXmlPublicationGuard&) = delete;
  [[nodiscard]] clonecore::Status revalidate_target() override;

 private:
  std::function<clonecore::Status()> check_;
  std::optional<clonecore::Error> failure_;
};

// Owns exact target objects throughout publication. Every observation must
// reject foreign objects and verify held handle/content, volume, namespace and
// native target binding. FAT file IDs may change on rename; the session must
// establish continuity through held handles rather than trust matching bytes.
// A successful move flushes the file and its owning volume before returning.
// Failed moves may already have taken effect and require a fresh observation.
class IEspBcdXmlSession {
 public:
  virtual ~IEspBcdXmlSession() = default;
  [[nodiscard]] virtual clonecore::Result<EspBcdXmlSnapshot> observe() = 0;
  [[nodiscard]] virtual clonecore::Status move_no_replace(EspBcdXmlRole role,
      EspBcdXmlPosition from,EspBcdXmlPosition to,
      const WinReMetadataFile& expected) = 0;
  [[nodiscard]] virtual clonecore::Status flush_owned() = 0;
};

// The native implementation must create one exact-plan record with CREATE_NEW,
// flush/read it independently, and never adopt a foreign or torn journal.
// It may set durability_verified only after storage and target ownership proof.
class IEspBcdXmlRecordStore {
 public:
  virtual ~IEspBcdXmlRecordStore() = default;
  [[nodiscard]] virtual clonecore::Status create_prepared(
      const EspBcdXmlPreparation& plan) = 0;
  [[nodiscard]] virtual clonecore::Result<std::optional<EspBcdXmlRecord>> read() = 0;
  [[nodiscard]] virtual clonecore::Status set_terminal(
      const EspBcdXmlPreparation& plan,EspBcdXmlRecordState state) = 0;
};

enum class EspBcdXmlOutcome : std::uint8_t {
  committed, rolled_back, recovery_incomplete,
};
struct EspBcdXmlReport final {
  EspBcdXmlOutcome outcome{EspBcdXmlOutcome::recovery_incomplete};
  bool prepared_record_verified{};
  bool replacement_set_verified{};
  bool original_set_verified{};
  bool terminal_record_verified{};
  std::uint32_t target_revalidations{};
  std::optional<clonecore::Error> primary_failure;
  std::optional<clonecore::Error> recovery_failure;
};

// This is pure orchestration. It has no native writer and grants no product
// permission until a held FAT32/NTFS session, durable record, owner callback,
// and VM boot/WinRE acceptance are independently established.
[[nodiscard]] clonecore::Result<EspBcdXmlReport> publish_esp_bcd_xml_set(
    const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IEspBcdXmlRecordStore& records,IWinReRegistrationTargetGuard& guard);
[[nodiscard]] clonecore::Result<EspBcdXmlReport> recover_esp_bcd_xml_set(
    const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IEspBcdXmlRecordStore& records,IWinReRegistrationTargetGuard& guard);

}  // namespace ytec::bootrepair
