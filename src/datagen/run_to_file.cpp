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

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = in.h;
  startup.StartupInfo.hStdOutput = stdout_handle;
  startup.StartupInfo.hStdError = null_out.h;

  // Hand every child only the three standard handles. With plain
  // bInheritHandles = TRUE, concurrent workers inherit each other's output
  // file handles: a finished point's file then stays open inside sibling
  // generator processes, which keeps its directory-entry size stale (reads
  // back as 0) until those siblings exit.
  HANDLE inherited[3] = {in.h, stdout_handle, null_out.h};
  std::size_t inherited_count = 1;
  for (std::size_t i = 1; i < 3; ++i) {
    bool seen = false;
    for (std::size_t j = 0; j < inherited_count; ++j)
      if (inherited[j] == inherited[i])
        seen = true;
    if (!seen)
      inherited[inherited_count++] = inherited[i];
  }

  std::vector<unsigned char> attribute_storage;
  SIZE_T attribute_size = 0;
  ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
  attribute_storage.resize(attribute_size);
  bool attributes_ready = ::InitializeProcThreadAttributeList(
                              reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
                                  attribute_storage.data()),
                              1, 0, &attribute_size) != 0;
  if (attributes_ready) {
    attributes_ready =
        ::UpdateProcThreadAttribute(
            reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
                attribute_storage.data()),
            0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
            inherited_count * sizeof(HANDLE), nullptr, nullptr) != 0;
  }
  if (!attributes_ready) {
    out.error =
        "cannot restrict handle inheritance: " + win::last_error_string();
    return out;
  }
  startup.lpAttributeList =
      reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_storage.data());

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
    ::DeleteProcThreadAttributeList(startup.lpAttributeList);
    out.error = "CreateJobObjectW failed: " + win::last_error_string();
    return out;
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                 &limits, sizeof(limits))) {
    ::DeleteProcThreadAttributeList(startup.lpAttributeList);
    out.error = "SetInformationJobObject failed: " + win::last_error_string();
    return out;
  }

  const DWORD flags = CREATE_SUSPENDED | CREATE_NO_WINDOW |
                      CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
  const std::wstring cwd =
      opt.work_dir.empty() ? std::wstring{} : opt.work_dir.wstring();
  PROCESS_INFORMATION info{};
  const BOOL created = ::CreateProcessW(
      opt.exe.c_str(), buffer.data(), nullptr, nullptr, TRUE, flags, nullptr,
      cwd.empty() ? nullptr : cwd.c_str(), &startup.StartupInfo, &info);
  ::DeleteProcThreadAttributeList(startup.lpAttributeList);
  if (!created) {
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

  // Query the size through the handle while it is still open: the directory
  // entry can lag behind the actual end of file.
  if (!opt.stdout_path.empty()) {
    LARGE_INTEGER size{};
    if (::GetFileSizeEx(stdout_file.h, &size) && size.QuadPart > 0)
      out.output_size = static_cast<std::uintmax_t>(size.QuadPart);
  }

  DWORD code = 1;
  ::GetExitCodeProcess(process.get(), &code);
  out.exit_code = code;
  out.ok = code == 0;
  return out;
}

} // namespace datagen
} // namespace coding
