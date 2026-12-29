// arena.cpp —— 3v3 AI 程序对抗竞技场 裁判 / 对局程序（Windows）。规则全部来自 hexarena.hpp。
//
// 编译：g++ -std=c++17 -O2 -static -municode arena.cpp -o arena.exe
//
// 用法：
//   arena play <A1.exe> <A2.exe> <A3.exe> <B1.exe> <B2.exe> <B3.exe> [选项]
//   arena batch [选项] < 任务
//   arena calib

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <userenv.h>

#include "hexarena.hpp"
#include "protocol_v3.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <cwctype>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <x86intrin.h>
#endif

using hexarena::i64;

namespace {

struct Limits {
    double step_ms = 10, first_ms = 1000, wall_ms = 1000, first_wall_ms = 5000;
    int max_timeouts = 30;
    long long mem_mb = 1024;
    int max_procs = 1;
    bool sandbox = false;
};

constexpr size_t MAX_LINE = 1000;
constexpr size_t MAX_PARTIAL = 100000;
constexpr size_t MAX_PENDING = 64;
constexpr size_t MAX_OUT_BYTES = 16u << 20;
constexpr size_t STDERR_CAP = 1u << 20;
constexpr DWORD THREAD_JOIN_MS = 2000;

Limits g_lim;
hexarena::Config g_cfg;
hexarena_proto::Mode g_mode = hexarena_proto::Mode::Classic;
bool g_legacy_proto = false;
int g_payload_variant = 14;
bool g_payload_mirror = false;
int g_crown_gate = 1;
int g_crown_traits = 15;
std::string g_map_arg;
bool g_has_custom_steps = false;
i64 g_custom_steps = 3000;
std::wstring g_stderr_dir, g_replay_dir;
double g_per_ms = 1;
std::mutex g_out_mu;
std::wstring g_box_root;

void emit(const std::string& line) {
    std::lock_guard<std::mutex> lk(g_out_mu);
    if (std::fputs(line.c_str(), stdout) < 0 || std::fputc('\n', stdout) == EOF || std::fflush(stdout) != 0)
        ExitProcess(4);
}

[[noreturn]] void fatal(const std::string& what) {
    {
        std::lock_guard<std::mutex> lk(g_out_mu);
        std::fputs(("X " + what + "\n").c_str(), stdout);
        std::fflush(stdout);
    }
    std::fflush(nullptr);
    ExitProcess(3);
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::string utf8_fix(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const unsigned char c = (unsigned char)s[i];
        size_t len = 0;
        unsigned cp = 0;
        if (c < 0x80) len = 1, cp = c;
        else if ((c & 0xE0) == 0xC0) len = 2, cp = c & 0x1F;
        else if ((c & 0xF0) == 0xE0) len = 3, cp = c & 0x0F;
        else if ((c & 0xF8) == 0xF0) len = 4, cp = c & 0x07;
        bool ok = len > 0 && i + len <= n;
        for (size_t k = 1; ok && k < len; ++k) {
            const unsigned char d = (unsigned char)s[i + k];
            if ((d & 0xC0) != 0x80) ok = false;
            else cp = (cp << 6) | (d & 0x3F);
        }
        if (ok && ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
                   (cp >= 0xD800 && cp <= 0xDFFF)))
            ok = false;
        if (ok) { o.append(s, i, len); i += len; }
        else { o += "\xEF\xBF\xBD"; ++i; }
    }
    return o;
}

std::string safe_raw(const std::string& s, size_t maxlen = 80) {
    std::string o;
    const size_t n = s.size() < maxlen ? s.size() : maxlen;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c == '\\') o += "\\\\";
        else if (c >= 0x20 && c < 0x7F) o += char(c);
        else {
            char b[8];
            std::snprintf(b, sizeof b, "\\x%02X", c);
            o += b;
        }
    }
    if (s.size() > maxlen) o += "...";
    return o;
}

std::string json_str(const std::string& raw) {
    const std::string s = utf8_fix(raw);
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += char(c);
        else if (c < 0x20 || c == 0x7F) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        } else o += char(c);
    }
    return o + "\"";
}

std::string num2(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}

std::string win_err(DWORD e) { return std::to_string(e); }

std::string write_file_atomic(const std::wstring& path, const std::string& data) {
    const std::wstring tmp = path + L".tmp" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                             std::to_wstring(GetCurrentThreadId());
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return "建不了文件（错误 " + win_err(GetLastError()) + "）";
    size_t done = 0;
    std::string err;
    while (done < data.size()) {
        const DWORD want = DWORD(std::min<size_t>(data.size() - done, 1u << 24));
        DWORD w = 0;
        if (!WriteFile(f, data.data() + done, want, &w, nullptr) || w == 0) {
            err = "写入失败（错误 " + win_err(GetLastError()) + "）";
            break;
        }
        done += w;
    }
    if (err.empty() && !FlushFileBuffers(f)) err = "落盘失败（错误 " + win_err(GetLastError()) + "）";
    if (!CloseHandle(f) && err.empty()) err = "关闭失败（错误 " + win_err(GetLastError()) + "）";
    if (err.empty() && !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        err = "替换目标文件失败（错误 " + win_err(GetLastError()) + "）";
    if (!err.empty()) DeleteFileW(tmp.c_str());
    return err;
}

double measure_per_ms() {
    if (const char* t = std::getenv("HEXARENA_CYCLES_PER_MS"))
        if (std::atof(t) > 0) return std::atof(t);
#if defined(__x86_64__) || defined(__i386__)
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid_max(0, nullptr) >= 0x15 && __get_cpuid(0x15, &a, &b, &c, &d) && a && b && c) {
        const unsigned long long hz = (unsigned long long)c * b / a;
        if (hz > 100000000ULL) return double(hz / 1000);
    }
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const unsigned long long c0 = __rdtsc();
    do QueryPerformanceCounter(&t1);
    while (double(t1.QuadPart - t0.QuadPart) / double(f.QuadPart) < 0.25);
    const unsigned long long c1 = __rdtsc();
    const double ms = 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(f.QuadPart);
    return double((long long)(double(c1 - c0) / ms / 100.0 + 0.5) * 100);
#else
    return 1e6;
#endif
}

double now_ms() {
    static LARGE_INTEGER f = [] {
        LARGE_INTEGER x;
        QueryPerformanceFrequency(&x);
        return x;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return 1000.0 * double(t.QuadPart) / double(f.QuadPart);
}

// -------------------------------------------------------------------- 进程树 CPU 计量

struct CpuTracker {
    std::mutex mu;
    HANDLE job = nullptr;
    std::vector<std::pair<DWORD, HANDLE>> procs;
    double last = 0;

    ~CpuTracker() {
        for (auto& p : procs) CloseHandle(p.second);
        if (job) CloseHandle(job);
    }
    void add(DWORD pid, HANDLE h) {
        std::lock_guard<std::mutex> lk(mu);
        HANDLE d = nullptr;
        if (DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d, PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0))
            procs.push_back({pid, d});
    }
    double cycles() {
        std::lock_guard<std::mutex> lk(mu);
        if (g_lim.max_procs <= 1 && procs.size() == 1) {
            ULONG64 c = 0;
            QueryProcessCycleTime(procs[0].second, &c);
            double s = double(c);
            if (s < last) s = last;
            last = s;
            return s;
        }
        if (job) {
            struct {
                JOBOBJECT_BASIC_PROCESS_ID_LIST h;
                ULONG_PTR more[255];
            } buf{};
            buf.h.NumberOfAssignedProcesses = 256;
            if (QueryInformationJobObject(job, JobObjectBasicProcessIdList, &buf, sizeof buf, nullptr) ||
                GetLastError() == ERROR_MORE_DATA) {
                for (ULONG i = 0; i < buf.h.NumberOfProcessIdsInList && i < 256; ++i) {
                    const DWORD pid = DWORD(buf.h.ProcessIdList[i]);
                    bool known = false;
                    for (auto& p : procs) if (p.first == pid) known = true;
                    if (!known)
                        if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) procs.push_back({pid, h});
                }
            }
        }
        double s = 0, tracked_ms = 0;
        for (auto& p : procs) {
            ULONG64 c = 0;
            QueryProcessCycleTime(p.second, &c);
            s += double(c);
            FILETIME a, b, k, u;
            if (GetProcessTimes(p.second, &a, &b, &k, &u))
                tracked_ms += double((ULONGLONG(k.dwHighDateTime) << 32 | k.dwLowDateTime) +
                                     (ULONGLONG(u.dwHighDateTime) << 32 | u.dwLowDateTime)) / 1e4;
        }
        if (job) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION a{};
            if (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &a, sizeof a, nullptr) &&
                a.TotalProcesses > procs.size()) {
                const double dead_ms = double(a.TotalUserTime.QuadPart + a.TotalKernelTime.QuadPart) / 1e4 - tracked_ms;
                if (dead_ms > 0) s += dead_ms * g_per_ms;
            }
        }
        if (s < last) s = last;
        last = s;
        return s;
    }
    double job_ms() {
        std::lock_guard<std::mutex> lk(mu);
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION a{};
        if (!job || !QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &a, sizeof a, nullptr)) return -1;
        return double(a.TotalUserTime.QuadPart + a.TotalKernelTime.QuadPart) / 1e4;
    }
};

// -------------------------------------------------------------------- 读线程

struct Notifier {
    std::mutex mu;
    std::condition_variable cv;
    void notify() {
        std::lock_guard<std::mutex> lk(mu);
        cv.notify_all();
    }
};

struct Line {
    std::string text;
    double cycles;
    double recv_ms;
    bool too_long;
    size_t len;
};

struct OutState {
    std::mutex mu;
    std::deque<Line> lines;
    bool eof = false;
    bool flood = false;
    std::string flood_why;
    size_t total = 0;
    std::atomic<bool> stop{false};
    HANDLE pipe = nullptr;
    HANDLE job = nullptr;
    std::shared_ptr<Notifier> note;
    std::shared_ptr<CpuTracker> cpu;
};

