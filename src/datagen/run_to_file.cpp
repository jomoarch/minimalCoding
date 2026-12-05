#include "datagen/run_to_file.hpp"

#include "base/handle.hpp"
#include "base/win_error.hpp"

#include <algorithm>
#include <string>

namespace coding {
namespace datagen {

namespace {

std::wstring widen(const std::string &text) {
  if (text.empty())
    return {};
  const int units = MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (units <= 0)
    return {};
  std::wstring out(static_cast<std::size_t>(units), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), units);
  return out;
}

std::wstring quote(const std::wstring &arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
    return arg;
  std::wstring out = L"\"";
  for (wchar_t c : arg) {
    if (c == L'"')
      out.push_back(L'\\');
    out.push_back(c);
  }
  out.push_back(L'"');
  return out;
}

struct FileHandle {
  HANDLE h{INVALID_HANDLE_VALUE};
  ~FileHandle() {
    if (h != INVALID_HANDLE_VALUE && h != nullptr)
      ::CloseHandle(h);
  }
  bool open_read(const std::filesystem::path &path) {
    return open(path, GENERIC_READ, OPEN_EXISTING);
  }
  bool open_write(const std::filesystem::path &path) {
    return open(path, GENERIC_WRITE, CREATE_ALWAYS);
  }
  bool open_null() {
    return open(L"NUL", GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);
  }

private:
  bool open(const std::wstring &path, DWORD access, DWORD disposition) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    h = ::CreateFileW(path.c_str(), access,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      &sa, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h != INVALID_HANDLE_VALUE;
  }
};

} // namespace

RunFileResult run_to_files(const RunFileOption &opt) {
  RunFileResult out;

  FileHandle in;
  if (opt.stdin_path.empty()) {
    if (!in.open_null()) {
      out.error = "cannot open NUL: " + win::last_error_string();
      return out;
    }
  } else if (!in.open_read(opt.stdin_path)) {
    out.error = "cannot open " + opt.stdin_path.string() + ": " +
                win::last_error_string();
    return out;
  }
  FileHandle null_out;
  if (!null_out.open_null()) {
    out.error = "cannot open NUL: " + win::last_error_string();
    return out;
  }
  FileHandle stdout_file;
  HANDLE stdout_handle = null_out.h;
  if (!opt.stdout_path.empty()) {
    if (!stdout_file.open_write(opt.stdout_path)) {
      out.error = "cannot create " + opt.stdout_path.string() + ": " +
                  win::last_error_string();
      return out;
    }
    stdout_handle = stdout_file.h;
  }

  if (!in.h || !null_out.h || !stdout_handle) {
    out.error = "connot prepare the standard handles";
    return out;
  }

  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = in.h;
  startup.hStdOutput = stdout_handle;
  startup.hStdError = null_out.h;

  std::wstring command;
  command += quote(opt.exe.wstring());
  for (const std::string &arg : opt.args) {
    command += L' ';
    command += quote(widen(arg));
  }
  std::vector<wchar_t> buffer(command.begin(), command.end());
  buffer.push_back(L'\0');

  HandleGuard job(::CreateJobObjectW(nullptr, nullptr));
  if (!job.valid()) {
    out.error = "CreateJobObjectW failed: " + win::last_error_string();
    return out;
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                 &limits, sizeof(limits))) {
    out.error = "SetInformationJobObject failed: " + win::last_error_string();
    return out;
  }

  const DWORD flags =
      CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
  const std::wstring cwd =
      opt.work_dir.empty() ? std::wstring{} : opt.work_dir.wstring();
  PROCESS_INFORMATION info{};
  if (!::CreateProcessW(opt.exe.c_str(), buffer.data(), nullptr, nullptr, TRUE,
                        flags, nullptr, cwd.empty() ? nullptr : cwd.c_str(),
                        &startup, &info)) {
    out.error = "CreateProcessW failed: " + win::last_error_string();
    return out;
  }
  HandleGuard process(info.hProcess);
  HandleGuard thread(info.hThread);

  if (!::AssignProcessToJobObject(job.get(), process.get())) {
    out.error = "AssignProcessToJobObject failed: " + win::last_error_string();
    ::TerminateProcess(process.get(), 1);
    return out;
  }

  out.started = true;
  if (opt.on_started)
    opt.on_started(job.get());

  ::ResumeThread(thread.get());
  ::WaitForSingleObject(process.get(), INFINITE);

  DWORD code = 1;
  ::GetExitCodeProcess(process.get(), &code);
  out.exit_code = code;
  out.ok = code == 0;
  return out;
}

} // namespace datagen
} // namespace coding
