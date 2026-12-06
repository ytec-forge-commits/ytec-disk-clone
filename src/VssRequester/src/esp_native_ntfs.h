#pragma once

#include "esp_acquisition_memory.h"
#include "esp_native_acquisition.h"
#include "esp_native_files.h"
#include "esp_source_observation.h"
#include "esp_winre_registration.h"

namespace ytec::vssrequester::detail {

// The caller borrows all mappings from the same requester for the entire
// frame and independently revalidates that generation and its source disks.
struct EspNtfsSnapshotSet final {
  std::span<const SnapshotMapping> mappings;
  EspFileCheckpoint revalidate{};
  void* context{};
};

enum class EspNtfsStage : std::uint32_t {
  epoch, windows_role, volume, ancestor, file, stamp, hash, xml, recovery_role, final_check,
};

// Diagnostic-only holder for the fixed XML, WIM and SDI. The capture frame
// owns this object and its shared I/O scratch for the entire observation.
class EspNtfsInputs final {
 public:
  EspNtfsInputs(EspNativeFileResources& handles, std::shared_ptr<esp_memory::Domain> domain,
      const EspSourceObservation& source, const EspNtfsSnapshotSet& set,
      std::span<std::byte> scratch, EspReadOpenedFile read, EspFileCheckpoint checkpoint,
      void* context) noexcept;
  [[nodiscard]] DWORD acquire();
  [[nodiscard]] DWORD revalidate() const noexcept;
  [[nodiscard]] std::optional<EspWinReRegistration> registration() const noexcept;
  [[nodiscard]] std::optional<esp_native_acquisition::EspNtfsEvidence>
  evidence() const noexcept;
  [[nodiscard]] EspNtfsStage stage() const noexcept { return stage_; }

 private:
  struct Stamp final {
    std::uint64_t serial{}, length{};
    std::int64_t created{}, last_write{}, changed{};
    std::array<unsigned char, 16> identity{};
    DWORD attributes{}, links{};
    bool operator==(const Stamp&) const = default;
  };

  struct Node final {
    Node(EspNativeFileResources& handles, std::wstring_view path, std::pmr::memory_resource& memory);
    std::pmr::wstring path;
    EspNativeFileResources::Handle handle;
    Stamp stamp;
  };

  struct Volume final {
    explicit Volume(EspNativeFileResources& handles, std::size_t source_index) noexcept;
    EspNativeFileResources::Handle handle;
    std::size_t source_index;
    std::uint64_t serial{};
  };

  using XmlBytes = std::pmr::vector<std::byte>;

  [[nodiscard]] bool active() const noexcept;
  [[nodiscard]] DWORD open_volume(std::size_t role, std::size_t source_index);
  [[nodiscard]] DWORD verify_volume(const Volume& volume) const noexcept;
  [[nodiscard]] DWORD hold_ancestors(Volume& volume, std::wstring_view directory);
  [[nodiscard]] DWORD hold_file(std::size_t index, const Volume& volume,
      std::wstring_view directory, std::wstring_view name, EspNativeSha256& hash);
  [[nodiscard]] DWORD open_node(Node& node, bool directory) const noexcept;
  [[nodiscard]] DWORD observe(const Node& node, bool directory, Stamp& stamp) const noexcept;

  EspNativeFileResources& handles_;
  std::shared_ptr<esp_memory::Domain> domain_;
  const EspSourceObservation& source_;
  const EspNtfsSnapshotSet& set_;
  std::span<std::byte> scratch_;
  EspReadOpenedFile read_;
  EspFileCheckpoint checkpoint_;
  void* context_;
  std::size_t windows_index_{};
  std::size_t recovery_index_{};
  std::array<wchar_t, 39> recovery_loader_{};
  std::wstring_view recovery_directory_{};
  bool ready_{};
  EspNtfsStage stage_{};
  std::array<EspFileDigest, 4> digests_{};
  std::shared_ptr<XmlBytes> xml_;
  // Windows root plus three ancestors, and dedicated recovery root plus two.
  std::array<std::optional<Volume>, 2> volumes_;
  std::array<std::optional<Node>, 7> ancestors_;
  std::array<std::optional<Node>, 4> files_;
};

}