DWORD WINAPI out_reader(LPVOID arg) {
    std::shared_ptr<OutState> st = *static_cast<std::shared_ptr<OutState>*>(arg);
    delete static_cast<std::shared_ptr<OutState>*>(arg);
    std::string buf;
    char chunk[4096];
    bool overflow = false;
    auto flood = [&](const std::string& why) {
        {
            std::lock_guard<std::mutex> lk(st->mu);
            st->flood = true;
            st->flood_why = why;
        }
        if (st->job) TerminateJobObject(st->job, 1);
    };
    while (!st->stop) {
        DWORD n = 0;
        if (!ReadFile(st->pipe, chunk, sizeof chunk, &n, nullptr) || n == 0) break;
        st->total += n;
        if (st->total > MAX_OUT_BYTES) {
            flood("标准输出累计超过 " + std::to_string(MAX_OUT_BYTES >> 20) + " MB");
            break;
        }
        buf.append(chunk, n);
        size_t pos;
        bool stop_now = false;
        while ((pos = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            const bool too_long = overflow || line.size() > MAX_LINE;
            const size_t len = overflow ? MAX_PARTIAL + line.size() : line.size();
            overflow = false;
            if (!too_long && line.find_first_not_of(" \t\r") == std::string::npos) continue;
            const double cyc = st->cpu->cycles();
            const double rt = now_ms();
            size_t pending;
            {
                std::lock_guard<std::mutex> lk(st->mu);
                st->lines.push_back({too_long ? std::string() : line, cyc, rt, too_long, len});
                pending = st->lines.size();
            }
            st->note->notify();
            if (pending > MAX_PENDING) {
                flood("未被取走的输出行超过 " + std::to_string(MAX_PENDING) + " 行");
                stop_now = true;
                break;
            }
        }
        if (stop_now) break;
        if (buf.size() > MAX_PARTIAL) {
            buf.clear();
            overflow = true;
        }
    }
    {
        std::lock_guard<std::mutex> lk(st->mu);
        st->eof = true;
    }
    st->note->notify();
    CloseHandle(st->pipe);
    if (st->job) CloseHandle(st->job);
    return 0;
}

struct ErrState {
    std::atomic<bool> stop{false};
    HANDLE pipe = nullptr;
    HANDLE file = nullptr;
};

DWORD WINAPI err_reader(LPVOID arg) {
    std::shared_ptr<ErrState> st = *static_cast<std::shared_ptr<ErrState>*>(arg);
    delete static_cast<std::shared_ptr<ErrState>*>(arg);
    char chunk[4096];
    size_t saved = 0;
    bool noted = false;
    while (!st->stop) {
        DWORD n = 0;
        if (!ReadFile(st->pipe, chunk, sizeof chunk, &n, nullptr) || n == 0) break;
        if (saved < STDERR_CAP) {
            const DWORD k = DWORD(std::min<size_t>(n, STDERR_CAP - saved));
            DWORD w = 0;
            WriteFile(st->file, chunk, k, &w, nullptr);
            saved += k;
        }
        if (saved >= STDERR_CAP && !noted) {
            static const char msg[] = "\n[arena：标准错误超过 1 MB，之后的内容丢弃]\n";
            DWORD w = 0;
            WriteFile(st->file, msg, DWORD(sizeof msg - 1), &w, nullptr);
            noted = true;
        }
    }
    CloseHandle(st->pipe);
    CloseHandle(st->file);
    return 0;
}

bool join_reader(HANDLE th) {
    if (!th) return true;
    const double t0 = now_ms();
    while (WaitForSingleObject(th, 20) != WAIT_OBJECT_0) {
        CancelSynchronousIo(th);
        if (now_ms() - t0 > THREAD_JOIN_MS) return false;
    }
    return true;
}

// -------------------------------------------------------------------- 沙箱（AppContainer）

struct AppContainerApi {
    HMODULE userenv = nullptr, advapi = nullptr;
    decltype(&::CreateAppContainerProfile) CreateAppContainerProfile = nullptr;
    decltype(&::DeleteAppContainerProfile) DeleteAppContainerProfile = nullptr;
    decltype(&::GetNamedSecurityInfoW) GetNamedSecurityInfoW = nullptr;
    decltype(&::SetNamedSecurityInfoW) SetNamedSecurityInfoW = nullptr;
    decltype(&::SetEntriesInAclW) SetEntriesInAclW = nullptr;
    decltype(&::FreeSid) FreeSid = nullptr;
};

AppContainerApi app;

std::string sandbox_error(const std::string& stage, DWORD code, const char* type = "Win32") {
    char hex[16];
    std::snprintf(hex, sizeof hex, "0x%08lX", static_cast<unsigned long>(code));
    return stage + " [" + type + " " + win_err(code) + " / " + hex +
           "]；请检查 Windows AppContainer 权限、用户配置与沙箱目录，然后向主办方报障。";
}

template <typename Proc>
void bind_sandbox_api(HMODULE dll, const char* name, Proc& proc) {
    const auto address = GetProcAddress(dll, name);
    if (!address) fatal(sandbox_error(std::string("GetProcAddress ") + name, GetLastError()));
    static_assert(sizeof(proc) == sizeof(address));
    std::memcpy(&proc, &address, sizeof(proc));
}

void load_sandbox_api() {
    app.userenv = LoadLibraryExW(L"userenv.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!app.userenv) fatal(sandbox_error("LoadLibraryExW userenv.dll", GetLastError()));
    app.advapi = LoadLibraryExW(L"advapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!app.advapi) fatal(sandbox_error("LoadLibraryExW advapi32.dll", GetLastError()));
    bind_sandbox_api(app.userenv, "CreateAppContainerProfile", app.CreateAppContainerProfile);
    bind_sandbox_api(app.userenv, "DeleteAppContainerProfile", app.DeleteAppContainerProfile);
    bind_sandbox_api(app.advapi, "GetNamedSecurityInfoW", app.GetNamedSecurityInfoW);
    bind_sandbox_api(app.advapi, "SetNamedSecurityInfoW", app.SetNamedSecurityInfoW);
    bind_sandbox_api(app.advapi, "SetEntriesInAclW", app.SetEntriesInAclW);
    bind_sandbox_api(app.advapi, "FreeSid", app.FreeSid);
}

constexpr unsigned MAX_BOX_SLOTS = 4096;
const std::wstring BOX_PREFIX = L"hexarena3v3.";

std::string sha256(const std::string& msg) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
        0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
        0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
        0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
        0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::string m = msg;
    const uint64_t bits = uint64_t(msg.size()) * 8;
    m += char(0x80);
    while (m.size() % 64 != 56) m += char(0);
    for (int i = 7; i >= 0; --i) m += char((bits >> (i * 8)) & 0xff);
    auto rotr = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = uint32_t((unsigned char)m[off + 4 * i]) << 24 | uint32_t((unsigned char)m[off + 4 * i + 1]) << 16 |
                   uint32_t((unsigned char)m[off + 4 * i + 2]) << 8 | uint32_t((unsigned char)m[off + 4 * i + 3]);
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
    }
    std::string out;
    for (uint32_t x : h)
        for (int i = 28; i >= 0; i -= 4) out += "0123456789abcdef"[(x >> i) & 15];
    return out;
}

std::wstring box_tag() {
    std::string bytes;
    for (wchar_t c : g_box_root) {
        const unsigned v = unsigned(std::towlower(c));
        bytes += char(v & 0xff);
        bytes += char((v >> 8) & 0xff);
    }
    const std::string h = sha256(bytes).substr(0, 32);
    return std::wstring(h.begin(), h.end());
}

std::wstring slot_lock(const std::wstring& tag, unsigned k) {
    return L"Global\\hexarena3v3." + tag + L".slot." + std::to_wstring(k);
}

HANDLE take_box_slot(const std::wstring& lock) {
    HANDLE h = CreateMutexW(nullptr, FALSE, lock.c_str());
    if (h && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        SetLastError(ERROR_ALREADY_EXISTS);
        return nullptr;
    }
    return h;
}

bool remove_box(const std::wstring& name) {
    const std::wstring dir = g_box_root + name;
    DeleteFileW((dir + L"\\bot.exe").c_str());
    RemoveDirectoryW(dir.c_str());
    if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    app.DeleteAppContainerProfile(name.c_str());
    return true;
}

void cleanup_stale_boxes() {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_box_root + BOX_PREFIX + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        const wchar_t* rest = name.c_str() + BOX_PREFIX.size();
        size_t taglen = 0;
        while (std::iswxdigit(rest[taglen])) ++taglen;
        const bool tagged = (taglen == 32 || taglen == 8) && rest[taglen] == L'.' && rest[taglen + 1] == L's';
        if (tagged) {
            if (HANDLE slot = take_box_slot(slot_lock(std::wstring(rest, taglen), unsigned(_wtoi(rest + taglen + 2))))) {
                remove_box(name);
                CloseHandle(slot);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

struct Box {
    std::wstring name, dir, exe;
    PSID sid = nullptr;
    HANDLE slot = nullptr;
    bool profile = false;

    std::string create(const std::wstring& src_exe, bool& src_missing) {
        src_missing = false;
        const std::wstring tag = box_tag();
        DWORD slot_error = ERROR_ALREADY_EXISTS;
        for (unsigned k = 0; !slot; ++k) {
            if (k >= MAX_BOX_SLOTS) return sandbox_error("CreateMutexW / 沙箱名额", slot_error);
            slot = take_box_slot(slot_lock(tag, k));
            if (!slot) {
                slot_error = GetLastError();
                if (slot_error != ERROR_ALREADY_EXISTS) return sandbox_error("CreateMutexW 沙箱名额", slot_error);
                continue;
            }
            name = BOX_PREFIX + tag + L".s" + std::to_wstring(k);
            if (!remove_box(name)) {
                slot_error = GetLastError();
                CloseHandle(slot);
                slot = nullptr;
            }
        }
        HRESULT hr = app.CreateAppContainerProfile(name.c_str(), name.c_str(), L"hexarena3v3 player sandbox", nullptr, 0, &sid);
        if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            app.DeleteAppContainerProfile(name.c_str());
            hr = app.CreateAppContainerProfile(name.c_str(), name.c_str(), L"hexarena3v3 player sandbox", nullptr, 0, &sid);
        }
        if (FAILED(hr)) return sandbox_error("CreateAppContainerProfile", static_cast<DWORD>(hr), "HRESULT");
        profile = true;
        {
            wchar_t la[MAX_PATH];
            const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH);
            if (n == 0 || n >= MAX_PATH) return sandbox_error("GetEnvironmentVariableW LOCALAPPDATA", n ? ERROR_INSUFFICIENT_BUFFER : GetLastError());
            const std::wstring pk0 = std::wstring(la) + L"\\Packages\\" + name;
            for (const std::wstring& pk_c : {pk0, pk0 + L"\\AC"}) {
                std::wstring pk = pk_c;
                EXPLICIT_ACCESSW deny{};
                deny.grfAccessPermissions = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                                            FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER;
                deny.grfAccessMode = pk_c == pk0 ? DENY_ACCESS : REVOKE_ACCESS;
                deny.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
                deny.Trustee.TrusteeForm = TRUSTEE_IS_SID;
                deny.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
                deny.Trustee.ptstrName = (LPWSTR)sid;
                PACL oacl = nullptr, nacl = nullptr;
                PSECURITY_DESCRIPTOR psd = nullptr;
                std::string stage = "GetNamedSecurityInfoW";
                DWORD e = app.GetNamedSecurityInfoW(pk.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oacl,
                                                nullptr, &psd);
                if (e == ERROR_SUCCESS) {
                    stage = "SetEntriesInAclW";
                    e = app.SetEntriesInAclW(1, &deny, oacl, &nacl);
                }
                if (e == ERROR_SUCCESS) {
                    stage = "SetNamedSecurityInfoW";
                    e = app.SetNamedSecurityInfoW(&pk[0], SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nacl, nullptr);
                }
                if (nacl) LocalFree(nacl);
                if (psd) LocalFree(psd);
                if (e != ERROR_SUCCESS) return sandbox_error(stage + " 沙箱存储目录", e);
            }
        }
        dir = g_box_root + name;
        if (!CreateDirectoryW(dir.c_str(), nullptr)) return sandbox_error("CreateDirectoryW 沙箱目录", GetLastError());
        EXPLICIT_ACCESSW ea{};
        ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        ea.grfAccessMode = GRANT_ACCESS;
        ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea.Trustee.ptstrName = (LPWSTR)sid;
        PACL old_acl = nullptr, new_acl = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        std::string stage = "GetNamedSecurityInfoW";
        DWORD e = app.GetNamedSecurityInfoW(dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_acl,
                                        nullptr, &sd);
        if (e == ERROR_SUCCESS) {
            stage = "SetEntriesInAclW";
            e = app.SetEntriesInAclW(1, &ea, old_acl, &new_acl);
        }
        if (e == ERROR_SUCCESS) {
            stage = "SetNamedSecurityInfoW";
            e = app.SetNamedSecurityInfoW(&dir[0], SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, new_acl, nullptr);
        }
        if (new_acl) LocalFree(new_acl);
        if (sd) LocalFree(sd);
        if (e != ERROR_SUCCESS) return sandbox_error(stage + " 沙箱工作目录", e);
        exe = dir + L"\\bot.exe";
        if (!CopyFileW(src_exe.c_str(), exe.c_str(), TRUE)) {
            const DWORD ce = GetLastError();
            src_missing = ce == ERROR_FILE_NOT_FOUND || ce == ERROR_PATH_NOT_FOUND || ce == ERROR_ACCESS_DENIED ||
                          ce == ERROR_INVALID_NAME;
            return sandbox_error("CopyFileW 复制沙箱程序", ce);
        }
        return "";
    }
    void destroy() {
        if (!exe.empty())
            for (int i = 0; i < 50 && !DeleteFileW(exe.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND; ++i) Sleep(20);
        if (!dir.empty()) RemoveDirectoryW(dir.c_str());
        if (profile) app.DeleteAppContainerProfile(name.c_str());
        if (sid) app.FreeSid(sid);
        if (slot) CloseHandle(slot);
        sid = nullptr;
        slot = nullptr;
        profile = false;
        exe.clear();
        dir.clear();
    }
};

std::vector<wchar_t> minimal_env() {
    std::vector<std::wstring> kv;
    for (const wchar_t* k : {L"SystemRoot", L"windir", L"SystemDrive", L"NUMBER_OF_PROCESSORS", L"PROCESSOR_ARCHITECTURE",
                             L"USERPROFILE", L"LOCALAPPDATA", L"APPDATA", L"TEMP", L"TMP"}) {
        wchar_t v[1024];
        const DWORD n = GetEnvironmentVariableW(k, v, 1024);
        if (n > 0 && n < 1024) kv.push_back(std::wstring(k) + L"=" + v);
    }
    wchar_t sr[512];
    const DWORD n = GetEnvironmentVariableW(L"SystemRoot", sr, 512);
    const std::wstring root = n > 0 && n < 512 ? sr : L"C:\\Windows";
    kv.push_back(L"PATH=" + root + L"\\system32;" + root);
    std::sort(kv.begin(), kv.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::vector<wchar_t> blk;
    for (auto& s : kv) {
        blk.insert(blk.end(), s.begin(), s.end());
        blk.push_back(L'\0');
    }
    blk.push_back(L'\0');
    return blk;
}

// -------------------------------------------------------------------- 选手进程控制

enum Status { ST_OK, ST_START_FAIL, ST_CRASH, ST_LOST, ST_TIMEOUT_LIMIT, ST_OUTPUT_LIMIT };
const char* STATUS_NAME[] = {"ok", "start_fail", "crash", "lost", "timeout_limit", "output_limit"};

struct Fault {
    i64 t;
    std::string kind, detail;
};

struct Player {
    bool has_turret = false, is_turret = false;
    std::wstring path;
    std::wstring cmdline;
    int slot = 0;
    int game = 0;
    HANDLE proc = nullptr, job = nullptr, in_w = nullptr, rd_thread = nullptr, er_thread = nullptr;
    std::shared_ptr<OutState> out;
    std::shared_ptr<ErrState> err;
    std::shared_ptr<CpuTracker> cpu;
    std::shared_ptr<Notifier> note;
    Box box;
    bool sandboxed = false;
    bool dead = false;
    bool finished = false;
    Status status = ST_OK;
    i64 dead_step = -1;
    double mark = 0;
    double asked_at = 0;
    bool waiting = false;

    double first_ms = 0, sum_ms = 0, max_ms = 0, total_cpu_ms = 0, job_cpu_ms = -1;
    int counted = 0, timeouts = 0, invalid = 0;
    unsigned long exit_code = 0;
    std::vector<Fault> faults;

    ~Player() { finish(); }

    void start_failed(const std::string& why) {
        dead = true;
        status = ST_START_FAIL;
        dead_step = 0;
        faults.push_back({0, "start_fail", why});
    }

    bool start(const std::string& header, const std::shared_ptr<Notifier>& nt) {
        note = nt;
        const bool test_cmd = !cmdline.empty();
        sandboxed = g_lim.sandbox && !test_cmd;
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) fatal("建 Job Object 失败");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        const int procs = test_cmd ? 0 : g_lim.max_procs;
        if (procs > 0) {
            info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
            info.BasicLimitInformation.ActiveProcessLimit = DWORD(procs);
        }
        if (g_lim.mem_mb > 0) {
            info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY;
            info.JobMemoryLimit = SIZE_T(g_lim.mem_mb) << 20;
        }
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info))
            fatal("设置 Job Object 失败");
        JOBOBJECT_BASIC_UI_RESTRICTIONS ui{};
        ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                                 JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_GLOBALATOMS |
                                 JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD |
                                 JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_WRITECLIPBOARD;
        if (!SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof ui))
            fatal("设置 Job 界面限制失败");
        cpu = std::make_shared<CpuTracker>();
        if (!DuplicateHandle(GetCurrentProcess(), job, GetCurrentProcess(), &cpu->job, 0, FALSE, DUPLICATE_SAME_ACCESS))
            fatal("复制 Job 句柄失败");

        std::wstring exe = path;
        if (sandboxed) {
            bool missing = false;
            const std::string e = box.create(path, missing);
            if (!e.empty()) {
                if (missing || is_turret) {
                    box.destroy();
                    start_failed(e);
                    return false;
                }
                fatal("沙箱：" + e);
            }
            exe = box.exe;
        }

        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE in_r = nullptr, out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr, err_file = nullptr;
        if (!CreatePipe(&in_r, &in_w, &sa, 1 << 20) || !CreatePipe(&out_r, &out_w, &sa, 1 << 20)) fatal("建管道失败");
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        DWORD mode = PIPE_NOWAIT;
        SetNamedPipeHandleState(in_w, &mode, nullptr, nullptr);
        if (!g_stderr_dir.empty()) {
            const std::wstring p = g_stderr_dir + L"\\g" + std::to_wstring(game) + L"_p" + std::to_wstring(slot) + L".txt";
            err_file = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (err_file == INVALID_HANDLE_VALUE) fatal("写不了标准错误文件：" + narrow(p));
            if (!CreatePipe(&err_r, &err_w, &sa, 1 << 16)) fatal("建管道失败");
            SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
        } else {
            err_w = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        }
        HANDLE inherit[3] = {in_r, out_w, err_w};
        SECURITY_CAPABILITIES caps{};
        caps.AppContainerSid = box.sid;
        HANDLE job_list[1] = {job};
        SIZE_T sz = 0;
        InitializeProcThreadAttributeList(nullptr, 3, 0, &sz);
        std::vector<char> attr_buf(sz);
        auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
        if (!InitializeProcThreadAttributeList(attrs, 3, 0, &sz) ||
            !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr, nullptr) ||
            !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, job_list, sizeof job_list, nullptr, nullptr))
            fatal("设置子进程属性失败");
        if (sandboxed &&
            !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof caps, nullptr, nullptr))
            fatal(sandbox_error("UpdateProcThreadAttribute SECURITY_CAPABILITIES", GetLastError()));
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof si;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = in_r;
        si.StartupInfo.hStdOutput = out_w;
        si.StartupInfo.hStdError = err_w;
        si.lpAttributeList = attrs;
        PROCESS_INFORMATION pi{};
        std::wstring cmd = test_cmd ? cmdline : L"\"" + exe + L"\"";
        std::wstring dir = sandboxed ? box.dir : path;
        if (!sandboxed) {
            const size_t cut = dir.find_last_of(L"\\/");
            dir = cut == std::wstring::npos || test_cmd ? L"." : dir.substr(0, cut);
        }
        std::vector<wchar_t> env;
        if (sandboxed) env = minimal_env();
        const BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE,
                                       EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED |
                                           CREATE_UNICODE_ENVIRONMENT,
                                       sandboxed ? env.data() : nullptr, dir.c_str(), &si.StartupInfo, &pi);
        const DWORD ce = GetLastError();
        DeleteProcThreadAttributeList(attrs);
        CloseHandle(in_r);
        CloseHandle(out_w);
        if (err_w && err_w != INVALID_HANDLE_VALUE) CloseHandle(err_w);
        if (!ok) {
            CloseHandle(in_w);
            in_w = nullptr;
            CloseHandle(out_r);
            if (err_r) CloseHandle(err_r);
            if (err_file && err_file != INVALID_HANDLE_VALUE) CloseHandle(err_file);
            start_failed(sandboxed ? sandbox_error("CreateProcessW 沙箱选手程序", ce) : "CreateProcessW 错误 " + win_err(ce));
            return false;
        }
        proc = pi.hProcess;
        cpu->add(pi.dwProcessId, proc);
        out = std::make_shared<OutState>();
        out->pipe = out_r;
        out->note = note;
        out->cpu = cpu;
        DuplicateHandle(GetCurrentProcess(), job, GetCurrentProcess(), &out->job, 0, FALSE, DUPLICATE_SAME_ACCESS);
        rd_thread = CreateThread(nullptr, 0, out_reader, new std::shared_ptr<OutState>(out), 0, nullptr);
        if (!rd_thread) fatal("建读线程失败");
        if (err_r) {
            err = std::make_shared<ErrState>();
            err->pipe = err_r;
            err->file = err_file;
            er_thread = CreateThread(nullptr, 0, err_reader, new std::shared_ptr<ErrState>(err), 0, nullptr);
            if (!er_thread) fatal("建读线程失败");
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        mark = 0;
        waiting = !dead;
        asked_at = now_ms();
        send(header);
        return true;
    }

    bool send(const std::string& text) {
        if (!in_w) return true;
        DWORD w = 0;
        if (!WriteFile(in_w, text.data(), DWORD(text.size()), &w, nullptr)) return true;
        return w == text.size();
    }

    void kill_tree() {
        if (job) TerminateJobObject(job, 1);
    }

    void kill_now(Status st, i64 t, const std::string& kind, const std::string& detail) {
        dead = true;
        status = st;
        dead_step = t;
        waiting = false;
        faults.push_back({t, kind, detail});
        kill_tree();
    }

    bool flooded(std::string& why) {
        if (!out) return false;
        std::lock_guard<std::mutex> lk(out->mu);
        why = out->flood_why;
        return out->flood;
    }

    void ask(const std::string& obs, i64 t) {
        std::string why;
        if (!dead && flooded(why)) kill_now(ST_OUTPUT_LIMIT, t, "output_limit", why);
        waiting = !dead;
        asked_at = now_ms();
        if (waiting && !send(obs))
            kill_now(ST_LOST, t, "lost", "输入管道已满");
    }

    // 收集开局配装响应（不计作一步超时，预算为 first_ms / first_wall_ms）
    int poll_loadout(hexarena::Loadout& lo) {
        if (!waiting) { lo = hexarena::Loadout{}; lo.ok = false; return 1; }
        const double limit = g_lim.first_ms;
        const double deadline = asked_at + g_lim.first_wall_ms;
        std::unique_lock<std::mutex> lk(out->mu);
        if (out->flood) {
            const std::string why = out->flood_why;
            lk.unlock();
            kill_now(ST_OUTPUT_LIMIT, -1, "output_limit", why);
            lo.ok = false;
            return 1;
        }
        if (!out->lines.empty()) {
            const Line ln = out->lines.front();
            out->lines.pop_front();
            lk.unlock();
            waiting = false;
            if (ln.recv_ms > deadline) {
                kill_now(ST_LOST, -1, "lost", "配装阶段超时失联");
                lo.ok = false;
                return 1;
            }
            const double ms = (ln.cycles - mark) / g_per_ms;
            mark = ln.cycles;
            first_ms = ms;
            if (ms > limit) {
                ++timeouts;
                faults.push_back({-1, "timeout", num2(ms) + " ms (loadout)"});
            }
            if (ln.too_long) {
                ++invalid;
                lo.ok = false;
                faults.push_back({-1, "invalid", "配装行太长"});
                return 1;
            }
            constexpr char cap[] = " TURRET_AI";
            const size_t n = sizeof(cap)-1;
            const auto end = ln.text.find_last_not_of(" \t\r")+1;
            has_turret = g_mode == hexarena_proto::Mode::Payload && (slot==3 || slot==4) &&
                end>n && ln.text.compare(end-n,n,cap)==0;
            lo = hexarena::parse_loadout(has_turret ? ln.text.substr(0,end-n) : ln.text);
            has_turret = has_turret && lo.ok;
            if (!lo.ok) {
                ++invalid;
                faults.push_back({-1, "invalid", "配装非法: " + safe_raw(ln.text, 60)});
            }
            return 1;
        }
        const bool eof = out->eof;
        lk.unlock();
        if (eof) {
            kill_now(ST_CRASH, -1, "crash", "配装阶段关闭输出/退出");
            lo.ok = false;
            return 1;
        }
        if (now_ms() > deadline) {
            kill_now(ST_LOST, -1, "lost", "配装阶段墙上时钟超时");
            lo.ok = false;
            return 1;
        }
        return 0;
    }

    int poll_draft_msg(i64& msg_out) {
        if (!waiting) { msg_out = 0; return 1; }
        const double limit = g_lim.first_ms;
        const double deadline = asked_at + g_lim.first_wall_ms;
        std::unique_lock<std::mutex> lk(out->mu);
        if (out->flood) {
            const std::string why = out->flood_why;
            lk.unlock();
            kill_now(ST_OUTPUT_LIMIT, -1, "output_limit", why);
            msg_out = 0;
            return 1;
        }
        if (!out->lines.empty()) {
            const Line ln = out->lines.front();
            out->lines.pop_front();
            lk.unlock();
            waiting = false;
            if (ln.recv_ms > deadline) {
                kill_now(ST_LOST, -1, "lost", "换人沟通阶段超时失联");
                msg_out = 0;
                return 1;
            }
            const double ms = (ln.cycles - mark) / g_per_ms;
            mark = ln.cycles;
            first_ms += ms;
            if (ms > limit) {
                ++timeouts;
                faults.push_back({-1, "timeout", num2(ms) + " ms (draft_msg)"});
            }
            if (ln.too_long) {
                ++invalid;
                msg_out = 0;
                faults.push_back({-1, "invalid", "换人消息行太长"});
                return 1;
            }
            if (!hexarena::parse_draft_msg(ln.text, msg_out)) {
                ++invalid;
                msg_out = 0;
                faults.push_back({-1, "invalid", "换人消息非法: " + safe_raw(ln.text, 60)});
            }
            return 1;
        }
        const bool eof = out->eof;
        lk.unlock();
        if (eof) {
            kill_now(ST_CRASH, -1, "crash", "换人沟通阶段关闭输出/退出");
            msg_out = 0;
            return 1;
        }
        if (now_ms() > deadline) {
            kill_now(ST_LOST, -1, "lost", "换人沟通阶段墙上时钟超时");
            msg_out = 0;
            return 1;
        }
        return 0;
    }

    int poll_swap_loadout(hexarena::Loadout& lo) {
        if (!waiting) { lo = hexarena::Loadout{}; lo.ok = false; return 1; }
        const double limit = g_lim.first_ms;
        const double deadline = asked_at + g_lim.first_wall_ms;
        std::unique_lock<std::mutex> lk(out->mu);
        if (out->flood) {
            const std::string why = out->flood_why;
            lk.unlock();
            kill_now(ST_OUTPUT_LIMIT, -1, "output_limit", why);
            lo.ok = false;
            return 1;
        }
        if (!out->lines.empty()) {
            const Line ln = out->lines.front();
            out->lines.pop_front();
            lk.unlock();
            waiting = false;
            if (ln.recv_ms > deadline) {
                kill_now(ST_LOST, -1, "lost", "换人阶段超时失联");
                lo.ok = false;
                return 1;
            }
            const double ms = (ln.cycles - mark) / g_per_ms;
            mark = ln.cycles;
            first_ms += ms;
            if (ms > limit) {
                ++timeouts;
                faults.push_back({-1, "timeout", num2(ms) + " ms (swap)"});
            }
            if (ln.too_long) {
                ++invalid;
                lo.ok = false;
                faults.push_back({-1, "invalid", "换人配装行太长"});
                return 1;
            }
            lo = hexarena::parse_loadout(ln.text);
            if (!lo.ok) {
                ++invalid;
                faults.push_back({-1, "invalid", "换人配装非法: " + safe_raw(ln.text, 60)});
            }
            return 1;
        }
        const bool eof = out->eof;
        lk.unlock();
        if (eof) {
            kill_now(ST_CRASH, -1, "crash", "换人阶段关闭输出/退出");
            lo.ok = false;
            return 1;
        }
        if (now_ms() > deadline) {
            kill_now(ST_LOST, -1, "lost", "换人阶段墙上时钟超时");
            lo.ok = false;
            return 1;
        }
        return 0;
    }

    int poll(i64 t, hexarena::Action& act) {
        if (!waiting) { act.ok = false; return 1; }
        const double limit = t == 0 ? g_lim.first_ms : g_lim.step_ms;
        const double deadline = asked_at + (t == 0 ? g_lim.first_wall_ms : g_lim.wall_ms);
        std::unique_lock<std::mutex> lk(out->mu);
        if (out->flood) {
            const std::string why = out->flood_why;
            lk.unlock();
            kill_now(ST_OUTPUT_LIMIT, t, "output_limit", why);
            act.ok = false;
            return 1;
        }
        if (!out->lines.empty()) {
            const Line ln = out->lines.front();
            out->lines.pop_front();
            lk.unlock();
            judge(t, ln, limit, deadline, act);
            return 1;
        }
        const bool eof = out->eof;
        lk.unlock();
        if (eof) {
            DWORD code = 0;
            const bool exited = proc && WaitForSingleObject(proc, 100) == WAIT_OBJECT_0;
            if (exited && GetExitCodeProcess(proc, &code)) exit_code = code;
            char b[160];
            if (exited) std::snprintf(b, sizeof b, "退出码 %lu (0x%08lX)", exit_code, exit_code);
            else std::snprintf(b, sizeof b, "关闭了标准输出");
            kill_now(ST_CRASH, t, "crash", b);
            act.ok = false;
            return 1;
        }
        const double now = now_ms();
        if (now > deadline) {
            const double ms = (cpu->cycles() - mark) / g_per_ms;
            kill_now(ST_LOST, t, "lost",
                     "墙上时钟 " + num2(now - asked_at) + " ms 没有回复（CPU " + num2(ms) + " ms）");
            act.ok = false;
            return 1;
        }
        return 0;
    }

    void judge(i64 t, const Line& ln, double limit, double deadline, hexarena::Action& act) {
        waiting = false;
        if (ln.recv_ms > deadline) {
            const double ms = (ln.cycles - mark) / g_per_ms;
            kill_now(ST_LOST, t, "lost",
                     "回复在截止之后才到（墙上时钟 " + num2(ln.recv_ms - asked_at) + " ms，CPU " + num2(ms) + " ms）");
            act.ok = false;
            return;
        }
        const double ms = (ln.cycles - mark) / g_per_ms;
        mark = ln.cycles;
        if (t == 0) first_ms += ms;
        else {
            sum_ms += ms;
            if (ms > max_ms) max_ms = ms;
            ++counted;
        }
        if (ms > limit) {
            ++timeouts;
            act.ok = false;
            std::string d = num2(ms) + " ms";
            if (!ln.too_long) d += "；原始回复 \"" + safe_raw(ln.text) + "\"";
            faults.push_back({t, "timeout", d});
            if (g_lim.max_timeouts > 0 && timeouts >= g_lim.max_timeouts)
                kill_now(ST_TIMEOUT_LIMIT, t + 1, "timeout_limit", "累计超时 " + std::to_string(timeouts) + " 次");
            return;
        }
        if (ln.too_long) {
            act.ok = false;
            ++invalid;
            faults.push_back({t, "invalid", "一行太长"});
            return;
        }
        if (is_turret) {
            std::istringstream in(ln.text);
            char extra;
            act.ok = (in >> act.arg0) && !(in >> extra) && act.arg0 >= -1 && act.arg0 < 360000;
        } else act = hexarena::parse_action(ln.text);
        if (!act.ok) {
            ++invalid;
            faults.push_back({t, "invalid", safe_raw(ln.text, 60)});
        }
    }

    void finish() {
        if (finished) return;
        finished = true;
        if (in_w) { CloseHandle(in_w); in_w = nullptr; }
        if (proc && !dead) WaitForSingleObject(proc, 500);
        if (cpu && proc) total_cpu_ms = cpu->cycles() / g_per_ms;
        kill_tree();
        if (proc) WaitForSingleObject(proc, 1000);
        if (cpu) job_cpu_ms = cpu->job_ms();
        if (out) out->stop = true;
        if (err) err->stop = true;
        if (rd_thread) { join_reader(rd_thread); CloseHandle(rd_thread); rd_thread = nullptr; }
        if (er_thread) { join_reader(er_thread); CloseHandle(er_thread); er_thread = nullptr; }
        if (proc) CloseHandle(proc), proc = nullptr;
        if (job) CloseHandle(job), job = nullptr;
        box.destroy();
    }
};

