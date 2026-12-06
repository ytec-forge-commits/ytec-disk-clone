#include "windows_metadata_primitives.h"

#include <utility>

namespace ytec::bootrepair::detail {
namespace {
using clonecore::Result;
using clonecore::Status;
using clonecore::UniqueHandle;

clonecore::Error process_error(std::wstring_view operation, DWORD code = GetLastError()) {
  return clonecore::make_win32_error(clonecore::ErrorCode::io_failed, operation, code);
}

// Only the BCDBoot provisioning path uses this runner. The caller holds the executable,
// input files, destination directory and drive bindings until the original child is terminal.
class RecoveryBootProcess final : public IProcessRunner {
 public:
  RecoveryBootProcess(std::wstring pinned, std::function<Status()> before,
                      std::function<Status()> check, DWORD interval)
      : pinned_(std::move(pinned)), before_(std::move(before)), check_(std::move(check)), interval_(interval) {}

  Result<ProcessResult> run(const std::wstring& executable, const std::vector<std::wstring>& arguments,
                            const std::wstring& directory) override {
    using R = Result<ProcessResult>;
    if (pinned_.empty() || executable != pinned_)
      return R::failure(process_error(L"Unrecognized Recovery boot executable", ERROR_INVALID_NAME));
    if (!before_ || !check_ || interval_ == 0 || interval_ == INFINITE)
      return R::failure(process_error(L"Recovery boot writer guard", ERROR_INVALID_PARAMETER));

    UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) return R::failure(process_error(L"Create Recovery boot job"));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
      return R::failure(process_error(L"Configure Recovery boot job"));

    SIZE_T size{};
    if (InitializeProcThreadAttributeList(nullptr, 1, 0, &size) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0)
      return R::failure(process_error(L"Size Recovery boot job attributes"));
    std::vector<std::byte> storage(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size))
      return R::failure(process_error(L"Initialize Recovery boot job attributes"));
    struct Attributes {
      LPPROC_THREAD_ATTRIBUTE_LIST list;
      ~Attributes() { DeleteProcThreadAttributeList(list); }
    } attributes{startup.lpAttributeList};
    HANDLE job_value = job.get();
    if (!UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                   &job_value, sizeof(job_value), nullptr, nullptr))
      return R::failure(process_error(L"Bind Recovery boot writer to job at creation"));

    std::wstring command = quote_windows_argument(executable);
    for (const auto& arg : arguments) command += L" " + quote_windows_argument(arg);
    auto checked = before_();
    if (!checked) return R::failure(checked.error());
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                        directory.c_str(), &startup.StartupInfo, &child))
      return R::failure(process_error(L"Start owned Recovery boot writer"));
    UniqueHandle process(child.hProcess), thread(child.hThread);
    // On revocation, query failure, or an exception, closing our only job handle
    // ends the writer. Do not allow mounts or file holds to unwind before its exit.
    struct Terminal {
      UniqueHandle& job;
      HANDLE process;
      ~Terminal() {
        job.reset();
        while (WaitForSingleObject(process, INFINITE) != WAIT_OBJECT_0) Sleep(10);
      }
    } terminal{job, process.get()};
    for (;;) {
      const auto wait = WaitForSingleObject(process.get(), interval_);
      if (wait != WAIT_TIMEOUT && wait != WAIT_OBJECT_0)
        return R::failure(process_error(L"Wait for Recovery boot writer"));
      checked = check_();
      if (!checked) return R::failure(checked.error());
      if (wait == WAIT_OBJECT_0) break;
    }
    DWORD code{};
    if (!GetExitCodeProcess(process.get(), &code))
      return R::failure(process_error(L"Read Recovery boot writer exit code"));
    return R::success(ProcessResult{.exit_code = code});
  }
 private:
  std::wstring pinned_;
  std::function<Status()> before_, check_;
  DWORD interval_;
};
}  // namespace

std::unique_ptr<IProcessRunner> make_recovery_boot_process_runner(
    std::wstring pinned, std::function<Status()> before, std::function<Status()> check, DWORD interval) {
  return std::make_unique<RecoveryBootProcess>(std::move(pinned), std::move(before), std::move(check), interval);
}
}  // namespace ytec::bootrepair::detail
