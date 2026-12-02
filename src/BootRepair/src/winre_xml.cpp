#include "ytec/bootrepair/winre_xml.h"

#include <Windows.h>
#include <Objbase.h>
#include <xmllite.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <string_view>

namespace ytec::bootrepair {
namespace {

using BytesResult = clonecore::Result<std::vector<std::byte>>;
constexpr std::size_t kInputLimit = 64U * 1024U;
constexpr std::size_t kOutputLimit = 256U * 1024U;
constexpr std::wstring_view kZeroGuid = L"{00000000-0000-0000-0000-000000000000}";
constexpr auto kMalformed = HRESULT_FROM_WIN32(ERROR_XML_PARSE_ERROR);

BytesResult failure(const DWORD native_code = ERROR_XML_PARSE_ERROR,
                    const clonecore::ErrorCode code = clonecore::ErrorCode::invalid_data) {
  return BytesResult::failure({
      .code = code,
      .native_code = native_code,
      .operation = L"WinRE XML対象更新 / WinRE XML target adaptation",
      .message = L"有界XML、確認済みの旧登録、または安全な対象登録を検証できません。"
                 L" / Bounded XML or the reviewed prior/target registration could not be verified.",
  });
}

bool equal_ci(const std::wstring_view left, const std::wstring_view right) noexcept {
  return left.size() == right.size() &&
      CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                           right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool valid_guid(const std::wstring_view guid) noexcept {
  if (guid.size() != 38U || guid.front() != L'{' || guid.back() != L'}') return false;
  for (std::size_t i = 1U; i < 37U; ++i) {
    if (i == 9U || i == 14U || i == 19U || i == 24U) {
      if (guid[i] != L'-') return false;
    } else if (!((guid[i] >= L'0' && guid[i] <= L'9') ||
                 (guid[i] >= L'a' && guid[i] <= L'f') ||
                 (guid[i] >= L'A' && guid[i] <= L'F'))) {
      return false;
    }
  }
  return true;
}

bool valid_binding(std::wstring_view bcd, std::wstring_view path, std::wstring_view guid,
                   std::uint32_t signature, std::uint64_t offset) noexcept {
  const bool zero_location = equal_ci(guid, kZeroGuid);
  return valid_guid(bcd) && !equal_ci(bcd, kZeroGuid) && valid_guid(guid) &&
      ((signature != 0U && zero_location) || (signature == 0U && !zero_location)) &&
      offset != 0U && offset % 512U == 0U &&
      (equal_ci(path, L"\\Recovery\\WindowsRE") ||
       equal_ci(path, L"\\Windows\\System32\\Recovery"));
}

bool valid_binding(const WinReXmlBinding& binding) noexcept {
  return valid_binding(binding.recovery_bcd_guid, binding.location_path, binding.location_guid,
      binding.mbr_signature, binding.partition_offset);
}

template <typename T> struct Releaser final {
  void operator()(T* value) const noexcept { if (value) value->Release(); }
};
template <typename T> using ComOwner = std::unique_ptr<T, Releaser<T>>;

// A rejected budget must unwind through the caller of allocate. MSVC's debug
// PMR containers can allocate an iterator proxy from a noexcept constructor.
class XmlText final {
 public:
  XmlText() = default;
  ~XmlText() {
    if (storage_) resource_->deallocate(storage_, allocated_bytes(), alignof(wchar_t));
  }
  XmlText(const XmlText&) = delete;
  XmlText& operator=(const XmlText&) = delete;

  void assign(const wchar_t* value, UINT length, std::pmr::memory_resource& scratch) {
    if (length == 0U) return;
    size_ = length;
    resource_ = &scratch;
    storage_ = static_cast<wchar_t*>(resource_->allocate(allocated_bytes(), alignof(wchar_t)));
    std::copy_n(value, size_, storage_);
    storage_[size_] = L'\0';
  }

  [[nodiscard]] const wchar_t* c_str() const noexcept { return storage_ ? storage_ : L""; }
  [[nodiscard]] std::wstring_view view() const noexcept { return {c_str(), size_}; }

 private:
  [[nodiscard]] std::size_t allocated_bytes() const noexcept { return (size_ + 1U) * sizeof(wchar_t); }
  std::pmr::memory_resource* resource_{};
  wchar_t* storage_{};
  std::size_t size_{};
};

struct Attribute final {
  XmlText prefix;
  XmlText name;
  XmlText uri;
  XmlText value;
};

HRESULT read_attributes(IXmlReader& reader, std::span<Attribute> result, std::size_t& count,
    std::pmr::memory_resource& scratch) {
  HRESULT hr = reader.MoveToFirstAttribute();
  while (hr == S_OK) {
    if (count == result.size()) return E_INVALIDARG;
    const wchar_t* prefix{}; const wchar_t* name{};
    const wchar_t* uri{}; const wchar_t* value{};
    UINT pl{}, nl{}, ul{}, vl{};
    if (FAILED(hr = reader.GetPrefix(&prefix, &pl)) ||
        FAILED(hr = reader.GetLocalName(&name, &nl)) ||
        FAILED(hr = reader.GetNamespaceUri(&uri, &ul)) ||
        FAILED(hr = reader.GetValue(&value, &vl))) return hr;
    auto& attr = result[count++];
    attr.prefix.assign(prefix, pl, scratch);
    attr.name.assign(name, nl, scratch);
    attr.uri.assign(uri, ul, scratch);
    attr.value.assign(value, vl, scratch);
    hr = reader.MoveToNextAttribute();
  }
  if (FAILED(hr)) return hr;
  hr = reader.MoveToElement();
  return FAILED(hr) ? hr : S_OK;
}

std::optional<std::wstring_view> attribute(std::span<const Attribute> attributes,
                                           std::wstring_view name) {
  const auto found = std::find_if(attributes.begin(), attributes.end(), [&](const auto& attr) {
    return attr.name.view() == name && attr.uri.view().empty() && attr.prefix.view().empty();
  });
  return found == attributes.end() ? std::nullopt : std::optional(found->value.view());
}

std::optional<std::uint64_t> decimal(std::optional<std::wstring_view> value) noexcept {
  if (!value || value->empty()) return std::nullopt;
  std::uint64_t number{};
  for (const wchar_t c : *value) {
    if (c < L'0' || c > L'9') return std::nullopt;
    const auto digit = static_cast<unsigned>(c - L'0');
    if (number > ((std::numeric_limits<std::uint64_t>::max)() - digit) / 10U) {
      return std::nullopt;
    }
    number = number * 10U + digit;
  }
  return number;
}

const wchar_t* optional_text(const XmlText& text) noexcept {
  return text.view().empty() ? nullptr : text.c_str();
}

template<std::size_t N>
bool assign_field(std::array<wchar_t, N>& field, std::wstring_view value) {
  if (value.size() >= N) return false;
  std::copy(value.begin(), value.end(), field.begin());
  field[value.size()] = L'\0';
  return true;
}

HRESULT scan_xml(IUnknown& source, IUnknown& output, std::pmr::memory_resource& scratch,
    const WinReXmlBinding* before, const WinReXmlBinding* target,
    WinReXmlSnapshotFields* observed, bool require_installed_source,
    WinReXmlCheckpoint checkpoint = nullptr, void* context = nullptr) {
  constexpr auto cancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);
  if (checkpoint && !checkpoint(context)) return cancelled;
  IXmlReader* raw_reader{};
  HRESULT hr = CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(&raw_reader), nullptr);
  ComOwner<IXmlReader> reader(raw_reader);
  if (FAILED(hr) || !reader) return FAILED(hr) ? hr : E_UNEXPECTED;
  if (FAILED(hr = reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
      FAILED(hr = reader->SetProperty(XmlReaderProperty_XmlResolver, 0)) ||
      FAILED(hr = reader->SetProperty(XmlReaderProperty_MaxElementDepth, 32)) ||
      FAILED(hr = reader->SetProperty(XmlReaderProperty_ConformanceLevel, XmlConformanceLevel_Document)) ||
      FAILED(hr = reader->SetInput(&source))) return hr;

  IXmlWriter* raw_writer{};
  hr = CreateXmlWriter(__uuidof(IXmlWriter), reinterpret_cast<void**>(&raw_writer), nullptr);
  ComOwner<IXmlWriter> writer(raw_writer);
  if (FAILED(hr) || !writer) return FAILED(hr) ? hr : E_UNEXPECTED;
  if (FAILED(hr = writer->SetOutput(&output)) ||
      FAILED(hr = writer->WriteStartDocument(XmlStandalone_Omit))) return hr;

  std::size_t nodes{}, roots{}, bcd_count{}, location_count{}, install_count{};
  std::optional<UINT> critical_depth;
  XmlNodeType kind{};
  while ((hr = reader->Read(&kind)) == S_OK) {
    if (checkpoint && !checkpoint(context)) return cancelled;
    if (++nodes > 4096U || kind == XmlNodeType_DocumentType) return kMalformed;
    UINT depth{};
    if (FAILED(reader->GetDepth(&depth))) return kMalformed;
    if (critical_depth && kind == XmlNodeType_Element && depth > *critical_depth) return kMalformed;
    if (critical_depth && (kind == XmlNodeType_Text || kind == XmlNodeType_CDATA)) return kMalformed;
    if (critical_depth && kind == XmlNodeType_EndElement && depth == *critical_depth) critical_depth.reset();
    if (kind == XmlNodeType_XmlDeclaration) continue;
    if (kind != XmlNodeType_Element) {
      if (FAILED(hr = writer->WriteNodeShallow(reader.get(), FALSE))) return hr;
      continue;
    }

    const wchar_t* raw_name{}; const wchar_t* raw_uri{}; const wchar_t* raw_prefix{};
    UINT nl{}, ul{}, pl{};
    if (FAILED(reader->GetLocalName(&raw_name, &nl)) ||
        FAILED(reader->GetNamespaceUri(&raw_uri, &ul)) ||
        FAILED(reader->GetPrefix(&raw_prefix, &pl))) return kMalformed;
    XmlText name, uri, prefix;
    name.assign(raw_name, nl, scratch);
    uri.assign(raw_uri, ul, scratch);
    prefix.assign(raw_prefix, pl, scratch);
    const bool empty = reader->IsEmptyElement() != FALSE;
    std::array<Attribute, 64> attribute_storage;
    std::size_t count{};
    if (FAILED(hr = read_attributes(*reader, attribute_storage, count, scratch))) return hr;
    const auto attributes = std::span(attribute_storage).first(count);
    if (depth == 0U) {
      const auto version = attribute(attributes, L"version");
      if (++roots != 1U || name.view() != L"WindowsRE" || !uri.view().empty() || !prefix.view().empty() ||
          !version || *version != L"2.0") return kMalformed;
    }
    const bool bcd = depth == 1U && name.view() == L"WinreBCD";
    const bool location = depth == 1U && name.view() == L"WinreLocation";
    const bool install = require_installed_source && name.view() == L"InstallState";
    if(install) {
      const auto state=attribute(attributes,L"state");
      if(depth!=1U||!uri.view().empty()||!prefix.view().empty()||++install_count!=1U||!state||*state!=L"1")return kMalformed;
    }
    if ((bcd || location) && (!uri.view().empty() || !prefix.view().empty())) return kMalformed;
    if (bcd) {
      const auto id = attribute(attributes, L"id");
      if (++bcd_count != 1U || !id ||
          (before && !equal_ci(*id, before->recovery_bcd_guid)) ||
          (observed && !assign_field(observed->recovery_bcd_guid, *id))) return kMalformed;
    }
    if (location) {
      const auto path = attribute(attributes, L"path");
      const auto guid = attribute(attributes, L"guid");
      const auto id = decimal(attribute(attributes, L"id"));
      const auto offset = decimal(attribute(attributes, L"offset"));
      if (++location_count != 1U || !path || !guid || !id || !offset ||
          *id > (std::numeric_limits<std::uint32_t>::max)() ||
          (before && (!equal_ci(*path, before->location_path) || !equal_ci(*guid, before->location_guid) ||
          *id != before->mbr_signature || *offset != before->partition_offset))) return kMalformed;
      if (observed) {
        if (!assign_field(observed->location_path, *path) ||
            !assign_field(observed->location_guid, *guid)) return kMalformed;
        observed->mbr_signature = static_cast<std::uint32_t>(*id);
        observed->partition_offset = *offset;
      }
    }
    if ((bcd || location || install) && !empty) critical_depth = depth;
    if (FAILED(hr = writer->WriteStartElement(optional_text(prefix), name.c_str(), optional_text(uri)))) {
      return hr;
    }
    for (const auto& attr : attributes) {
      const auto attr_name = attr.name.view();
      auto* value = attr.value.c_str();
      std::array<wchar_t, 21> digits;
      if (target && attr.prefix.view().empty() && attr.uri.view().empty()) {
        if (bcd && attr_name == L"id") value = target->recovery_bcd_guid.c_str();
        if (location) {
          if (attr_name == L"path") value = target->location_path.c_str();
          else if (attr_name == L"guid") value = target->location_guid.c_str();
          else if (attr_name == L"id" || attr_name == L"offset") {
            const auto number = attr_name == L"id" ? target->mbr_signature : target->partition_offset;
            if (_ui64tow_s(number, digits.data(), digits.size(), 10) != 0) return E_UNEXPECTED;
            value = digits.data();
          }
        }
      }
      if (FAILED(hr = writer->WriteAttributeString(optional_text(attr.prefix), attr.name.c_str(),
                                                    optional_text(attr.uri), value))) {
        return hr;
      }
    }
    if (empty && FAILED(hr = writer->WriteEndElement())) return hr;
  }
  if (hr != S_FALSE || roots != 1U || bcd_count != 1U || location_count != 1U ||
      (require_installed_source && install_count!=1U)) return kMalformed;
  if (observed && !valid_binding(observed->recovery_bcd_guid.data(), observed->location_path.data(),
      observed->location_guid.data(), observed->mbr_signature, observed->partition_offset)) return kMalformed;
  if (checkpoint && !checkpoint(context)) return cancelled;
  if (FAILED(hr = writer->WriteEndDocument())) return hr;
  return writer->Flush();
}

BytesResult rewrite(std::span<const std::byte> input, const WinReXmlBinding* before,
    const WinReXmlBinding* target, WinReXmlBinding* observed = nullptr,
    bool require_installed_source = false) {
  if (input.empty() || input.size() > kInputLimit ||
      (before == nullptr) != (target == nullptr) || (!before && !observed) ||
      (before && (!valid_binding(*before) || !valid_binding(*target)))) {
    return failure(ERROR_INVALID_PARAMETER, clonecore::ErrorCode::invalid_argument);
  }
  IStream* raw_input{};
  HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, &raw_input);
  ComOwner<IStream> source(raw_input);
  if (FAILED(hr) || !source) return failure(static_cast<DWORD>(hr));
  ULONG written{};
  hr = source->Write(input.data(), static_cast<ULONG>(input.size()), &written);
  if (FAILED(hr) || written != input.size()) return failure(static_cast<DWORD>(hr));
  hr = source->Seek({}, STREAM_SEEK_SET, nullptr);
  if (FAILED(hr)) return failure(static_cast<DWORD>(hr));