#include "turret_runner.inc"

// -------------------------------------------------------------------- 一局

struct Job {
    int id = 0;
    int series_id = 0, n_games = 0;
    bool swap_sides = false, sides_swapped = false;
    int crown_rot = 0;
    bool payload_two_half = false;
    unsigned long long seed = 1;
    std::wstring path[6];
    std::wstring cmdline[6];
    std::string name[6];
    std::wstring replay;
    hexarena::SeriesHistory hist;
};

std::string loadout_json(const hexarena::Loadout& lo) {
    if (!lo.ok) return "null";
    return "[" + std::to_string(lo.body) + "," + std::to_string(lo.main_w) + "," + std::to_string(lo.sub_w) + "," +
           std::to_string(lo.move_s) + "," + std::to_string(lo.def_s) + "," + std::to_string(lo.ult_s) + "]";
}

std::string loadouts_json(const std::array<hexarena::Loadout, 6>& los) {
    std::string out = "[";
    for (size_t p = 0; p < los.size(); ++p) {
        if (p != 0) out += ',';
        out += loadout_json(los[p]);
    }
    return out + "]";
}

std::string candidate_slots_csv(const hexarena::DraftResult& draft, int team) {
    std::string out;
    for (int i = 0; i < draft.candidate_count[team]; ++i) {
        if (i != 0) out += ',';
        out += std::to_string(draft.candidates[team][i]);
    }
    return out;
}

std::string candidate_loadouts_json(const hexarena::DraftResult& draft, int team,
                                    const std::array<hexarena::Loadout, 6>& req) {
    std::string out = "{";
    for (int i = 0; i < draft.candidate_count[team]; ++i) {
        const int slot = draft.candidates[team][i];
        if (i != 0) out += ',';
        out += json_str(std::to_string(slot)) + ":" + loadout_json(req[slot]);
    }
    return out + "}";
}

template <size_t N>
std::string score_json(const i64 (&score)[N], int count = 2) {
    std::string out = "[";
    for (int i = 0; i < count && size_t(i) < N; ++i) {
        if (i) out += ',';
        out += std::to_string(score[i]);
    }
    return out + "]";
}

std::string team_stats_json(const hexarena::Game& g) {
    const int n_teams = g.cfg.crown ? 3 : 2;
    std::string out = "[";
    for (int team = 0; team < n_teams; ++team) {
        if (team != 0) out += ',';
        out += "{\"kill_score\":" + std::to_string(g.kill_score[team]) +
               ",\"zone_score\":" + std::to_string(g.zone_score[team]) +
               ",\"hp_items\":" + std::to_string(g.hp_item_picks[team]) +
               ",\"sp_items\":" + std::to_string(g.sp_item_picks[team]) + "}";
    }
    return out + "]";
}

struct MultiDraft {
    int swapped_slot[3] = {-1, -1, -1};
    int candidate_count[3] = {0, 0, 0};
    int candidates[3][3] = {{-1,-1,-1},{-1,-1,-1},{-1,-1,-1}};
    std::string adjudication[3] = {"none", "none", "none"};
    std::array<hexarena::Loadout, 6> final_los{};
};

std::string series_round_json(const Job& job, const hexarena::Game& g, const MultiDraft& mdr,
                              const std::array<hexarena::Loadout, 6>& init, const std::array<hexarena::Loadout, 6>& req,
                              const std::string& team_stats) {
    const int n_teams = g.cfg.crown ? 3 : 2;
    const size_t sep = job.replay.find_last_of(L"\\/");
    const std::wstring replay_file = sep == std::wstring::npos ? job.replay : job.replay.substr(sep + 1);
    std::string out = "{\"game_id\":" + std::to_string(job.id) + ",\"round_idx\":" + std::to_string(job.hist.round_idx) +
                      ",\"seed\":" + std::to_string(job.seed) + ",\"replay_file\":" + json_str(narrow(replay_file)) +
                      ",\"sides_swapped\":" + (job.sides_swapped ? "true" : "false") +
                      ",\"crown_rot\":" + std::to_string(job.crown_rot) +
                      ",\"prev_score\":" + score_json(job.hist.prev_score, n_teams) + ",\"score\":" + score_json(g.score, n_teams) +
                      ",\"team_stats\":" + team_stats + ",\"init_loadouts\":" + loadouts_json(init) +
                      ",\"req_loadouts\":" + loadouts_json(req) + ",\"final_loadouts\":" + loadouts_json(mdr.final_los) +
                      ",\"draft\":[";
    for (int team = 0; team < n_teams; ++team) {
        if (team != 0) out += ',';
        std::string cands;
        for (int k = 0; k < mdr.candidate_count[team]; ++k) {
            if (k) cands += ',';
            cands += std::to_string(mdr.candidates[team][k]);
        }
        out += "{\"swapped_slot\":" + std::to_string(mdr.swapped_slot[team]) +
               ",\"candidates\":[" + cands +
               "],\"adjudication\":" + json_str(mdr.adjudication[team]) + "}";
    }
    return out + "]}";
}

void write_series_manifest(const Job& first, const i64 (&score)[3], const std::vector<std::string>& rounds, int n_teams = 2) {
    // Round arrays follow current A/B(/C) sides. The top-level score and teams follow the initial order.
    const int per_team = n_teams == 3 ? 2 : 3;
    const char* tnames[3] = {"A", "B", "C"};
    std::string out = "{\"series_id\":" + std::to_string(first.series_id) + ",\"n_games\":" + std::to_string(first.n_games) +
                      ",\"swap_sides\":" + (first.swap_sides ? "true" : "false") + ",\"score\":" + score_json(score, n_teams) +
                      ",\"teams\":[";
    for (int team = 0; team < n_teams; ++team) {
        if (team != 0) out += ',';
        out += std::string("{\"name\":\"") + tnames[team] + "\",\"members\":[";
        for (int s = 0; s < per_team; ++s) {
            if (s != 0) out += ',';
            out += json_str(first.name[team * per_team + s]);
        }
        out += "]}";
    }
    out += "],\"rounds\":[";
    for (size_t i = 0; i < rounds.size(); ++i) {
        if (i != 0) out += ',';
        out += rounds[i];
    }
    out += "]}\n";
    const std::wstring path = g_replay_dir + L"\\series_" + std::to_wstring(first.series_id) + L".json";
    const std::string err = write_file_atomic(path, out);
    if (!err.empty()) fatal("写不了系列赛清单 " + narrow(path) + "：" + err);
}

constexpr const char* damage_names[] = {"energy", "sniper", "blade", "trap", "ult_laser", "ult_death", "other"};
constexpr const char* hit_names[] = {"proj_hits", "proj_deflected", "proj_wall_hits", "proj_out_of_range", "skill_whiffs", "windup_evaded"};
constexpr const char* adv_names[] = {"grievous_heal_blocked", "slow_weighted_t", "potential_dmg_evaded", "zone_hold_t",
                                     "zone_suppress_dmg", "zone_suppress_kills", "hp_item_picks", "sp_item_picks",
                                     "item_value_gained", "death_intercept_saved", "ally_shield_absorbed",
                                     "bless_dmg_saved", "bless_lethal_saves"};

std::array<i64, 6> hit_stats(const hexarena::Unit& u) {
    return {u.proj_hits, u.proj_deflected, u.proj_wall_hits, u.proj_out_of_range, u.skill_whiffs, u.windup_evaded};
}

std::array<i64, 13> adv_stats(const hexarena::Unit& u) {
    return {u.grievous_heal_blocked, u.slow_weighted_t, u.potential_dmg_evaded, u.zone_hold_t, u.zone_suppress_dmg,
            u.zone_suppress_kills, u.hp_item_picks, u.sp_item_picks, u.item_value_gained, u.death_intercept_saved,
            u.ally_shield_absorbed, u.bless_dmg_saved, u.bless_lethal_saves};
}

template<size_t N>
std::string stats_json(const char* const (&names)[N], const std::array<i64, N>& values) {
    std::string out = "{";
    for (size_t i = 0; i < N; ++i) {
        if (i != 0) out += ',';
        out += json_str(names[i]) + ":" + std::to_string(values[i]);
    }
    return out + "}";
}

template<size_t N>
void append_stats(std::string& replay, const char* label, int slot, const std::array<i64, N>& values) {
    replay += label;
    replay += ' ' + std::to_string(slot);
    for (i64 value : values) replay += ' ' + std::to_string(value);
    replay += '\n';
}

int unit_flags(const hexarena::Unit& u) {
    int fl = 0;
    if (u.stun_t > 0) fl |= 1 << 0;
    if (u.public_windup_t() > 0) fl |= 1 << 1;
    if (u.recovery_t > 0) fl |= 1 << 2;
    if (u.dash_t > 0) fl |= 1 << 3;
    if (u.deflect_t > 0) fl |= 1 << 4;
    if (u.stealth_t > 0) fl |= 1 << 5;
    if (u.invuln_t > 0) fl |= 1 << 6;
    if (u.unstop_t > 0) fl |= 1 << 7;
    if (u.bless_lock_t > 0) fl |= 1 << 8;
    if (u.growth_t > 0) fl |= 1 << 9;
    if (u.phantom_t > 0) fl |= 1 << 10;
    const int speed_cmp = hexarena::Game::effective_speed_cmp(u);
    if (speed_cmp > 0) fl |= 1 << 11;
    if (u.overload_t > 0) fl |= 1 << 12;
    if (u.double_ready_t > 0 || u.double_fire_cd > 0 || (u.windup_t > 0 && u.windup_kind == 3 && u.windup_empowered)) fl |= 1 << 13;
    if (u.empower_blade_t > 0 || (u.windup_t > 0 && u.windup_kind == 1 && u.windup_empowered)) fl |= 1 << 14;
    if (speed_cmp < 0) fl |= 1 << 15;
    if (u.grievous_t > 0) fl |= 1 << 16;
    if (u.boost_haste_t > 0) fl |= 1 << 17;
    return fl;
}

std::string state_line(const hexarena::Game& g) {
    char b[256];
    int n = std::snprintf(b, sizeof b, "S %lld %lld %lld %d %lld %d %lld %d %lld",
                          g.t, g.score[0], g.score[1], g.zone_owner, g.zone_prog,
                          g.items[0].active ? 1 : 0, g.items[0].timer,
                          g.items[1].active ? 1 : 0, g.items[1].timer);
    std::string out(b, size_t(n));
    for (int p = 0; p < 6; ++p) {
        const hexarena::Unit& u = g.units[p];
        char ub[448];
        int un = std::snprintf(
            ub, sizeof ub,
            " | %lld %lld %lld %lld %lld %lld %lld %d %lld %d %lld %lld %lld %lld %d %lld %lld %lld %lld %lld %lld %lld %lld %lld %lld %lld",
            u.x, u.y, u.dir, u.hp, u.max_hp, u.shield, u.sp, u.alive ? 1 : 0, u.respawn_t,
            unit_flags(u), u.laser_t, u.laser_dir, u.bounty, u.deflect_dir,
            u.public_windup_kind(), u.public_windup_t(), u.recovery_t,
            u.cd_main, u.cd_sub, u.cd_skill, u.cd_move, u.cd_def, u.public_windup_dir(),
            u.kills, u.deaths, u.assists);
        out.append(ub, size_t(un));
    }
    return out;
}

std::string fmt_event(const hexarena::Event& e) {
    using namespace hexarena;
    char b[200];
    const char* nm = nullptr;
    switch (e.type) {
        case EV_KILL: nm = "kill"; break;
        case EV_WIPED: nm = "wiped"; break;
        case EV_ITEM: nm = "item"; break;
        case EV_ULT: nm = "ult"; break;
        case EV_TRAP: nm = "trap"; break;
        case EV_SLICE: nm = "slice"; break;
        case EV_HEAL: nm = "heal"; break;
        case EV_PHANTOM: nm = "phantom"; break;
        case EV_DEFLECT: nm = "deflect"; break;
        case EV_SCORE: nm = "score"; break;
        case EV_SKILL: nm = "skill"; break;
        case EV_MOVE_S: nm = "move_s"; break;
        case EV_DEF_S: nm = "def_s"; break;
        case EV_SHOT: nm = "shot"; break;
        case EV_WINDUP: nm = "windup"; break;
        case EV_CRIT: nm = "crit"; break;
        case EV_DAMAGE: nm = "damage"; break;
        case EV_CONTROL: nm = "control"; break;
        case EV_CROWN_PICK: nm = "crown_pick"; break;
        case EV_CROWN_DROP: nm = "crown_drop"; break;
        case EV_MFIRE: nm = "mfire"; break;
        case EV_MWARN: nm = "mwarn"; break;
        case EV_MBURST: nm = "mburst"; break;
        case EV_MHIT: nm = "mhit"; break;
        case EV_MDOWN: nm = "mdown"; break;
        case EV_MBUILD: nm = "mbuild"; break;
        default: return "";
    }
    std::snprintf(b, sizeof b, "EV %lld %s %lld %lld %lld %lld", e.t, nm, e.a, e.b, e.c, e.d);
    return b;
}

MultiDraft resolve_mode_draft(hexarena_proto::Mode mode, hexarena::u64 seed,
                              const std::array<hexarena::Loadout, 6>& init_los,
                              const std::array<hexarena::Loadout, 6>& req_los) {
    MultiDraft res;
    res.final_los = init_los;
    const int n_teams = hexarena_proto::mode_team_count(mode);
    hexarena::SplitMix64 rng(seed ^ 0x5A5A3C3C9E3779B9ULL);
    for (int tm = 0; tm < n_teams; ++tm) {
        std::vector<int> cands;
        for (int p = 0; p < 6; ++p) {
            if (!hexarena_proto::slot_active(mode, p)) continue;
            if (hexarena_proto::slot_team(mode, p) != tm) continue;
            const auto& r = req_los[size_t(p)];
            const auto& b = init_los[size_t(p)];
            if (r.ok && (r.body != b.body || r.main_w != b.main_w || r.sub_w != b.sub_w ||
                         r.move_s != b.move_s || r.def_s != b.def_s || r.ult_s != b.ult_s)) {
                cands.push_back(p);
            }
        }
        res.candidate_count[tm] = int(cands.size());
        for (size_t i = 0; i < cands.size() && i < 3; ++i) res.candidates[tm][i] = cands[i];
        if (cands.empty()) {
            res.adjudication[tm] = "none";
        } else if (cands.size() == 1) {
            const int chosen = cands[0];
            res.swapped_slot[tm] = chosen;
            res.final_los[size_t(chosen)] = req_los[size_t(chosen)];
            res.adjudication[tm] = "single";
        } else {
            const int chosen = cands[size_t(rng.range(0, i64(cands.size()) - 1))];
            res.swapped_slot[tm] = chosen;
            res.final_los[size_t(chosen)] = req_los[size_t(chosen)];
            res.adjudication[tm] = "roll";
        }
    }
    return res;
}

std::string team_label(hexarena_proto::Mode mode, int abs_slot) {
    if (mode == hexarena_proto::Mode::Crown) {
        static const char* tn[3] = {"A", "B", "C"};
        return tn[hexarena_proto::slot_team(mode, abs_slot)];
    }
    return abs_slot < 3 ? "A" : "B";
}

std::string state_line_mapped(const hexarena::Game& g, i64 tick_offset, i64 rep_score0, i64 rep_score1,
                              const int eng_to_rep[6], const i64 kda_carry[6][3]) {
    int rep_to_eng[6]{};
    for (int e = 0; e < 6; ++e) rep_to_eng[eng_to_rep[e]] = e;
    char b[256];
    int n = std::snprintf(b, sizeof b, "S %lld %lld %lld %d %lld %d %lld %d %lld",
                          tick_offset + g.t, rep_score0, rep_score1, g.zone_owner, g.zone_prog,
                          g.items[0].active ? 1 : 0, g.items[0].timer,
                          g.items[1].active ? 1 : 0, g.items[1].timer);
    std::string out(b, size_t(n));
    for (int rep_p = 0; rep_p < 6; ++rep_p) {
        const int eng_p = rep_to_eng[rep_p];
        const bool benched = (g.cfg.payload.enabled && eng_p == 5);
        const hexarena::Unit& u = g.units[eng_p];
        const i64 k = kda_carry[rep_p][0] + (benched ? 0 : u.kills);
        const i64 d = kda_carry[rep_p][1] + (benched ? 0 : u.deaths);
        const i64 a = kda_carry[rep_p][2] + (benched ? 0 : u.assists);
        char ub[448];
        int un = 0;
        if (benched) {
            un = std::snprintf(
                ub, sizeof ub,
                " | 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 %lld %lld %lld",
                k, d, a);
        } else {
            un = std::snprintf(
                ub, sizeof ub,
                " | %lld %lld %lld %lld %lld %lld %lld %d %lld %d %lld %lld %lld %lld %d %lld %lld %lld %lld %lld %lld %lld %lld %lld %lld %lld",
                u.x, u.y, u.dir, u.hp, u.max_hp, u.shield, u.sp, u.alive ? 1 : 0, u.respawn_t,
                unit_flags(u), u.laser_t, u.laser_dir, u.bounty, u.deflect_dir,
                u.public_windup_kind(), u.public_windup_t(), u.recovery_t,
                u.cd_main, u.cd_sub, u.cd_skill, u.cd_move, u.cd_def, u.public_windup_dir(),
                k, d, a);
        }
        out.append(ub, size_t(un));
    }
    return out;
}

std::string fmt_event_mapped(const hexarena::Event& src, i64 tick_offset, const int eng_to_rep[6], const int team_map[2]) {
    using namespace hexarena;
    auto ms = [&](i64 s) -> i64 { return (s >= 0 && s < 6) ? eng_to_rep[size_t(s)] : s; };
    auto mt = [&](i64 tm) -> i64 { return (tm == 0 || tm == 1) ? team_map[size_t(tm)] : tm; };
    hexarena::Event e = src;
    e.t += tick_offset;
    switch (e.type) {
        case EV_KILL:
        case EV_HEAL:
        case EV_CRIT:
        case EV_DAMAGE:
        case EV_CONTROL:
            e.a = ms(e.a);
            e.b = ms(e.b);
            break;
        case EV_WIPED:
        case EV_SCORE:
            e.a = mt(e.a);
            break;
        case EV_ULT:
            e.a = ms(e.a);
            if (e.b == 1 || e.b == 2 || e.b == 3) e.c = ms(e.c);
            break;
        case EV_DEF_S:
            e.a = ms(e.a);
            if (e.b == 1) e.c = ms(e.c);
            break;
        case EV_WINDUP:
            e.a = ms(e.a);
            if (e.b == 7 || e.b == 8) e.c = ms(e.c);
            break;
        case EV_PHANTOM:
            e.a = ms(e.a);
            e.b = ms(e.b);
            break;
        case EV_ITEM:
        case EV_TRAP:
        case EV_SLICE:
        case EV_DEFLECT:
        case EV_SKILL:
        case EV_MOVE_S:
        case EV_SHOT:
            e.a = ms(e.a);
            break;
        default:
            break;
    }
    return fmt_event(e);
}

struct PayloadHalfOut {
    std::string body_rep;
    std::array<hexarena::Loadout, 6> init_los{};
    std::array<hexarena::Loadout, 6> final_los{};
    MultiDraft mdr{};
    i64 steps = 0;
    i64 progress = 0, best = 0, finish_tick = -1;
    i64 def_kill_score = 0;
    i64 cart_tower_hits=0, cart_tower_damage=0, sentry_kills=0, charged=0, enhanced_hits=0, enhanced_damage=0, live_redeploys=0;
    i64 sentry_shots = 0, custom_shots = 0, turret_ticks = 0, turret_faults = 0, turret_holds = 0;
    i64 mortar_shots[2]{};
    i64 mortar_warnings = 0, mortar_blasts = 0;
    i64 hp_items[2]{}, sp_items[2]{};
    std::string digest;
    std::array<i64, 6> kills{}, deaths{}, assists{}, dmg_dealt{}, dmg_taken{}, heal_done{}, stun_t{}, slow_t{};
    std::array<std::array<i64, hexarena::SRC_COUNT>, 6> dmg_by_src{};
    std::array<std::array<i64, 6>, 6> hit_st{};
    std::array<std::array<i64, 13>, 6> adv_st{};
    struct PPerf {
        int status = ST_OK;
        i64 dead_step = -1;
        int timeouts = 0, invalid = 0;
        double first_ms = 0, sum_ms = 0, max_ms = 0, total_cpu_ms = 0, job_cpu_ms = 0;
        int counted = 0;
        bool sandboxed = false;
        std::vector<Fault> faults;
    };
    std::array<PPerf, 6> perf{};
};

PayloadHalfOut run_payload_half(
    const Job& job, int half_idx, i64 tick_offset, const i64 score_carry[2],
    const i64 kda_carry[6][3], i64 proj_id_offset, bool want_replay,
    const hexarena::SeriesHistory& hist) {
    // Persistent replay slots: 0..2 = Team A (Blue), 3..5 = Team B (Red).
    // Half 0: Team A attacks (eng 0..2), Team B defends (eng 3..4), B3 (rep 5) benched (eng 5).
    // Half 1: Team B attacks (eng 0..2), Team A defends (eng 3..4), A3 (rep 2) benched (eng 5).
    const int eng_to_rep[6] = {
        half_idx == 0 ? 0 : 3, half_idx == 0 ? 1 : 4, half_idx == 0 ? 2 : 5,
        half_idx == 0 ? 3 : 0, half_idx == 0 ? 4 : 1, half_idx == 0 ? 5 : 2
    };
    const int team_map[2] = {half_idx == 0 ? 0 : 1, half_idx == 0 ? 1 : 0};

    hexarena::Game g(g_cfg, job.seed, want_replay);
    if (g_has_custom_steps) g.cfg.steps = g_custom_steps;
    auto note = std::make_shared<Notifier>();
    std::vector<std::unique_ptr<Player>> pl;
    for (int ep = 0; ep < 6; ++ep) {
        const int rp = eng_to_rep[ep];
        pl.emplace_back(new Player());
        Player& P = *pl.back();
        P.path = job.path[rp];
        P.cmdline = job.cmdline[rp];
        P.slot = ep;
        P.game = job.id;
    }

    {
        std::vector<std::thread> st;
        for (int ep = 0; ep < 6; ++ep) {
            if (!hexarena_proto::slot_active(hexarena_proto::Mode::Payload, ep)) {
                pl[size_t(ep)]->dead = true;
                pl[size_t(ep)]->status = ST_OK;
                continue;
            }
            st.emplace_back([&, ep] {
                const std::string hdr = hexarena_proto::protocol_v3_header(
                    hexarena_proto::Mode::Payload, g.cfg, ep, i64(g_lim.step_ms), i64(g_lim.first_ms), hist);
                pl[size_t(ep)]->start(hdr, note);
            });
        }
        for (auto& x : st) x.join();
    }

    std::array<hexarena::Loadout, 6> init_los{};
    bool lo_done[6] = {false, false, false, false, false, true};
    init_los[5] = hexarena::Loadout{};
    init_los[5].ok = true;
    for (;;) {
        bool all = true;
        for (int ep = 0; ep < 5; ++ep) {
            if (!lo_done[ep]) {
                if (pl[size_t(ep)]->poll_loadout(init_los[size_t(ep)])) {
                    lo_done[ep] = true;
                    if (!init_los[size_t(ep)].ok) {
                        init_los[size_t(ep)] = hexarena::Loadout{};
                        init_los[size_t(ep)].body = ep % 3;
                        init_los[size_t(ep)].main_w = ep % 4;
                        init_los[size_t(ep)].ok = true;
                    }
                } else {
                    all = false;
                }
            }
        }
        if (all) break;
        std::unique_lock<std::mutex> lk(note->mu);
        note->cv.wait_for(lk, std::chrono::milliseconds(5));
    }

    std::array<i64, 6> draft_msgs{};
    for (int ep = 0; ep < 5; ++ep) {
        pl[size_t(ep)]->ask(hexarena_proto::protocol_v3_loadouts(hexarena_proto::Mode::Payload, init_los, ep), -1);
    }
    bool msg_done[6] = {false, false, false, false, false, true};
    for (;;) {
        bool all = true;
        for (int ep = 0; ep < 5; ++ep) {
            if (!msg_done[ep]) {
                if (pl[size_t(ep)]->poll_draft_msg(draft_msgs[size_t(ep)])) msg_done[ep] = true;
                else all = false;
            }
        }
        if (all) break;
        std::unique_lock<std::mutex> lk(note->mu);
        note->cv.wait_for(lk, std::chrono::milliseconds(5));
    }

    std::array<hexarena::Loadout, 6> req_los{};
    for (int ep = 0; ep < 5; ++ep) {
        pl[size_t(ep)]->ask(hexarena_proto::protocol_v3_draft_msgs(hexarena_proto::Mode::Payload, draft_msgs, ep), -1);
    }
    bool swap_done[6] = {false, false, false, false, false, true};
    for (;;) {
        bool all = true;
        for (int ep = 0; ep < 5; ++ep) {
            if (!swap_done[ep]) {
                if (pl[size_t(ep)]->poll_swap_loadout(req_los[size_t(ep)])) swap_done[ep] = true;
                else all = false;
            }
        }
        if (all) break;
        std::unique_lock<std::mutex> lk(note->mu);
        note->cv.wait_for(lk, std::chrono::milliseconds(5));
    }

    MultiDraft mdr = resolve_mode_draft(hexarena_proto::Mode::Payload, job.seed ^ hexarena::u64(half_idx), init_los, req_los);
    g.set_loadouts(mdr.final_los);
    for (int ep = 0; ep < 5; ++ep) {
        if (pl[size_t(ep)]->dead) continue;
        std::array<hexarena::Loadout, 6> flos{};
        for (int q = 0; q < 6; ++q) flos[size_t(q)] = g.units[size_t(q)].lo;
        pl[size_t(ep)]->send(hexarena_proto::protocol_v3_loadouts(hexarena_proto::Mode::Payload, flos, ep));
    }

    PayloadHalfOut out;
    out.mdr = mdr;
    for (int ep = 0; ep < 5; ++ep) {
        out.init_los[size_t(eng_to_rep[ep])] = init_los[size_t(ep)];
        out.final_los[size_t(eng_to_rep[ep])] = g.units[size_t(ep)].lo;
    }

    auto cur_scores = [&]() -> std::pair<i64, i64> {
        if (half_idx == 0) return {score_carry[0], score_carry[1] + g.score[1]};
        return {score_carry[0] + g.score[1], score_carry[1]};
    };

    if (want_replay) out.body_rep.reserve(2u << 20);
    size_t ev_done = 0, cmd_done = 0, notice_cursor = 0;
    size_t fault_done[6] = {0, 0, 0, 0, 0, 0};

    TurretRunner turrets;
    while (!g.over) {
        const i64 t = g.t;
        const i64 rt = tick_offset + t;
        if (want_replay) {
            auto [s0, s1] = cur_scores();
            out.body_rep += state_line_mapped(g, tick_offset, s0, s1, eng_to_rep, kda_carry) + "\n";
            out.body_rep += hexarena_proto::replay_v2_ext_lines(
                hexarena_proto::Mode::Payload, g, notice_cursor, tick_offset, eng_to_rep, half_idx);
            for (const hexarena::Projectile& pr : g.projs) {
                if (!pr.active) continue;
                const int ow = (pr.owner >= 0 && pr.owner < 6) ? eng_to_rep[pr.owner] : -1;
                const int tm = (pr.team == 0 || pr.team == 1) ? team_map[pr.team] : pr.team;
                char pb[160];
                int pn = std::snprintf(pb, sizeof pb, "P %lld %lld %d %d %d %lld %lld %lld %lld %lld\n",
                                       rt, i64(pr.id) + proj_id_offset, ow, tm, pr.kind, pr.x, pr.y, pr.vx, pr.vy, pr.radius);
                out.body_rep.append(pb, size_t(pn));
            }
        }
        turrets.ask(g, pl, note);
        hexarena::Action raw_acts[6]{}, acts[6]{};
        for (int ep = 0; ep < 5; ++ep) {
            pl[size_t(ep)]->ask(hexarena_proto::protocol_v3_step(hexarena_proto::Mode::Payload, g, ep, notice_cursor), t);
        }
        bool done[6] = {false, false, false, false, false, true};
        for (;;) {
            bool all = true;
            for (int ep = 0; ep < 5; ++ep) {
                if (!done[ep]) {
                    if (pl[size_t(ep)]->poll(t, raw_acts[ep])) done[ep] = true;
                    else all = false;
                }
            }
            if (!turrets.poll(g, want_replay ? &out.body_rep : nullptr, rt)) all = false;
            if (all) break;
            std::unique_lock<std::mutex> lk(note->mu);
            note->cv.wait_for(lk, std::chrono::milliseconds(5));
        }
        for (int ep = 0; ep < 5; ++ep) {
            const auto mp = hexarena_proto::map_unified_action(hexarena_proto::Mode::Payload, raw_acts[ep]);
            acts[ep] = mp.engine_action;
            if (!mp.valid && want_replay) {
                out.body_rep += "C " + std::to_string(rt) + " " + std::to_string(rt + 3) + " " +
                                std::to_string(eng_to_rep[ep]) + " " + std::to_string(raw_acts[ep].kind) + " " +
                                std::to_string(raw_acts[ep].arg0) + " " + std::to_string(raw_acts[ep].arg1) + " 3 " +
                                (mp.reject_reason ? mp.reject_reason : "unknown_act") + "\n";
            }
        }
        const size_t notices_before = g.notices.size();
        g.step(acts);
        notice_cursor = notices_before;

        if (want_replay) {
            for (; ev_done < g.events.size(); ++ev_done) {
                const std::string s = fmt_event_mapped(g.events[ev_done], tick_offset, eng_to_rep, team_map);
                if (!s.empty()) out.body_rep += s + "\n";
            }
            for (; cmd_done < g.cmd_traces.size(); ++cmd_done) {
                const hexarena::CmdTrace& cmd = g.cmd_traces[cmd_done];
                const i64 sub_t = cmd.submit_tick >= 0 ? tick_offset + cmd.submit_tick : -1;
                const i64 exe_t = cmd.exec_tick >= 0 ? tick_offset + cmd.exec_tick : -1;
                const int rslot = (cmd.slot >= 0 && cmd.slot < 6) ? eng_to_rep[cmd.slot] : cmd.slot;
                char cb[192];
                const int cn = std::snprintf(cb, sizeof cb, "C %lld %lld %d %d %lld %lld %d %s\n", sub_t,
                                             exe_t, rslot, int(cmd.kind), cmd.arg0, cmd.arg1, int(cmd.outcome), cmd.reason);
                out.body_rep.append(cb, size_t(cn));
            }
            for (int ep = 0; ep < 5; ++ep) {
                auto& F = pl[size_t(ep)]->faults;
                for (; fault_done[ep] < F.size(); ++fault_done[ep]) {
                    std::string d = utf8_fix(F[fault_done[ep]].detail);
                    for (char& c : d) if (c == '\n' || c == '\r') c = ' ';
                    out.body_rep += "F " + std::to_string(tick_offset + F[fault_done[ep]].t) + " " +
                                    std::to_string(eng_to_rep[ep]) + " " + F[fault_done[ep]].kind + " " + d + "\n";
                }
            }
        }
    }

    for (int ep = 0; ep < 5; ++ep) pl[size_t(ep)]->finish();
    if (want_replay) {
        auto [s0, s1] = cur_scores();
        out.body_rep += state_line_mapped(g, tick_offset, s0, s1, eng_to_rep, kda_carry) + "\n";
        out.body_rep += hexarena_proto::replay_v2_ext_lines(
            hexarena_proto::Mode::Payload, g, notice_cursor, tick_offset, eng_to_rep, half_idx);
    }

    out.steps = g.t;
    out.progress = g.cart_progress;
    out.best = g.cart_best;
    out.finish_tick = g.cart_finished;
    out.def_kill_score = g.score[1];
    out.turret_ticks = turrets.ticks;
    out.turret_faults = turrets.faults;
    out.turret_holds = turrets.holds;
    out.sentry_shots = g.sentry_shots;
    out.custom_shots = g.custom_shots;
    out.cart_tower_hits=g.cart_tower_hits;
    out.cart_tower_damage=g.cart_tower_damage;
    out.sentry_kills=g.sentry_kills;
    out.charged=g.charged;
    out.enhanced_hits=g.enhanced_hits;
    out.enhanced_damage=g.enhanced_damage;
    out.live_redeploys=g.live_redeploys;

    out.mortar_shots[0] = g.p_m_shots[0];
    out.mortar_shots[1] = g.p_m_shots[1];
    out.mortar_warnings = g.m_warn;
    out.mortar_blasts = g.m_blast;
    out.hp_items[team_map[0]] = g.hp_item_picks[0];
    out.hp_items[team_map[1]] = g.hp_item_picks[1];
    out.sp_items[team_map[0]] = g.sp_item_picks[0];
    out.sp_items[team_map[1]] = g.sp_item_picks[1];
    out.digest = g.digest();

    for (int ep = 0; ep < 5; ++ep) {
        const int rp = eng_to_rep[ep];
        const hexarena::Unit& u = g.units[ep];
        out.kills[size_t(rp)] = u.kills;
        out.deaths[size_t(rp)] = u.deaths;
        out.assists[size_t(rp)] = u.assists;
        out.dmg_dealt[size_t(rp)] = u.dmg_dealt;
        out.dmg_taken[size_t(rp)] = u.dmg_taken;
        out.heal_done[size_t(rp)] = u.heal_done;
        out.stun_t[size_t(rp)] = u.stun_dealt_t;
        out.slow_t[size_t(rp)] = u.slow_dealt_t;
        out.dmg_by_src[size_t(rp)] = u.dmg_by_source;
        out.hit_st[size_t(rp)] = hit_stats(u);
        out.adv_st[size_t(rp)] = adv_stats(u);
        const Player& P = *pl[size_t(ep)];
        out.perf[size_t(rp)] = {P.status, P.dead_step, P.timeouts, P.invalid, P.first_ms, P.sum_ms, P.max_ms,
                                P.total_cpu_ms, P.job_cpu_ms, P.counted, P.sandboxed, P.faults};
    }
    return out;
}