  IStream* raw_output{};
  hr = CreateStreamOnHGlobal(nullptr, TRUE, &raw_output);
  ComOwner<IStream> output(raw_output);
  if (FAILED(hr) || !output) return failure(static_cast<DWORD>(hr));
  WinReXmlSnapshotFields fields;
  hr = scan_xml(*source, *output, *std::pmr::new_delete_resource(), before, target,
      observed ? &fields : nullptr, require_installed_source);
  if (FAILED(hr)) return hr == kMalformed ? failure() : failure(static_cast<DWORD>(hr));
  STATSTG stat{};
  if (FAILED(hr = output->Stat(&stat, STATFLAG_NONAME)) ||
      stat.cbSize.QuadPart == 0U || stat.cbSize.QuadPart > kOutputLimit) return failure(static_cast<DWORD>(hr));
  std::vector<std::byte> bytes(static_cast<std::size_t>(stat.cbSize.QuadPart));
  if (FAILED(hr = output->Seek({}, STREAM_SEEK_SET, nullptr))) return failure(static_cast<DWORD>(hr));
  ULONG read{};
  hr = output->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &read);
  if (FAILED(hr) || read != bytes.size()) return failure(static_cast<DWORD>(hr));
  if (observed) {
    *observed = {fields.recovery_bcd_guid.data(), fields.location_path.data(),
        fields.mbr_signature, fields.partition_offset, fields.location_guid.data()};
  }
  return BytesResult::success(std::move(bytes));
}