std::string play_payload_two_half(const Job& job, hexarena::SeriesHistory* out_result = nullptr, std::string* out_round = nullptr) {
    const bool want_replay = !job.replay.empty();
    i64 score_carry[2] = {0, 0};
    i64 kda_carry[6][3]{};

    hexarena::SeriesHistory h0_hist = job.hist;
    PayloadHalfOut h0 = run_payload_half(job, 0, 0, score_carry, kda_carry, 0, want_replay, h0_hist);

    score_carry[1] = h0.def_kill_score;
    for (int rp = 0; rp < 6; ++rp) {
        kda_carry[rp][0] = h0.kills[size_t(rp)];
        kda_carry[rp][1] = h0.deaths[size_t(rp)];
        kda_carry[rp][2] = h0.assists[size_t(rp)];
    }

    const i64 half_tick = h0.steps + 1;
    hexarena::SeriesHistory h1_hist{};
    h1_hist.round_idx = job.hist.round_idx;
    h1_hist.has_prev = true;
    h1_hist.prev_score[0] = h0.def_kill_score;
    h1_hist.prev_score[1] = 0;
    for (int p = 0; p < 6; ++p) h1_hist.prev_los[size_t(p)] = h0.final_los[size_t(p)];
    PayloadHalfOut h1 = run_payload_half(job, 1, half_tick, score_carry, kda_carry, 100000, want_replay, h1_hist);

    const i64 scoreA = h1.def_kill_score;
    const i64 scoreB = h0.def_kill_score;
    const i64 bestA = h0.best, finA = h0.finish_tick;
    const i64 bestB = h1.best, finB = h1.finish_tick;
    const int winner = hexarena::Game::payload_match_winner(bestA, finA, scoreA, bestB, finB, scoreB);
    const i64 total_steps = half_tick + h1.steps;
    const std::string combined_digest = h0.digest + "-" + h1.digest;

    // Persistent display loadouts for header: slots 0..4 from half 0, slot 5 from half 1
    std::array<hexarena::Loadout, 6> hdr_los = h0.final_los;
    hdr_los[5] = h1.final_los[5];
    std::array<hexarena::Loadout, 6> hdr_init = h0.init_los;
    hdr_init[5] = h1.init_los[5];

    if (want_replay) {
        hexarena::Game ref_g(g_cfg, job.seed, false);
        std::string rep;
        rep.reserve(h0.body_rep.size() + h1.body_rep.size() + 32768);
        rep += "HEXARENA-REPLAY 2 payload\nCFG " + ref_g.cfg.cfg_line() +
               "\nSEED " + std::to_string(job.seed) + "\nSTEPS " + std::to_string(total_steps) +
               "\nMAP_JSON " + hexarena_proto::protocol_v3_map_json(hexarena_proto::Mode::Payload, ref_g) + "\n";
        for (int p = 0; p < 6; ++p) {
            const auto& ilo = hdr_init[size_t(p)];
            rep += "INIT_PLAYER " + std::to_string(p) + " " + (p < 3 ? "A" : "B") + " " + std::to_string((p % 3) + 1) + " " +
                   std::to_string(ilo.body) + " " + std::to_string(ilo.main_w) + " " + std::to_string(ilo.sub_w) + " " +
                   std::to_string(ilo.move_s) + " " + std::to_string(ilo.def_s) + " " + std::to_string(ilo.ult_s) + "\n";
        }
        rep += "DRAFT_SWAP " + std::to_string(h0.mdr.swapped_slot[0]) + " " + std::to_string(h0.mdr.swapped_slot[1]) + "\n";
        for (int p = 0; p < 6; ++p) {
            const auto& lo = hdr_los[size_t(p)];
            rep += "PLAYER " + std::to_string(p) + " " + (p < 3 ? "A" : "B") + " " + std::to_string((p % 3) + 1) + " " +
                   std::to_string(lo.body) + " " + std::to_string(lo.main_w) + " " + std::to_string(lo.sub_w) + " " +
                   std::to_string(lo.move_s) + " " + std::to_string(lo.def_s) + " " + std::to_string(lo.ult_s) + " " +
                   utf8_fix(job.name[p]) + "\n";
        }
        for (int half = 0; half < 2; ++half) {
            const auto& fl = (half == 0 ? h0.final_los : h1.final_los);
            for (int p = 0; p < 6; ++p) {
                if ((half == 0 && p == 5) || (half == 1 && p == 2)) continue;
                const auto& lo = fl[size_t(p)];
                rep += "HALF_PLAYER " + std::to_string(half) + " " + std::to_string(p) + " " +
                       std::to_string(lo.body) + " " + std::to_string(lo.main_w) + " " + std::to_string(lo.sub_w) + " " +
                       std::to_string(lo.move_s) + " " + std::to_string(lo.def_s) + " " + std::to_string(lo.ult_s) + "\n";
            }
        }
        rep += "LIMITS " + num2(g_lim.step_ms) + " " + num2(g_lim.first_ms) + "\n";
        rep += h0.body_rep;
        rep += "HALF_SWAP " + std::to_string(half_tick) + " " + std::to_string(bestA) + " " +
               std::to_string(finA) + " " + std::to_string(scoreB) + "\n";
        rep += h1.body_rep;

        for (int p = 0; p < 6; ++p) {
            const i64 dmgD = h0.dmg_dealt[size_t(p)] + h1.dmg_dealt[size_t(p)];
            const i64 dmgT = h0.dmg_taken[size_t(p)] + h1.dmg_taken[size_t(p)];
            const i64 heal = h0.heal_done[size_t(p)] + h1.heal_done[size_t(p)];
            const i64 stun = h0.stun_t[size_t(p)] + h1.stun_t[size_t(p)];
            const i64 slow = h0.slow_t[size_t(p)] + h1.slow_t[size_t(p)];
            const i64 k = h0.kills[size_t(p)] + h1.kills[size_t(p)];
            const i64 d = h0.deaths[size_t(p)] + h1.deaths[size_t(p)];
            const i64 a = h0.assists[size_t(p)] + h1.assists[size_t(p)];
            char sb[256];
            int sn = std::snprintf(sb, sizeof sb, "STAT %d %lld %lld %lld %lld %lld %lld %lld %lld\n",
                                   p, dmgD, dmgT, heal, stun, slow, k, d, a);
            rep.append(sb, size_t(sn));
            std::array<i64, hexarena::SRC_COUNT> dsrc{};
            for (size_t i = 0; i < dsrc.size(); ++i) dsrc[i] = h0.dmg_by_src[size_t(p)][i] + h1.dmg_by_src[size_t(p)][i];
            std::array<i64, 6> hst{};
            for (size_t i = 0; i < hst.size(); ++i) hst[i] = h0.hit_st[size_t(p)][i] + h1.hit_st[size_t(p)][i];
            std::array<i64, 13> ast{};
            for (size_t i = 0; i < ast.size(); ++i) ast[i] = h0.adv_st[size_t(p)][i] + h1.adv_st[size_t(p)][i];
            append_stats(rep, "DMG_SRC", p, dsrc);
            append_stats(rep, "HIT_STAT", p, hst);
            append_stats(rep, "ADV_STAT", p, ast);
        }
        const i64 team_ks[2] = {scoreA, scoreB};
        for (int tm = 0; tm < 2; ++tm) {
            char tb[160];
            int tn = std::snprintf(tb, sizeof tb, "TEAM_STAT %d %lld 0 %lld %lld\n",
                                   tm, team_ks[tm], h0.hp_items[tm] + h1.hp_items[tm], h0.sp_items[tm] + h1.sp_items[tm]);
            rep.append(tb, size_t(tn));
        }
        rep += "PAYLOAD_RESULT " + std::to_string(winner) + " " + std::to_string(bestA) + " " + std::to_string(finA) + " " +
               std::to_string(scoreA) + " " + std::to_string(bestB) + " " + std::to_string(finB) + " " +
               std::to_string(scoreB) + " " + std::to_string(half_tick) + "\n";
        rep += "END " + std::to_string(scoreA) + " " + std::to_string(scoreB) + " " + combined_digest + "\n";
        const std::string e = write_file_atomic(job.replay, rep);
        if (!e.empty()) fatal("写不了回放文件 " + narrow(job.replay) + "：" + e);
    }

    if (out_result) {
        out_result->has_prev = true;
        out_result->prev_score[0] = scoreA;
        out_result->prev_score[1] = scoreB;
        for (int p = 0; p < 6; ++p) out_result->prev_los[size_t(p)] = hdr_los[size_t(p)];
    }

    if (out_round) {
        *out_round = "{\"game_id\":" + std::to_string(job.id) +
                     ",\"round_idx\":" + std::to_string(job.hist.round_idx) +
                     ",\"seed\":" + std::to_string(job.seed) +
                     ",\"sides_swapped\":" + (job.sides_swapped ? "true" : "false") +
                     ",\"replay_file\":" + json_str("g" + std::to_string(job.id) + ".txt") +
                     ",\"winner\":" + std::to_string(winner) +
                     ",\"best\":[" + std::to_string(bestA) + "," + std::to_string(bestB) + "]" +
                     ",\"finish_tick\":[" + std::to_string(finA) + "," + std::to_string(finB) + "]" +
                     ",\"score\":[" + std::to_string(scoreA) + "," + std::to_string(scoreB) + "]}";
    }

    std::string team_stats = "[{\"kill_score\":" + std::to_string(scoreA) + ",\"zone_score\":0,\"hp_items\":" +
                             std::to_string(h0.hp_items[0] + h1.hp_items[0]) + ",\"sp_items\":" +
                             std::to_string(h0.sp_items[0] + h1.sp_items[0]) + "},{\"kill_score\":" +
                             std::to_string(scoreB) + ",\"zone_score\":0,\"hp_items\":" +
                             std::to_string(h0.hp_items[1] + h1.hp_items[1]) + ",\"sp_items\":" +
                             std::to_string(h0.sp_items[1] + h1.sp_items[1]) + "}]";

    std::string o = "{\"id\":" + std::to_string(job.id) +
                    ",\"mode\":\"payload\",\"protocol\":\"HEXARENA 3\",\"round_idx\":" + std::to_string(job.hist.round_idx) +
                    ",\"seed\":" + std::to_string(job.seed) +
                    ",\"score\":[" + std::to_string(scoreA) + "," + std::to_string(scoreB) + "]" +
                    ",\"team_stats\":" + team_stats +
                    ",\"steps\":" + std::to_string(total_steps) + ",\"digest\":\"" + combined_digest +
                    "\",\"players\":[";
    for (int p = 0; p < 6; ++p) {
        const auto& pf0 = h0.perf[size_t(p)];
        const auto& pf1 = h1.perf[size_t(p)];
        const int counted = pf0.counted + pf1.counted;
        const double sum_ms = pf0.sum_ms + pf1.sum_ms;
        const double max_ms = std::max(pf0.max_ms, pf1.max_ms);
        const int st_code = (pf0.status != ST_OK) ? pf0.status : pf1.status;
        std::array<i64, hexarena::SRC_COUNT> dsrc{};
        for (size_t i = 0; i < dsrc.size(); ++i) dsrc[i] = h0.dmg_by_src[size_t(p)][i] + h1.dmg_by_src[size_t(p)][i];
        std::array<i64, 6> hst{};
        for (size_t i = 0; i < hst.size(); ++i) hst[i] = h0.hit_st[size_t(p)][i] + h1.hit_st[size_t(p)][i];
        std::array<i64, 13> ast{};
        for (size_t i = 0; i < ast.size(); ++i) ast[i] = h0.adv_st[size_t(p)][i] + h1.adv_st[size_t(p)][i];
        o += std::string(p ? "," : "") + "{\"name\":" + json_str(job.name[p]) + ",\"path\":" + json_str(narrow(job.path[p])) +
             ",\"init_loadout\":" + loadout_json(hdr_init[size_t(p)]) + ",\"loadout\":" + loadout_json(hdr_los[size_t(p)]) +
             ",\"kills\":" + std::to_string(h0.kills[size_t(p)] + h1.kills[size_t(p)]) +
             ",\"deaths\":" + std::to_string(h0.deaths[size_t(p)] + h1.deaths[size_t(p)]) +
             ",\"assists\":" + std::to_string(h0.assists[size_t(p)] + h1.assists[size_t(p)]) +
             ",\"dmg_dealt\":" + std::to_string(h0.dmg_dealt[size_t(p)] + h1.dmg_dealt[size_t(p)]) +
             ",\"dmg_taken\":" + std::to_string(h0.dmg_taken[size_t(p)] + h1.dmg_taken[size_t(p)]) +
             ",\"heal_done\":" + std::to_string(h0.heal_done[size_t(p)] + h1.heal_done[size_t(p)]) +
             ",\"stun_dealt_t\":" + std::to_string(h0.stun_t[size_t(p)] + h1.stun_t[size_t(p)]) +
             ",\"slow_dealt_t\":" + std::to_string(h0.slow_t[size_t(p)] + h1.slow_t[size_t(p)]) +
             ",\"dmg_by_source\":" + stats_json(damage_names, dsrc) +
             ",\"hit_stats\":" + stats_json(hit_names, hst) + ",\"adv_stats\":" + stats_json(adv_names, ast) +
             ",\"status\":\"" + STATUS_NAME[st_code] + "\",\"timeouts\":" + std::to_string(pf0.timeouts + pf1.timeouts) +
             ",\"invalid\":" + std::to_string(pf0.invalid + pf1.invalid) +
             ",\"avg_ms\":" + num2(counted ? sum_ms / counted : 0) + ",\"max_ms\":" + num2(max_ms) + "}";
    }
    o += "],\"payload\":{\"two_half\":true,\"half_tick\":" + std::to_string(half_tick) +
         ",\"winner\":" + std::to_string(winner) +
         ",\"best\":[" + std::to_string(bestA) + "," + std::to_string(bestB) + "]" +
         ",\"finish_tick\":[" + std::to_string(finA) + "," + std::to_string(finB) + "]" +
         ",\"def_score\":[" + std::to_string(scoreA) + "," + std::to_string(scoreB) + "]" +
         ",\"half1\":{\"progress\":" + std::to_string(h0.progress) + ",\"best\":" + std::to_string(bestA) +
         ",\"finish_tick\":" + std::to_string(finA) + ",\"steps\":" + std::to_string(h0.steps) +
         ",\"def_score\":" + std::to_string(scoreB) + ",\"mortar_shots\":[" + std::to_string(h0.mortar_shots[0]) + "," +
         std::to_string(h0.mortar_shots[1]) + "],\"mortar_warnings\":" + std::to_string(h0.mortar_warnings) +
         ",\"mortar_blasts\":" + std::to_string(h0.mortar_blasts) + ",\"sentry_shots\":" + std::to_string(h0.sentry_shots) +
         ",\"custom_shots\":" + std::to_string(h0.custom_shots) +
         ",\"cart_tower_hits\":" + std::to_string(h0.cart_tower_hits) +
         ",\"cart_tower_damage\":" + std::to_string(h0.cart_tower_damage) +
         ",\"sentry_kills\":" + std::to_string(h0.sentry_kills) +
         ",\"charged\":" + std::to_string(h0.charged) +
         ",\"enhanced_hits\":" + std::to_string(h0.enhanced_hits) +
         ",\"enhanced_damage\":" + std::to_string(h0.enhanced_damage) +
         ",\"live_redeploys\":" + std::to_string(h0.live_redeploys) +
         ",\"turret_ticks\":" + std::to_string(h0.turret_ticks) + ",\"turret_holds\":" + std::to_string(h0.turret_holds) +
         ",\"turret_faults\":" + std::to_string(h0.turret_faults) + "}" +
         ",\"half2\":{\"progress\":" + std::to_string(h1.progress) + ",\"best\":" + std::to_string(bestB) +
         ",\"finish_tick\":" + std::to_string(finB) + ",\"steps\":" + std::to_string(h1.steps) +
         ",\"def_score\":" + std::to_string(scoreA) + ",\"mortar_shots\":[" + std::to_string(h1.mortar_shots[0]) + "," +
         std::to_string(h1.mortar_shots[1]) + "],\"mortar_warnings\":" + std::to_string(h1.mortar_warnings) +
         ",\"mortar_blasts\":" + std::to_string(h1.mortar_blasts) + ",\"sentry_shots\":" + std::to_string(h1.sentry_shots) +
         ",\"custom_shots\":" + std::to_string(h1.custom_shots) +
         ",\"cart_tower_hits\":" + std::to_string(h1.cart_tower_hits) +
         ",\"cart_tower_damage\":" + std::to_string(h1.cart_tower_damage) +
         ",\"sentry_kills\":" + std::to_string(h1.sentry_kills) +
         ",\"charged\":" + std::to_string(h1.charged) +
         ",\"enhanced_hits\":" + std::to_string(h1.enhanced_hits) +
         ",\"enhanced_damage\":" + std::to_string(h1.enhanced_damage) +
         ",\"live_redeploys\":" + std::to_string(h1.live_redeploys) +
         ",\"turret_ticks\":" + std::to_string(h1.turret_ticks) + ",\"turret_holds\":" + std::to_string(h1.turret_holds) +
         ",\"turret_faults\":" + std::to_string(h1.turret_faults) + "}}";
    if (want_replay) o += ",\"replay\":" + json_str(narrow(job.replay));
    o += "}";
    return o;
}

std::string play_game(const Job& job, hexarena::SeriesHistory* out_result = nullptr, std::string* out_round = nullptr) {
    if (g_mode == hexarena_proto::Mode::Payload && job.payload_two_half) {
        return play_payload_two_half(job, out_result, out_round);
    }
    const bool want_replay = !job.replay.empty();
    hexarena::Game g(g_cfg, job.seed, want_replay);
    if (g_has_custom_steps) g.cfg.steps = g_custom_steps;
    auto note = std::make_shared<Notifier>();
    std::vector<std::unique_ptr<Player>> pl;
    for (int p = 0; p < 6; ++p) {
        pl.emplace_back(new Player());
        Player& P = *pl.back();
        P.path = job.path[p];
        P.cmdline = job.cmdline[p];
        P.slot = p;
        P.game = job.id;
    }

    const bool use_legacy = (g_mode == hexarena_proto::Mode::Classic && g_legacy_proto);
    const int n_teams = hexarena_proto::mode_team_count(g_mode);
    {
        std::vector<std::thread> st;
        for (int p = 0; p < 6; ++p) {
            if (!hexarena_proto::slot_active(g_mode, p)) {
                pl[size_t(p)]->dead = true;
                pl[size_t(p)]->status = ST_OK;
                continue;
            }
            st.emplace_back([&, p] {
                const std::string hdr = use_legacy
                    ? hexarena::protocol_header(g.cfg, p < 3 ? 0 : 1, p % 3, i64(g_lim.step_ms), i64(g_lim.first_ms), job.hist)
                    : hexarena_proto::protocol_v3_header(g_mode, g.cfg, p, i64(g_lim.step_ms), i64(g_lim.first_ms), job.hist);
                pl[size_t(p)]->start(hdr, note);
            });
        }
        for (auto& x : st) x.join();
    }

    // 阶段 1：收集 6 人初始预设配装（系列赛第 1+ 小局时直接以上一小局最终配装作为本局换人基底）
    std::array<hexarena::Loadout, 6> init_los{};
    bool lo_done[6] = {false, false, false, false, false, false};
    for (int p = 0; p < 6; ++p) {
        if (!hexarena_proto::slot_active(g_mode, p)) {
            lo_done[p] = true;
            init_los[size_t(p)] = hexarena::Loadout{};
            init_los[size_t(p)].ok = true;
        }
    }
    for (;;) {
        bool all = true;
        for (int p = 0; p < 6; ++p) {
            if (!lo_done[p]) {
                if (pl[size_t(p)]->poll_loadout(init_los[size_t(p)])) {
                    lo_done[p] = true;
                    if (!init_los[size_t(p)].ok) {
                        init_los[size_t(p)] = hexarena::Loadout{};
                        init_los[size_t(p)].body = p % 3;
                        init_los[size_t(p)].main_w = p % 4;
                        init_los[size_t(p)].ok = true;
                    }
                } else {
                    all = false;
                }
            }
        }
        if (all) break;
        std::unique_lock<std::mutex> lk(note->mu);
        note->cv.wait_for(lk, std::chrono::milliseconds(5));
    }
    if (job.hist.has_prev) {
        for (int p = 0; p < 6; ++p) {
            init_los[size_t(p)] = job.hist.prev_los[size_t(p)];
            init_los[size_t(p)].ok = true;
        }
    }

    // 阶段 2：公开双方预设并收集队内换人沟通 msg
    std::array<i64, 6> draft_msgs{};
    for (int p = 0; p < 6; ++p) {
        if (!hexarena_proto::slot_active(g_mode, p)) continue;
        const std::string body = use_legacy
            ? hexarena::protocol_loadouts_arr(init_los, p)
            : hexarena_proto::protocol_v3_loadouts(g_mode, init_los, p);
        pl[size_t(p)]->ask(body, -1);
    }
    bool msg_done[6] = {false, false, false, false, false, false};
    for (int p = 0; p < 6; ++p) if (!hexarena_proto::slot_active(g_mode, p)) msg_done[p] = true;
    for (;;) {
        bool all = true;
        for (int p = 0; p < 6; ++p) {
            if (!msg_done[p]) {
                if (pl[size_t(p)]->poll_draft_msg(draft_msgs[size_t(p)])) {
                    msg_done[p] = true;
                } else {
                    all = false;
                }
            }
        }
        if (all) break;
        std::unique_lock<std::mutex> lk(note->mu);
        note->cv.wait_for(lk, std::chrono::milliseconds(5));
    }

    // 阶段 3：下发同队 msg 并收集最终换人申请
    std::array<hexarena::Loadout, 6> req_los{};
    for (int p = 0; p < 6; ++p) {
        if (!hexarena_proto::slot_active(g_mode, p)) continue;
        const std::string body = use_legacy
            ? hexarena::protocol_draft_msgs(draft_msgs, p)
            : hexarena_proto::protocol_v3_draft_msgs(g_mode, draft_msgs, p);
        pl[size_t(p)]->ask(body, -1);
    }
    bool swap_done[6] = {false, false, false, false, false, false};
    for (int p = 0; p < 6; ++p) if (!hexarena_proto::slot_active(g_mode, p)) swap_done[p] = true;
    for (;;) {
        bool all = true;
        for (int p = 0; p < 6; ++p) {
            if (!swap_done[p]) {
                if (pl[size_t(p)]->poll_swap_loadout(req_los[size_t(p)])) {
                    swap_done[p] = true;
                } else {
                    all = false;
                }
            }
        }
        if (all) break;
        std::unique_lock<std::mutex> lk(note->mu);
        note->cv.wait_for(lk, std::chrono::milliseconds(5));
    }

    // 阶段 4：结算每队至多 1 人换人并下发最终配装
    hexarena::DraftResult dr{};
    MultiDraft mdr{};
    if (use_legacy) {
        dr = hexarena::resolve_draft_swaps(job.seed, init_los, req_los);
        for (int tm = 0; tm < 2; ++tm) {
            mdr.swapped_slot[tm] = dr.swapped_slot[tm];
            mdr.candidate_count[tm] = dr.candidate_count[tm];
            mdr.adjudication[tm] = dr.adjudication[tm];
        }
        mdr.final_los = dr.final_los;
    } else {
        mdr = resolve_mode_draft(g_mode, job.seed, init_los, req_los);
        for (int tm = 0; tm < 2; ++tm) {
            dr.swapped_slot[tm] = mdr.swapped_slot[tm];
            dr.candidate_count[tm] = mdr.candidate_count[tm];
            dr.adjudication[tm] = mdr.adjudication[tm].c_str();
        }
    }
    g.set_loadouts(mdr.final_los);
    for (int p = 0; p < 6; ++p) {
        if (!hexarena_proto::slot_active(g_mode, p) || pl[size_t(p)]->dead) continue;
        std::array<hexarena::Loadout, 6> flos{};
        for (int q = 0; q < 6; ++q) flos[size_t(q)] = g.units[size_t(q)].lo;
        const std::string body = use_legacy
            ? hexarena::protocol_loadouts(g, p)
            : hexarena_proto::protocol_v3_loadouts(g_mode, flos, p);
        pl[size_t(p)]->send(body);
    }

    std::string rep;
    if (want_replay) {
        rep.reserve(4u << 20);
        if (use_legacy) {
            rep += "HEXARENA-REPLAY 1\nCFG " + g.cfg.cfg_line() + "\nSEED " + std::to_string(job.seed) + "\nSTEPS " +
                   std::to_string(g.cfg.steps) + "\nMAP_JSON " + g.map_json() + "\n";
        } else {
            rep += std::string("HEXARENA-REPLAY 2 ") + hexarena_proto::mode_name(g_mode) + "\nCFG " + g.cfg.cfg_line() +
                   "\nSEED " + std::to_string(job.seed) + "\nSTEPS " + std::to_string(g.cfg.steps) +
                   "\nMAP_JSON " + hexarena_proto::protocol_v3_map_json(g_mode, g) + "\n";
        }
        for (int p = 0; p < 6; ++p) {
            if (!hexarena_proto::slot_active(g_mode, p)) continue;
            const hexarena::Loadout& ilo = init_los[size_t(p)];
            const int sit = hexarena_proto::slot_in_team(g_mode, p) + 1;
            rep += "INIT_PLAYER " + std::to_string(p) + " " + team_label(g_mode, p) + " " + std::to_string(sit) + " " +
                   std::to_string(ilo.body) + " " + std::to_string(ilo.main_w) + " " + std::to_string(ilo.sub_w) + " " +
                   std::to_string(ilo.move_s) + " " + std::to_string(ilo.def_s) + " " + std::to_string(ilo.ult_s) + "\n";
        }
        rep += "DRAFT_SWAP";
        for (int tm = 0; tm < n_teams; ++tm) rep += " " + std::to_string(mdr.swapped_slot[tm]);
        rep += "\n";
        if (job.n_games > 0) {
            char sb[160];
            const int sn = std::snprintf(sb, sizeof sb, "SERIES_META %d %lld %d %d %lld %lld\n", job.series_id,
                                         job.hist.round_idx, job.n_games, int(job.swap_sides),
                                         job.hist.prev_score[0], job.hist.prev_score[1]);
            rep.append(sb, size_t(sn));
        }
        for (int p = 0; p < 6; ++p) {
            if (!hexarena_proto::slot_active(g_mode, p)) continue;
            const hexarena::Loadout& lo = g.units[p].lo;
            const int sit = hexarena_proto::slot_in_team(g_mode, p) + 1;
            rep += "PLAYER " + std::to_string(p) + " " + team_label(g_mode, p) + " " + std::to_string(sit) + " " +
                   std::to_string(lo.body) + " " + std::to_string(lo.main_w) + " " + std::to_string(lo.sub_w) + " " +
                   std::to_string(lo.move_s) + " " + std::to_string(lo.def_s) + " " + std::to_string(lo.ult_s) + " " +
                   utf8_fix(job.name[p]) + "\n";
        }
        rep += "LIMITS " + num2(g_lim.step_ms) + " " + num2(g_lim.first_ms) + "\n";
    }

    size_t ev_done = 0;
    size_t cmd_done = 0;
    size_t notice_cursor = 0;
    size_t fault_done[6] = {0, 0, 0, 0, 0, 0};

    TurretRunner turrets;
    while (!g.over) {
        const i64 t = g.t;
        if (want_replay) {
            rep += state_line(g) + "\n";
            if (!use_legacy) rep += hexarena_proto::replay_v2_ext_lines(g_mode, g, notice_cursor);
            for (const hexarena::Projectile& pr : g.projs) {
                if (!pr.active) continue;
                char pb[160];
                int pn = std::snprintf(pb, sizeof pb, "P %lld %d %d %d %d %lld %lld %lld %lld %lld\n",
                                       t, pr.id, pr.owner, pr.team, pr.kind, pr.x, pr.y, pr.vx, pr.vy, pr.radius);
                rep.append(pb, size_t(pn));
            }
        }
        if (g_mode == hexarena_proto::Mode::Payload) turrets.ask(g, pl, note);
        hexarena::Action raw_acts[6]{};
        hexarena::Action acts[6]{};
        for (int p = 0; p < 6; ++p) {
            if (!hexarena_proto::slot_active(g_mode, p)) continue;
            const std::string obs_str = use_legacy
                ? hexarena::protocol_step(g.observe(p))
                : hexarena_proto::protocol_v3_step(g_mode, g, p, notice_cursor);
            pl[size_t(p)]->ask(obs_str, t);
        }
        bool done[6] = {false, false, false, false, false, false};
        for (int p = 0; p < 6; ++p) if (!hexarena_proto::slot_active(g_mode, p)) done[p] = true;
        for (;;) {
            bool all = true;
            for (int p = 0; p < 6; ++p)
                if (!done[p]) {
                    if (pl[size_t(p)]->poll(t, raw_acts[p])) done[p] = true;
                    else all = false;
                }
            if (!turrets.poll(g, want_replay ? &rep : nullptr, t)) all = false;
            if (all) break;
            std::unique_lock<std::mutex> lk(note->mu);
            note->cv.wait_for(lk, std::chrono::milliseconds(5));
        }
        for (int p = 0; p < 6; ++p) {
            if (!hexarena_proto::slot_active(g_mode, p)) {
                acts[p] = hexarena::Action{};
                continue;
            }
            if (use_legacy) {
                acts[p] = raw_acts[p];
            } else {
                const auto mp = hexarena_proto::map_unified_action(g_mode, raw_acts[p]);
                acts[p] = mp.engine_action;
                if (!mp.valid && want_replay) {
                    rep += "C " + std::to_string(t) + " " + std::to_string(t + 3) + " " + std::to_string(p) + " " +
                           std::to_string(raw_acts[p].kind) + " " + std::to_string(raw_acts[p].arg0) + " " +
                           std::to_string(raw_acts[p].arg1) + " 3 " + (mp.reject_reason ? mp.reject_reason : "unknown_act") + "\n";
                }
            }
        }
        const size_t notices_before = g.notices.size();
        g.step(acts);
        notice_cursor = notices_before;

        if (want_replay) {
            for (; ev_done < g.events.size(); ++ev_done) {
                const std::string s = fmt_event(g.events[ev_done]);
                if (!s.empty()) rep += s + "\n";
            }
            for (; cmd_done < g.cmd_traces.size(); ++cmd_done) {
                const hexarena::CmdTrace& cmd = g.cmd_traces[cmd_done];
                char cb[192];
                const int cn = std::snprintf(cb, sizeof cb, "C %lld %lld %d %d %lld %lld %d %s\n", cmd.submit_tick,
                                             cmd.exec_tick, cmd.slot, int(cmd.kind), cmd.arg0, cmd.arg1, int(cmd.outcome), cmd.reason);
                rep.append(cb, size_t(cn));
            }
            for (int p = 0; p < 6; ++p) {
                auto& F = pl[size_t(p)]->faults;
                for (; fault_done[p] < F.size(); ++fault_done[p]) {
                    std::string d = utf8_fix(F[fault_done[p]].detail);
                    for (char& c : d) if (c == '\n' || c == '\r') c = ' ';
                    rep += "F " + std::to_string(F[fault_done[p]].t) + " " + std::to_string(p) + " " +
                           F[fault_done[p]].kind + " " + d + "\n";
                }
            }
        }
    }

    for (int p = 0; p < 6; ++p) if (hexarena_proto::slot_active(g_mode, p)) pl[size_t(p)]->finish();
    if (want_replay) {
        rep += state_line(g) + "\n";
        for (int p = 0; p < 6; ++p) {
            const hexarena::Unit& u = g.units[p];
            char sb[256];
            int sn = std::snprintf(sb, sizeof sb, "STAT %d %lld %lld %lld %lld %lld %lld %lld %lld\n",
                                   p, u.dmg_dealt, u.dmg_taken, u.heal_done, u.stun_dealt_t, u.slow_dealt_t,
                                   u.kills, u.deaths, u.assists);
            rep.append(sb, size_t(sn));
            append_stats(rep, "DMG_SRC", p, u.dmg_by_source);
            append_stats(rep, "HIT_STAT", p, hit_stats(u));
            append_stats(rep, "ADV_STAT", p, adv_stats(u));
        }
        if (!use_legacy) rep += hexarena_proto::replay_v2_ext_lines(g_mode, g, notice_cursor);
        for (int tm = 0; tm < n_teams; ++tm) {
            char tb[160];
            int tn = std::snprintf(tb, sizeof tb, "TEAM_STAT %d %lld %lld %lld %lld\n",
                                   tm, g.kill_score[tm], g.zone_score[tm], g.hp_item_picks[tm], g.sp_item_picks[tm]);
            rep.append(tb, size_t(tn));
        }
        if (g_mode == hexarena_proto::Mode::Crown) {
            const auto rk = g.crown_ranks();
            rep += "CROWN_RESULT " + std::to_string(g.crown_winner()) + " " + std::to_string(rk[0]) + " " +
                   std::to_string(rk[1]) + " " + std::to_string(rk[2]) + "\n";
        }
        rep += "END";
        for (int tm = 0; tm < n_teams; ++tm) rep += " " + std::to_string(g.score[tm]);
        rep += " " + g.digest() + "\n";
        const std::string e = write_file_atomic(job.replay, rep);
        if (!e.empty()) fatal("写不了回放文件 " + narrow(job.replay) + "：" + e);
    }

    if (out_result) {
        out_result->has_prev = true;
        out_result->prev_score[0] = g.score[0];
        out_result->prev_score[1] = g.score[1];
        out_result->prev_score[2] = g.score[2];
        for (int p = 0; p < 6; ++p) out_result->prev_los[size_t(p)] = g.units[size_t(p)].lo;
    }

    const std::string team_stats = team_stats_json(g);
    if (out_round) *out_round = series_round_json(job, g, mdr, init_los, req_los, team_stats);
    std::string sc_json = "[";
    for (int tm = 0; tm < n_teams; ++tm) sc_json += (tm ? "," : "") + std::to_string(g.score[tm]);
    sc_json += "]";
    std::string sw_json = "[", cand_json = "[";
    for (int tm = 0; tm < n_teams; ++tm) {
        if (tm) { sw_json += ","; cand_json += ","; }
        sw_json += std::to_string(mdr.swapped_slot[tm]);
        cand_json += std::to_string(mdr.candidate_count[tm]);
    }
    sw_json += "]"; cand_json += "]";
    std::string o = "{\"id\":" + std::to_string(job.id) +
                    ",\"mode\":\"" + std::string(hexarena_proto::mode_name(g_mode)) + "\"" +
                    ",\"protocol\":\"" + std::string(use_legacy ? "HEXARENA3V3 2" : "HEXARENA 3") + "\"" +
                    ",\"round_idx\":" + std::to_string(job.hist.round_idx) +
                    ",\"seed\":" + std::to_string(job.seed) +
                    ",\"score\":" + sc_json + ",\"team_stats\":" + team_stats +
                    ",\"steps\":" + std::to_string(g.t) + ",\"digest\":\"" + g.digest() +
                    "\",\"draft\":{\"swapped\":" + sw_json + ",\"candidates\":" + cand_json +
                    "},\"players\":[";
    for (int p = 0; p < 6; ++p) {
        Player& P = *pl[size_t(p)];
        const hexarena::Unit& u = g.units[p];
        const int p_tm = (g_mode == hexarena_proto::Mode::Crown) ? (p / 2) : (p < 3 ? 0 : 1);
        const bool is_swapped = (mdr.swapped_slot[p_tm] == p);
        o += std::string(p ? "," : "") + "{\"name\":" + json_str(job.name[p]) + ",\"path\":" + json_str(narrow(job.path[p])) +
             ",\"init_loadout\":" + loadout_json(init_los[size_t(p)]) + ",\"loadout\":" + loadout_json(u.lo) +
             ",\"swapped\":" + (is_swapped ? "true" : "false") +
             ",\"kills\":" + std::to_string(u.kills) + ",\"deaths\":" + std::to_string(u.deaths) +
             ",\"assists\":" + std::to_string(u.assists) + ",\"dmg_dealt\":" + std::to_string(u.dmg_dealt) +
             ",\"dmg_taken\":" + std::to_string(u.dmg_taken) + ",\"heal_done\":" + std::to_string(u.heal_done) +
             ",\"stun_dealt_t\":" + std::to_string(u.stun_dealt_t) + ",\"slow_dealt_t\":" + std::to_string(u.slow_dealt_t) +
             ",\"dmg_by_source\":" + stats_json(damage_names, u.dmg_by_source) +
             ",\"hit_stats\":" + stats_json(hit_names, hit_stats(u)) + ",\"adv_stats\":" + stats_json(adv_names, adv_stats(u)) +
             ",\"status\":\"" + STATUS_NAME[P.status] + "\",\"dead_step\":" + std::to_string(P.dead_step) +
             ",\"timeouts\":" + std::to_string(P.timeouts) + ",\"invalid\":" + std::to_string(P.invalid) +
             ",\"first_ms\":" + num2(P.first_ms) + ",\"avg_ms\":" + num2(P.counted ? P.sum_ms / P.counted : 0) +
             ",\"max_ms\":" + num2(P.max_ms) + ",\"cpu_total_ms\":" + num2(P.total_cpu_ms) +
             ",\"job_cpu_ms\":" + num2(P.job_cpu_ms) + ",\"sandbox\":" + (P.sandboxed ? "true" : "false") + ",\"faults\":[";
        const size_t nf = P.faults.size() < 20 ? P.faults.size() : 20;
        for (size_t i = 0; i < nf; ++i)
            o += std::string(i ? "," : "") + "[" + std::to_string(P.faults[i].t) + "," + json_str(P.faults[i].kind) + "," +
                 json_str(P.faults[i].detail) + "]";
        o += "],\"faults_total\":" + std::to_string(P.faults.size()) + "}";
    }
    o += "]";
    if (g_mode == hexarena_proto::Mode::Payload) {
        o += ",\"payload\":{\"progress\":" + std::to_string(g.cart_progress) +
             ",\"best\":" + std::to_string(g.cart_best) +
             ",\"finish_tick\":" + std::to_string(g.cart_finished) +
             ",\"mortar_shots\":[" + std::to_string(g.p_m_shots[0]) + "," + std::to_string(g.p_m_shots[1]) + "]" +
             ",\"mortar_warnings\":" + std::to_string(g.m_warn) +
             ",\"sentry_shots\":" + std::to_string(g.sentry_shots) + ",\"custom_shots\":" + std::to_string(g.custom_shots) +
         ",\"cart_tower_hits\":" + std::to_string(g.cart_tower_hits) +
         ",\"cart_tower_damage\":" + std::to_string(g.cart_tower_damage) +
         ",\"sentry_kills\":" + std::to_string(g.sentry_kills) +
         ",\"charged\":" + std::to_string(g.charged) +
         ",\"enhanced_hits\":" + std::to_string(g.enhanced_hits) +
         ",\"enhanced_damage\":" + std::to_string(g.enhanced_damage) +
         ",\"live_redeploys\":" + std::to_string(g.live_redeploys) +
             ",\"turret_ticks\":" + std::to_string(turrets.ticks) + ",\"turret_holds\":" + std::to_string(turrets.holds) +
             ",\"turret_faults\":" + std::to_string(turrets.faults) +
             ",\"mortar_blasts\":" + std::to_string(g.m_blast) + "}";
    } else if (g_mode == hexarena_proto::Mode::Crown) {
        const auto rk = g.crown_ranks();
        o += ",\"crown\":{\"hold\":[" + std::to_string(g.crown_hold[0]) + "," + std::to_string(g.crown_hold[1]) + "," + std::to_string(g.crown_hold[2]) + "]" +
             ",\"mortar_shots\":" + std::to_string(g.m_shots) +
             ",\"mortar_rebuilt\":" + std::to_string(g.m_rebuilt) +
             ",\"winner\":" + std::to_string(g.crown_winner()) +
             ",\"ranks\":[" + std::to_string(rk[0]) + "," + std::to_string(rk[1]) + "," + std::to_string(rk[2]) + "]}";
    }
    if (want_replay) o += ",\"replay\":" + json_str(narrow(job.replay));
    o += "}";
    return o;
}