class SnapshotXmlStream final : public ISequentialStream {
 public:
  static ComOwner<SnapshotXmlStream> create(std::pmr::memory_resource& memory,
      const std::shared_ptr<const std::byte>& input, std::size_t length, bool counting) {
    auto* storage = memory.allocate(sizeof(SnapshotXmlStream), alignof(SnapshotXmlStream));
    return ComOwner<SnapshotXmlStream>(new (storage) SnapshotXmlStream(memory, input, length, counting));
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) noexcept override {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (id != __uuidof(IUnknown) && id != __uuidof(ISequentialStream)) return E_NOINTERFACE;
    *object = static_cast<ISequentialStream*>(this);
    AddRef();
    return S_OK;
  }

  ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references_; }

  ULONG STDMETHODCALLTYPE Release() noexcept override {
    const auto remaining = --references_;
    if (remaining == 0U) {
      const auto keep_owner = std::move(input_);
      auto& memory = memory_;
      this->~SnapshotXmlStream();
      memory.deallocate(this, sizeof(SnapshotXmlStream), alignof(SnapshotXmlStream));
    }
    return remaining;
  }

  HRESULT STDMETHODCALLTYPE Read(void* buffer, ULONG requested, ULONG* read) noexcept override {
    if (read) *read = 0;
    if (counting_) return STG_E_ACCESSDENIED;
    if (requested != 0U && !buffer) return STG_E_INVALIDPOINTER;
    const auto count = (std::min)(static_cast<std::size_t>(requested), length_ - position_);
    if (count != 0U) std::memcpy(buffer, input_.get() + position_, count);
    position_ += count;
    if (read) *read = static_cast<ULONG>(count);
    return count == requested ? S_OK : S_FALSE;
  }

  HRESULT STDMETHODCALLTYPE Write(const void* buffer, ULONG requested, ULONG* written) noexcept override {
    if (written) *written = 0;
    if (!counting_) return STG_E_ACCESSDENIED;
    if (requested != 0U && !buffer) return STG_E_INVALIDPOINTER;
    if (failed_ || requested > kOutputLimit - position_) {
      failed_ = true;
      return STG_E_MEDIUMFULL;
    }
    position_ += requested;
    if (written) *written = requested;
    return S_OK;
  }

  [[nodiscard]] bool complete_output() const noexcept {
    return counting_ && !failed_ && position_ != 0U;
  }

 private:
  SnapshotXmlStream(std::pmr::memory_resource& memory,
      const std::shared_ptr<const std::byte>& input, std::size_t length, bool counting) noexcept
      : memory_(memory), input_(input), length_(length), counting_(counting) {}

  std::pmr::memory_resource& memory_;
  std::shared_ptr<const std::byte> input_;
  std::size_t length_{};
  std::size_t position_{};
  ULONG references_{1};
  bool counting_{};
  bool failed_{};
};

}  // namespace