// -------------------------------------------------------------------- 命令行

struct Args {
    std::vector<std::wstring> w;
    std::vector<std::string> u;
};

Args get_args(int argc, wchar_t** argv) {
    Args a;
    for (int i = 0; i < argc; ++i) {
        a.w.push_back(argv[i]);
        a.u.push_back(narrow(argv[i]));
    }
    return a;
}

namespace map_file {
namespace fs = std::filesystem;

class Reader {
    const std::string& input;
    size_t pos = 0;
public:
    explicit Reader(const std::string& s) : input(s) {
        if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) pos = 3; // UTF-8 BOM
    }
    [[noreturn]] void fail(const std::string& msg) const {
        throw std::runtime_error("第 " + std::to_string(pos + 1) + " 字节：" + msg);
    }
    void skip() {
        while (pos < input.size() && std::string_view(" \t\r\n").find(input[pos]) != std::string_view::npos) ++pos;
    }
    bool take(char c) {
        skip();
        if (pos == input.size() || input[pos] != c) return false;
        ++pos;
        return true;
    }
    void expect(char c) {
        if (!take(c)) fail(std::string("应为 '") + c + "'");
    }
    std::string key() {
        expect('"');
        const size_t start = pos;
        while (pos < input.size() && ((input[pos] >= 'a' && input[pos] <= 'z') || input[pos] == '_')) ++pos;
        const std::string result = input.substr(start, pos - start);
        if (pos == input.size() || input[pos] != '"') fail("地图字段名须使用小写 ASCII 和下划线");
        ++pos;
        return result;
    }
    i64 integer() {
        skip();
        const size_t start = pos;
        if (pos < input.size() && input[pos] == '-') ++pos;
        const size_t digits = pos;
        while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') ++pos;
        if (pos == digits || (input[digits] == '0' && pos > digits + 1)) fail("需要 JSON 整数");
        i64 result = 0;
        if (std::from_chars(input.data() + start, input.data() + pos, result).ec != std::errc{} ||
            result < -100000 || result > 100000) fail("地图数值须在 [-100000, 100000] 内");
        return result;
    }
    std::vector<hexarena::Rect> rectangles() {
        std::vector<hexarena::Rect> result;
        expect('[');
        if (take(']')) return result;
        do {
            if (result.size() >= 256) fail("每类矩形最多 256 个");
            expect('[');
            const i64 x0 = integer(); expect(',');
            const i64 y0 = integer(); expect(',');
            const i64 x1 = integer(); expect(',');
            const i64 y1 = integer(); expect(']');
            result.push_back({x0, y0, x1, y1});
        } while (take(','));
        expect(']');
        return result;
    }
    void finish() {
        skip();
        if (pos != input.size()) fail("地图对象后还有内容");
    }
};

void parse(const std::string& data, hexarena::Config& target) {
    struct Field { const char* key; i64 hexarena::Config::* member; };
    const Field fields[] = {
        {"hex_r", &hexarena::Config::hex_r}, {"hex_h", &hexarena::Config::hex_h},
        {"spawn_r", &hexarena::Config::spawn_r}, {"zone_x", &hexarena::Config::zone_x},
        {"zone_y", &hexarena::Config::zone_y}, {"zone_r", &hexarena::Config::zone_r},
        {"item_r", &hexarena::Config::item_r}, {"hp_item_x", &hexarena::Config::hp_item_x},
        {"hp_item_y", &hexarena::Config::hp_item_y}, {"sp_item_x", &hexarena::Config::sp_item_x},
        {"sp_item_y", &hexarena::Config::sp_item_y},
    };
    std::set<std::string> seen;
    auto cfg = target; // Only map fields are loaded; keep --steps and all rules.
    Reader r(data);
    r.expect('{');
    if (!r.take('}')) {
        do {
            const auto key = r.key();
            if (!seen.insert(key).second) r.fail("字段重复：" + key);
            r.expect(':');
            if (key == "walls") cfg.walls = r.rectangles();
            else if (key == "waters") cfg.waters = r.rectangles();
            else {
                const auto field = std::find_if(std::begin(fields), std::end(fields),
                    [&key](const Field& f) { return key == f.key; });
                if (field == std::end(fields)) r.fail("未知字段：" + key);
                cfg.*(field->member) = r.integer();
            }
        } while (r.take(','));
        r.expect('}');
    }
    r.finish();
    for (const auto& f : fields) if (!seen.count(f.key)) r.fail(std::string("缺少字段：") + f.key);
    for (const char* k : {"walls", "waters"}) if (!seen.count(k)) r.fail(std::string("缺少字段：") + k);
    const hexarena::Config original;
    if (cfg.hex_r != original.hex_r || cfg.hex_h != original.hex_h || cfg.spawn_r != original.spawn_r)
        throw std::runtime_error("当前版本不支持更改场地尺寸或出生区半径");
    if (cfg.hp_item_y != 0 || cfg.sp_item_y != 0)
        throw std::runtime_error("当前选手协议要求道具 Y 坐标为 0");
    auto inside = [&](i64 x, i64 y, i64 margin) {
        return hexarena::NavGrid::inside_hex(cfg, x, y, margin);
    };
    if (cfg.zone_r <= 0 || !inside(cfg.zone_x - 1500, cfg.zone_y, cfg.zone_r) ||
        !inside(cfg.zone_x + 1500, cfg.zone_y, cfg.zone_r))
        throw std::runtime_error("占领区半径无效，或种子偏移后可能越界");
    if (cfg.item_r <= 0 || !inside(cfg.hp_item_x, cfg.hp_item_y, cfg.item_r) ||
        !inside(cfg.sp_item_x, cfg.sp_item_y, cfg.item_r))
        throw std::runtime_error("道具拾取半径无效，或拾取区越界");
    auto validate_rects = [&](const char* key, const std::vector<hexarena::Rect>& rects) {
        for (size_t i = 0; i < rects.size(); ++i) {
            const auto& q = rects[i];
            if (q.x0 >= q.x1 || q.y0 >= q.y1 ||
                !inside(q.x0, q.y0, 0) || !inside(q.x0, q.y1, 0) ||
                !inside(q.x1, q.y0, 0) || !inside(q.x1, q.y1, 0))
                throw std::runtime_error(std::string(key) + "[" + std::to_string(i) + "] 矩形无效或越界");
        }
    };
    validate_rects("walls", cfg.walls);
    validate_rects("waters", cfg.waters);
    target = std::move(cfg);
}

fs::path default_directory() {
    const fs::path source = fs::u8path(__FILE__);
    if (source.is_absolute()) return source.parent_path() / "maps";
    // A relative __FILE__ has no reliable build-directory anchor at runtime.
    // For such builds, deploy the binary alongside arena.cpp and maps/.
#if defined(_WIN32)
    std::wstring exe(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!n || n >= exe.size()) throw std::runtime_error("无法确定裁判程序目录");
    exe.resize(n);
    return fs::path(exe).parent_path() / "maps";
#else
    return fs::read_symlink("/proc/self/exe").parent_path() / "maps";
#endif
}

void load(const std::string& value, hexarena::Config& target) {
    auto path = fs::u8path(value);
    if (!path.has_parent_path() && !path.has_root_path()) {
        if (path.extension().empty()) path += ".json";
        path = default_directory() / path;
    }
    try {
        if (!fs::is_regular_file(path)) throw std::runtime_error("找不到地图文件");
        std::ifstream in(path, std::ios::binary);
        if (!in) throw std::runtime_error("不能打开地图文件");
        constexpr size_t limit = 128 * 1024;
        std::string data(limit + 1, '\0');
        in.read(data.data(), static_cast<std::streamsize>(data.size()));
        if (in.bad() || (!in && !in.eof())) throw std::runtime_error("地图文件读取失败");
        data.resize(static_cast<size_t>(in.gcount()));
        if (data.size() > limit) throw std::runtime_error("地图文件不能超过 128 KiB");
        parse(data, target);
    } catch (const std::exception& e) {
        throw std::runtime_error(path.u8string() + "：" + e.what());
    }
}
} // namespace map_file

bool common_opt(const Args& a, size_t& i) {
    static bool map_loaded = false;
    const std::string& k = a.u[i];
    if (k == "--legacy-proto") { g_legacy_proto = true; return true; }
    if (i + 1 >= a.u.size()) return false;
    const std::string& v = a.u[i + 1];
    if (k == "--mode") {
        if (!hexarena_proto::parse_mode(v, g_mode)) fatal("--mode 只能是 classic / payload / crown");
    } else if (k == "--variant") {
        g_payload_variant = std::atoi(v.c_str());
    } else if (k == "--mirror") {
        g_payload_mirror = std::atoi(v.c_str()) != 0;
    } else if (k == "--gate") {
        g_crown_gate = std::atoi(v.c_str());
    } else if (k == "--traits") {
        g_crown_traits = std::atoi(v.c_str());
    } else if (k == "--map") {
        if (map_loaded) fatal("--map 只能指定一次");
        if (v.empty() || v.rfind("--", 0) == 0) fatal("--map 缺少地图名或路径");
        g_map_arg = v;
        map_loaded = true;
    } else if (k == "--step-ms") g_lim.step_ms = std::atof(v.c_str());
    else if (k == "--first-ms") g_lim.first_ms = std::atof(v.c_str());
    else if (k == "--wall-ms") g_lim.wall_ms = std::atof(v.c_str());
    else if (k == "--first-wall-ms") g_lim.first_wall_ms = std::atof(v.c_str());
    else if (k == "--max-timeouts") g_lim.max_timeouts = std::atoi(v.c_str());
    else if (k == "--mem-mb") g_lim.mem_mb = std::atoll(v.c_str());
    else if (k == "--max-procs") g_lim.max_procs = std::atoi(v.c_str());
    else if (k == "--steps") { g_has_custom_steps = true; g_custom_steps = std::atoll(v.c_str()); }
    else if (k == "--sandbox") {
        if (v == "appcontainer") g_lim.sandbox = true;
        else if (v == "none") g_lim.sandbox = false;
        else fatal("--sandbox 只能是 appcontainer 或 none");
    } else if (k == "--stderr-dir") g_stderr_dir = a.w[i + 1];
    else if (k == "--replay-dir") g_replay_dir = a.w[i + 1];
    else return false;
    ++i;
    return true;
}