bool inspect_winre_xml_snapshot(std::shared_ptr<const std::byte> input, std::size_t length,
    std::pmr::memory_resource& control, std::pmr::memory_resource& scratch,
    WinReXmlSnapshotFields& fields, WinReXmlCheckpoint checkpoint, void* context) {
  if (!input || length == 0U || length > kInputLimit) return false;
  const auto source = SnapshotXmlStream::create(control, input, length, false);
  const auto sink = SnapshotXmlStream::create(control, input, 0, true);
  WinReXmlSnapshotFields observed;
  if (FAILED(scan_xml(*source, *sink, scratch, nullptr, nullptr, &observed, false,
      checkpoint, context)) || !sink->complete_output() || (checkpoint && !checkpoint(context))) return false;
  fields = observed;
  return true;
}

clonecore::Result<WinReXmlBinding> inspect_winre_xml_binding(
    const std::span<const std::byte> input) {
  using R = clonecore::Result<WinReXmlBinding>;
  try {
    WinReXmlBinding observed;
    const auto parsed = rewrite(input, nullptr, nullptr, &observed);
    if (!parsed) return R::failure(parsed.error());
    return R::success(std::move(observed));
  } catch (const std::bad_alloc&) {
    return R::failure(failure(ERROR_NOT_ENOUGH_MEMORY, clonecore::ErrorCode::internal_error).error());
  }
}

clonecore::Result<WinReBcdBinding> inspect_enabled_source_winre_registration(
    std::span<const std::byte> xml_snapshot,std::span<const std::byte> bcd_snapshot,
    const WinReSourceRegistrationRequest& request) {
  using R=clonecore::Result<WinReBcdBinding>;
  const auto invalid=[](){return R::failure(failure(ERROR_INVALID_DATA,
      clonecore::ErrorCode::verification_failed).error());};
  try {
    if(equal_ci(request.recovery_directory,L"\\Windows\\System32\\Recovery")&&
        request.windows_partition!=request.recovery_partition)return invalid();
    WinReXmlBinding observed;
    const auto parsed=rewrite(xml_snapshot,nullptr,nullptr,&observed,true);
    if(!parsed)return R::failure(parsed.error());
    const WinReBcdSourceRequest bcd_request{observed.recovery_bcd_guid,request.windows_partition,
        request.recovery_partition,request.firmware,request.recovery_directory};
    const auto binding=inspect_enabled_source_winre_bcd(bcd_snapshot,bcd_request);
    if(!binding)return R::failure(binding.error());
    const auto expected=build_winre_xml_target_binding(binding.value(),request.recovery_partition_offset);
    if(!expected)return R::failure(expected.error());
    if(!equal_ci(observed.recovery_bcd_guid,expected.value().recovery_bcd_guid)||
        !equal_ci(observed.location_path,expected.value().location_path)||
        !equal_ci(observed.location_guid,expected.value().location_guid)||
        observed.mbr_signature!=expected.value().mbr_signature||
        observed.partition_offset!=expected.value().partition_offset)return invalid();
    return binding;
  }catch(const std::bad_alloc&) {
    return R::failure(failure(ERROR_NOT_ENOUGH_MEMORY,clonecore::ErrorCode::internal_error).error());
  }
}