int usage() {
    std::fprintf(stderr,
                 "用法：\n"
                 "  arena play <A1.exe> <A2.exe> <A3.exe> <B1.exe> <B2.exe> <B3.exe> [--seed S] [--names a,b,c,d,e,f]\n"
                 "             [--replay 文件] [--json 文件] [--map 地图名或路径] [共同选项]\n"
                 "  arena batch [--workers K] [--replay-dir 目录] [--map 地图名或路径] [共同选项] < 任务\n"
                 "  arena calib\n");
    return 2;
}

std::wstring abs_path(const std::wstring& p) {
    wchar_t buf[4096];
    const DWORD n = GetFullPathNameW(p.c_str(), 4096, buf, nullptr);
    if (n == 0 || n >= 4096) return p;
    return buf;
}

constexpr DWORD PROBE_EXIT = 77;

std::string probe_box_root(const std::wstring& root) {
    if (!CreateDirectoryW(root.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return sandbox_error("CreateDirectoryW 沙箱根目录", GetLastError());
    wchar_t self[4096];
    const DWORD n = GetModuleFileNameW(nullptr, self, 4096);
    if (n == 0 || n >= 4096) return sandbox_error("GetModuleFileNameW arena.exe", n ? ERROR_INSUFFICIENT_BUFFER : GetLastError());
    const std::wstring saved = g_box_root;
    g_box_root = root;
    Box box;
    bool missing = false;
    std::string res = box.create(self, missing);
    if (res.empty()) {
        SECURITY_CAPABILITIES caps{};
        caps.AppContainerSid = box.sid;
        SIZE_T sz = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &sz);
        std::vector<char> buf(sz);
        auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
        if (!InitializeProcThreadAttributeList(attrs, 1, 0, &sz)) {
            res = sandbox_error("InitializeProcThreadAttributeList", GetLastError());
        } else if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                               &caps, sizeof caps, nullptr, nullptr)) {
            const DWORD error = GetLastError();
            DeleteProcThreadAttributeList(attrs);
            res = sandbox_error("UpdateProcThreadAttribute SECURITY_CAPABILITIES", error);
        } else {
            STARTUPINFOEXW si{};
            si.StartupInfo.cb = sizeof si;
            si.lpAttributeList = attrs;
            PROCESS_INFORMATION pi{};
            std::wstring cmd = L"\"" + box.exe + L"\" __probe";
            std::vector<wchar_t> env = minimal_env();
            const BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE,
                                           EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                           env.data(), box.dir.c_str(), &si.StartupInfo, &pi);
            const DWORD ce = GetLastError();
            DeleteProcThreadAttributeList(attrs);
            if (!ok) res = sandbox_error("CreateProcessW 沙箱试运行", ce);
            else {
                const DWORD wait = WaitForSingleObject(pi.hProcess, 10000);
                if (wait != WAIT_OBJECT_0) {
                    const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
                    TerminateProcess(pi.hProcess, 1);
                    WaitForSingleObject(pi.hProcess, 2000);
                    res = sandbox_error("WaitForSingleObject 沙箱试运行", error);
                } else {
                    DWORD code = 0;
                    if (!GetExitCodeProcess(pi.hProcess, &code))
                        res = sandbox_error("GetExitCodeProcess 沙箱试运行", GetLastError());
                    else if (code != PROBE_EXIT)
                        res = sandbox_error("沙箱试运行退出码异常", code, "进程退出码");
                }
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }
    box.destroy();
    g_box_root = saved;
    return res;
}

void setup_common() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (!g_lim.sandbox) return;
    load_sandbox_api();
    auto with_slash = [](std::wstring r) {
        if (!r.empty() && r.back() != L'\\' && r.back() != L'/') r += L'\\';
        return r;
    };
    std::vector<std::wstring> cands;
    wchar_t v[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"HEXARENA_BOX_ROOT", v, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        cands.push_back(with_slash(abs_path(v)));
    } else {
        wchar_t self[4096];
        n = GetModuleFileNameW(nullptr, self, 4096);
        if (n > 0 && n < 4096) {
            std::wstring d = self;
            const size_t cut = d.find_last_of(L"\\/");
            if (cut != std::wstring::npos) cands.push_back(d.substr(0, cut + 1) + L"_hexarena_box\\");
        }
    }
    std::string why;
    for (const auto& c : cands) {
        const std::string e = probe_box_root(c);
        if (e.empty()) {
            g_box_root = c;
            cleanup_stale_boxes();
            return;
        }
        why += " " + narrow(c) + ": " + e;
        RemoveDirectoryW(c.c_str());
    }
    fatal("沙箱目录不可用：" + why);
}

void initialize_mode_config() {
    try {
        if (g_mode == hexarena_proto::Mode::Classic) {
            if (!g_map_arg.empty()) map_file::load(g_map_arg, g_cfg);
        } else if (g_mode == hexarena_proto::Mode::Payload) {
            std::string pmap = g_map_arg;
            if (!pmap.empty() && !std::filesystem::is_regular_file(std::filesystem::u8path(pmap))) {
                const std::string fname = pmap.size() > 5 && pmap.substr(pmap.size() - 5) == ".json" ? pmap : (pmap + ".json");
                for (const auto& cand : {
                         std::filesystem::u8path("maps/payload") / fname,
                         std::filesystem::u8path("maps") / fname,
                         std::filesystem::u8path("maps") / ("payload-" + fname),
                         map_file::default_directory() / "payload" / fname,
                         map_file::default_directory() / fname,
                         map_file::default_directory() / ("payload-" + fname),
                     }) {
                    if (std::filesystem::is_regular_file(cand)) { pmap = cand.u8string(); break; }
                }
            }
            g_cfg = hexarena_proto::build_payload_config(g_payload_variant, g_payload_mirror, pmap);
        } else {
            std::string cmap = g_map_arg;
            if (!cmap.empty() && !std::filesystem::is_regular_file(std::filesystem::u8path(cmap))) {
                const std::string fname = cmap.size() > 4 && cmap.substr(cmap.size() - 4) == ".map" ? cmap : (cmap + ".map");
                for (const auto& cand : {
                         std::filesystem::u8path("maps/crown") / fname,
                         std::filesystem::u8path("maps") / fname,
                         map_file::default_directory() / "crown" / fname,
                         map_file::default_directory() / fname,
                     }) {
                    if (std::filesystem::is_regular_file(cand)) { cmap = cand.u8string(); break; }
                }
            }
            g_cfg = hexarena_proto::build_crown_config(cmap, g_crown_gate, g_crown_traits, g_has_custom_steps ? g_custom_steps : 3000);
        }
        if (g_has_custom_steps) g_cfg.steps = g_custom_steps;
    } catch (const std::exception& e) {
        fatal(std::string("初始化模式配置失败：") + e.what());
    }
}

int cmd_play(const Args& a) {
    Job job;
    std::vector<std::wstring> exes;
    std::wstring json_path;
    std::string names;
    for (size_t i = 2; i < a.u.size(); ++i) {
        const std::string& k = a.u[i];
        if (common_opt(a, i)) continue;
        if (k == "--seed" && i + 1 < a.u.size()) job.seed = std::strtoull(a.u[++i].c_str(), nullptr, 10);
        else if (k == "--names" && i + 1 < a.u.size()) names = a.u[++i];
        else if (k == "--replay" && i + 1 < a.u.size()) job.replay = a.w[++i];
        else if (k == "--json" && i + 1 < a.u.size()) json_path = a.w[++i];
        else if (k.rfind("--", 0) == 0) return usage();
        else exes.push_back(a.w[i]);
    }
    const size_t expected_exes = size_t(hexarena_proto::mode_active_seats(g_mode));
    if (g_mode == hexarena_proto::Mode::Payload) {
        if (exes.size() == 6) {
            job.payload_two_half = true;
        } else if (exes.size() == 5) {
            job.payload_two_half = false;
        } else {
            std::fprintf(stderr, "模式 payload 需要 6 个 bot 可执行文件（完整攻防两半场，或 5 个用于单半场调试），实际收到 %zu 个\n", exes.size());
            return usage();
        }
    } else if (exes.size() != expected_exes) {
        std::fprintf(stderr, "模式 %s 需要 %zu 个 bot 可执行文件，实际收到 %zu 个\n",
                     hexarena_proto::mode_name(g_mode), expected_exes, exes.size());
        return usage();
    }
    initialize_mode_config();
    std::vector<std::string> nm;
    {
        size_t s = 0;
        while (!names.empty()) {
            const size_t e = names.find(',', s);
            nm.push_back(names.substr(s, e == std::string::npos ? std::string::npos : e - s));
            if (e == std::string::npos) break;
            s = e + 1;
        }
    }
    for (int p = 0; p < 6; ++p) {
        if (!job.payload_two_half && !hexarena_proto::slot_active(g_mode, p)) {
            job.name[p] = "DISABLED";
            continue;
        }
        job.path[p] = abs_path(exes[size_t(p)]);
        if (size_t(p) < nm.size() && !nm[size_t(p)].empty()) job.name[p] = nm[size_t(p)];
        else {
            std::wstring s = exes[size_t(p)];
            const size_t c = s.find_last_of(L"\\/");
            if (c != std::wstring::npos) s = s.substr(c + 1);
            job.name[p] = narrow(s);
        }
        for (char& c : job.name[p]) if (c == ' ' || c == '\t') c = '_';
    }
    if (!g_stderr_dir.empty()) CreateDirectoryW(g_stderr_dir.c_str(), nullptr);
    setup_common();
    const std::string res = play_game(job);
    if (!json_path.empty()) {
        const std::string e = write_file_atomic(json_path, res + "\n");
        if (!e.empty()) fatal("写不了结果文件：" + e);
    } else {
        emit(res);
    }
    return 0;
}

int cmd_batch(const Args& a) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int workers = int(si.dwNumberOfProcessors) / 2;
    if (workers < 1) workers = 1;
    for (size_t i = 2; i < a.u.size(); ++i) {
        if (common_opt(a, i)) continue;
        if (a.u[i] == "--workers" && i + 1 < a.u.size()) workers = std::atoi(a.u[++i].c_str());
        else return usage();
    }
    if (workers < 1) workers = 1;
    initialize_mode_config();
    if (workers > 64) workers = 64;
    struct Bot { std::string name; std::wstring path; std::wstring cmdline; };
    struct WorkUnit {
        std::vector<Job> seq;
    };
    std::vector<Bot> bots;
    std::vector<WorkUnit> units;
    char buf[8192];
    while (std::fgets(buf, sizeof buf, stdin)) {
        std::string l(buf);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        if (l.rfind("BOT ", 0) == 0) {
            std::istringstream line(l.substr(4));
            int idx = 0;
            std::string name, path;
            if (!(line >> idx >> std::quoted(name)) || idx < 0 || name.empty() ||
                !std::getline(line >> std::ws, path) || path.empty())
                fatal("BOT 行读不懂");
            if (int(bots.size()) <= idx) bots.resize(size_t(idx) + 1);
            bots[size_t(idx)] = {utf8_fix(name), abs_path(widen(path)), L""};
        } else if (l.rfind("BOTCMD ", 0) == 0) {
            int idx = 0, off = 0;
            char name[512];
            if (std::sscanf(l.c_str(), "BOTCMD %d %511s %n", &idx, name, &off) < 2 || off == 0 || idx < 0)
                fatal("BOTCMD 行读不懂");
            if (int(bots.size()) <= idx) bots.resize(size_t(idx) + 1);
            const std::wstring c = widen(l.substr(size_t(off)));
            bots[size_t(idx)] = {utf8_fix(name), c, c};
        } else if (l.rfind("GAME ", 0) == 0) {
            Job j;
            int b[6];
            if (std::sscanf(l.c_str(), "GAME %d %llu %d %d %d %d %d %d", &j.id, &j.seed,
                            &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 8)
                fatal("GAME 行读不懂：" + safe_raw(l, 200));
            for (int p = 0; p < 6; ++p) {
                if (b[p] < 0 || b[p] >= int(bots.size()) || bots[size_t(b[p])].path.empty())
                    fatal("GAME 行 bot 编号不对");
                j.path[p] = bots[size_t(b[p])].path;
                j.cmdline[p] = bots[size_t(b[p])].cmdline;
                j.name[p] = bots[size_t(b[p])].name;
            }
            if (g_mode == hexarena_proto::Mode::Payload) j.payload_two_half = true;
            if (!g_replay_dir.empty()) j.replay = g_replay_dir + L"\\g" + std::to_wstring(j.id) + L".txt";
            WorkUnit wu;
            wu.seq.push_back(std::move(j));
            units.push_back(std::move(wu));
        } else if (l.rfind("SERIES ", 0) == 0) {
            std::istringstream iss(l.substr(7));
            int start_gid = 0, n_games = 0, swap_flag = 0;
            int b[6];
            if (!(iss >> start_gid >> n_games >> swap_flag >> b[0] >> b[1] >> b[2] >> b[3] >> b[4] >> b[5]) ||
                n_games < 1 || n_games > 100 || (swap_flag != 0 && swap_flag != 1)) {
                fatal("SERIES 行读不懂：" + safe_raw(l, 200));
            }
            for (int p = 0; p < 6; ++p) {
                if (b[p] < 0 || b[p] >= int(bots.size()) || bots[size_t(b[p])].path.empty())
                    fatal("SERIES 行 bot 编号不对");
            }
            std::vector<unsigned long long> seeds;
            unsigned long long sd = 0;
            while (iss >> sd) seeds.push_back(sd);
            if (int(seeds.size()) != n_games) fatal("SERIES 行种子数量不匹配");
            WorkUnit wu;
            for (int k = 0; k < n_games; ++k) {
                Job j;
                j.id = start_gid + k;
                j.series_id = start_gid;
                j.n_games = n_games;
                j.swap_sides = swap_flag != 0;
                j.sides_swapped = (g_mode != hexarena_proto::Mode::Crown) && j.swap_sides && k % 2 == 1;
                j.crown_rot = (g_mode == hexarena_proto::Mode::Crown && j.swap_sides) ? (k % 3) : 0;
                j.seed = seeds[size_t(k)];
                j.hist.round_idx = k;
                for (int p = 0; p < 6; ++p) {
                    const int src_slot = (g_mode == hexarena_proto::Mode::Crown)
                        ? ((p - 2 * j.crown_rot + 6) % 6)
                        : (j.sides_swapped ? (p + 3) % 6 : p);
                    const int bi = b[src_slot];
                    j.path[p] = bots[size_t(bi)].path;
                    j.cmdline[p] = bots[size_t(bi)].cmdline;
                    j.name[p] = bots[size_t(bi)].name;
                }
                if (g_mode == hexarena_proto::Mode::Payload) j.payload_two_half = true;
            if (!g_replay_dir.empty()) j.replay = g_replay_dir + L"\\g" + std::to_wstring(j.id) + L".txt";
                wu.seq.push_back(std::move(j));
            }
            units.push_back(std::move(wu));
        } else if (!l.empty() && l[0] != '#') {
            fatal("任务行读不懂");
        }
    }
    if (!g_replay_dir.empty()) CreateDirectoryW(g_replay_dir.c_str(), nullptr);
    if (!g_stderr_dir.empty()) CreateDirectoryW(g_stderr_dir.c_str(), nullptr);
    setup_common();
    std::atomic<size_t> next{0};
    std::vector<std::thread> th;
    for (int w = 0; w < workers; ++w)
        th.emplace_back([&] {
            for (;;) {
                const size_t i = next.fetch_add(1);
                if (i >= units.size()) break;
                WorkUnit& wu = units[i];
                hexarena::SeriesHistory prev;
                const bool want_manifest = wu.seq.front().n_games > 0 && !g_replay_dir.empty();
                std::vector<std::string> rounds;
                i64 series_score[3]{};
                const int n_teams = g_mode == hexarena_proto::Mode::Crown ? 3 : 2;
                for (size_t k = 0; k < wu.seq.size(); ++k) {
                    Job j = wu.seq[k];
                    if (g_mode == hexarena_proto::Mode::Crown) {
                        const int shift = k > 0 ? ((j.crown_rot - wu.seq[k - 1].crown_rot + 3) % 3) : 0;
                        j.hist = hexarena::series_history_for_crown_round(prev, j.hist.round_idx, shift);
                    } else {
                        const bool changed = k > 0 && j.sides_swapped != wu.seq[k - 1].sides_swapped;
                        j.hist = hexarena::series_history_for_round(prev, j.hist.round_idx, changed);
                    }
                    if (want_manifest) rounds.emplace_back();
                    std::string result = play_game(j, &prev, want_manifest ? &rounds.back() : nullptr);
                    if (want_manifest) {
                        if (g_mode == hexarena_proto::Mode::Crown) {
                            for (int tm = 0; tm < 3; ++tm) {
                                series_score[tm] += prev.prev_score[(tm + j.crown_rot) % 3];
                            }
                        } else {
                            series_score[0] += prev.prev_score[j.sides_swapped ? 1 : 0];
                            series_score[1] += prev.prev_score[j.sides_swapped ? 0 : 1];
                        }
                        if (k + 1 == wu.seq.size()) write_series_manifest(wu.seq.front(), series_score, rounds, n_teams);
                    }
                    emit(result);
                }
            }
        });
    for (auto& t : th) t.join();
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const Args a = get_args(argc, argv);
    if (a.u.size() < 2) return usage();
    const std::string cmd = a.u[1];
    if (cmd == "__probe") return int(PROBE_EXIT);
    if (cmd == "calib") {
        std::printf("%.0f\n", measure_per_ms());
        return 0;
    }
    if (cmd == "play" || cmd == "batch") {
        g_per_ms = measure_per_ms();
        return cmd == "play" ? cmd_play(a) : cmd_batch(a);
    }
    return usage();
}