clonecore::Result<WinReXmlBinding> build_winre_xml_target_binding(
    const WinReBcdBinding& binding, std::uint64_t recovery_partition_offset) {
  using R=clonecore::Result<WinReXmlBinding>;
  const auto reject=[](){return R::failure(failure(ERROR_INVALID_PARAMETER,clonecore::ErrorCode::invalid_argument).error());};
  try {
    WinReXmlBinding target{binding.recovery_loader_guid,binding.recovery_directory,0U,
        recovery_partition_offset,std::wstring(kZeroGuid)};
    if(const auto* mbr=std::get_if<BcdMbrPartitionReference>(&binding.recovery_partition)){
      if(mbr->offset!=recovery_partition_offset)return reject();
      target.mbr_signature=mbr->signature;
    }else{
      const auto& gpt=std::get<BcdGptPartitionReference>(binding.recovery_partition);
      if(std::all_of(gpt.partition_guid.begin(),gpt.partition_guid.end(),[](auto b){return b==std::byte{};}))return reject();
      GUID disk{};static_assert(sizeof(disk)==sizeof(gpt.disk_guid));
      std::memcpy(&disk,gpt.disk_guid.data(),sizeof(disk));
      wchar_t text[39]{};
      if(StringFromGUID2(disk,text,39)!=39)return reject();
      target.location_guid=text;
    }
    if(!valid_binding(target))return reject();
    return R::success(std::move(target));
  }catch(const std::bad_alloc&){
    return R::failure(failure(ERROR_NOT_ENOUGH_MEMORY,clonecore::ErrorCode::internal_error).error());
  }
}

BytesResult rewrite_winre_xml_for_target(
    const std::span<const std::byte> input,
    const WinReXmlBinding& expected_before, const WinReXmlBinding& target) {
  try {
    return rewrite(input, &expected_before, &target);
  } catch (const std::bad_alloc&) {
    return failure(ERROR_NOT_ENOUGH_MEMORY, clonecore::ErrorCode::internal_error);
  }
}

}  // namespace ytec::bootrepair
