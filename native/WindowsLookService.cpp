#include <userenv.h>
#pragma comment(lib, "userenv.lib")
#include <windows.h>
#include <wtsapi32.h>
#include <dpapi.h>
#include <sddl.h>
#include <string>
#include <vector>
#include <fstream>
#include <atomic>

#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

static SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
static HANDLE g_stopEvent = nullptr;
static std::atomic<ULONGLONG> g_lastVerifiedTick{ 0 };
static constexpr ULONGLONG TWENTY_FOUR_HOURS_MS = 24ULL * 60ULL * 60ULL * 1000ULL;
static const wchar_t* VAULT_PATH = L"C:\\ProgramData\\WindowsLook\\vault.bin";
static const wchar_t* WORKER_PATH = L"C:\\Program Files\\WindowsLook\\windowslook_ml.exe";

static void LogSvc(const std::string& msg) {
    std::ofstream lf("C:\\ProgramData\\WindowsLook\\service.log", std::ios::app);
    lf << msg << "\n";
}

static bool CreateSystemOnlySecurityAttributes(SECURITY_ATTRIBUTES& sa, PSECURITY_DESCRIPTOR& pSD) {
    const wchar_t* sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &pSD, nullptr)) {
        return false;
    }
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = pSD;
    sa.bInheritHandle = FALSE;
    return true;
}

static bool SaveVaultSystemScope(const std::wstring& payload) {
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<wchar_t*>(payload.data()));
    inBlob.cbData = static_cast<DWORD>(payload.size() * sizeof(wchar_t));

    DATA_BLOB outBlob{};
    if (!CryptProtectData(&inBlob, L"WindowsLookVault", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }

    std::ofstream ofs(VAULT_PATH, std::ios::binary | std::ios::trunc);
    bool ok = false;
    if (ofs.is_open()) {
        ofs.write(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
        ok = ofs.good();
    }
    LocalFree(outBlob.pbData);
    return ok;
}

static bool LoadVaultSystemScope(std::wstring& outPayload) {
    std::ifstream ifs(VAULT_PATH, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    std::streamsize size = ifs.tellg();
    if (size <= 0) return false;
    ifs.seekg(0, std::ios::beg);

    std::vector<BYTE> cipher(static_cast<size_t>(size));
    if (!ifs.read(reinterpret_cast<char*>(cipher.data()), size)) return false;

    DATA_BLOB inBlob{};
    inBlob.pbData = cipher.data();
    inBlob.cbData = static_cast<DWORD>(cipher.size());

    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }

    outPayload.assign(reinterpret_cast<wchar_t*>(outBlob.pbData), outBlob.cbData / sizeof(wchar_t));
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
}

static bool RunWorkerInActiveWinlogonSession() {
    DWORD sessionId = WTSGetActiveConsoleSessionId();
    if (sessionId == 0xFFFFFFFF) return false;

    HANDLE hProcessToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_QUERY, &hProcessToken)) {
        return false;
    }

    HANDLE hSessionToken = nullptr;
    BOOL dupOk = DuplicateTokenEx(
        hProcessToken,
        MAXIMUM_ALLOWED,
        nullptr,
        SecurityImpersonation,
        TokenPrimary,
        &hSessionToken
    );
    CloseHandle(hProcessToken);
    if (!dupOk) return false;

    if (!SetTokenInformation(hSessionToken, TokenSessionId, &sessionId, sizeof(sessionId))) {
        CloseHandle(hSessionToken);
        return false;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = const_cast<LPWSTR>(L"winsta0\\winlogon");
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::wstring cmdLine = L"\"C:\\Program Files\\WindowsLook\\windowslook_ml.exe\" --verify-once";

    LPVOID pEnv = nullptr;
    CreateEnvironmentBlock(&pEnv, hSessionToken, FALSE);

    BOOL created = CreateProcessAsUserW(
        hSessionToken,
        WORKER_PATH,
        const_cast<LPWSTR>(cmdLine.c_str()),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
        pEnv,
        L"C:\\Program Files\\WindowsLook",
        &si,
        &pi
    );
    DWORD err = GetLastError();
    if (pEnv) DestroyEnvironmentBlock(pEnv);
    CloseHandle(hSessionToken);
    if (!created) {
        LogSvc("CreateProcessAsUserW failed err=" + std::to_string(err) + " session=" + std::to_string(sessionId));
        return false;
    }
    LogSvc("Spawned windowslook_ml.exe in session=" + std::to_string(sessionId));

    DWORD waitRes = WaitForSingleObject(pi.hProcess, 16000);
    DWORD exitCode = 1;
    if (waitRes == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exitCode);
        LogSvc("Worker exited cleanly exitCode=" + std::to_string(exitCode));
    } else {
        LogSvc("Worker timed out waitRes=" + std::to_string(waitRes) + " terminating");
        TerminateProcess(pi.hProcess, 1);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (exitCode == 0);
}

static bool RunWorkerInActiveDesktopSession(const wchar_t* arg) {
    DWORD sessionId = WTSGetActiveConsoleSessionId();
    if (sessionId == 0xFFFFFFFF) return false;

    HANDLE hProcessToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_QUERY, &hProcessToken)) return false;

    HANDLE hSessionToken = nullptr;
    BOOL dupOk = DuplicateTokenEx(hProcessToken, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &hSessionToken);
    CloseHandle(hProcessToken);
    if (!dupOk) return false;

    if (!SetTokenInformation(hSessionToken, TokenSessionId, &sessionId, sizeof(sessionId))) {
        CloseHandle(hSessionToken);
        return false;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = const_cast<LPWSTR>(L"winsta0\\default");

    PROCESS_INFORMATION pi{};
    std::wstring cmdLine = (std::wstring(L"\"C:\\Program Files\\WindowsLook\\windowslook_ml.exe\" ") + arg);

    BOOL created = CreateProcessAsUserW(
        hSessionToken, WORKER_PATH, const_cast<LPWSTR>(cmdLine.c_str()), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr, L"C:\\Program Files\\WindowsLook", &si, &pi
    );
    CloseHandle(hSessionToken);
    if (!created) return false;

    WaitForSingleObject(pi.hProcess, wcscmp(arg, L"enroll") == 0 ? 180000 : 20000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (exitCode == 0);
}

static DWORD WINAPI EnrollPipeThread(LPVOID) {
    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR pSD = nullptr;
    if (!CreateSystemOnlySecurityAttributes(sa, pSD)) return 1;

    while (WaitForSingleObject(g_stopEvent, 0) == WAIT_TIMEOUT) {
        HANDLE hPipe = CreateNamedPipeW(
            L"\\\\.\\pipe\\WindowsLookEnrollPipe",
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            4, 4096, 4096, 0, &sa
        );
        if (hPipe == INVALID_HANDLE_VALUE) {
            Sleep(500);
            continue;
        }

        if (ConnectNamedPipe(hPipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            std::vector<wchar_t> buf(2048, L'\0');
            DWORD readBytes = 0;
            if (ReadFile(hPipe, buf.data(), static_cast<DWORD>((buf.size() - 1) * sizeof(wchar_t)), &readBytes, nullptr) && readBytes > 0) {
                std::wstring payload(buf.data(), readBytes / sizeof(wchar_t));
                if (payload == L"STATUS") {
                    bool hasVault = (GetFileAttributesW(VAULT_PATH) != INVALID_FILE_ATTRIBUTES);
                    const wchar_t* sysProf = L"C:\\Windows\\System32\\config\\systemprofile\\AppData\\Local\\WindowsLook\\mobilefacenet-v2.dpapi";
                    bool hasFace = (GetFileAttributesW(sysProf) != INVALID_FILE_ATTRIBUTES);
                    ULONGLONG lastTick = g_lastVerifiedTick.load();
                    ULONGLONG nowTick = GetTickCount64();
                    ULONGLONG remMs = (lastTick != 0 && (nowTick - lastTick) < TWENTY_FOUR_HOURS_MS)
                        ? (TWENTY_FOUR_HOURS_MS - (nowTick - lastTick)) : 0;
                    std::wstring st = L"STATUS|" + std::to_wstring(hasFace ? 1 : 0) + L"|" +
                                      std::to_wstring(hasVault ? 1 : 0) + L"|" + std::to_wstring(remMs / 60000ULL);
                    DWORD written = 0;
                    WriteFile(hPipe, st.data(), static_cast<DWORD>(st.size() * sizeof(wchar_t)), &written, nullptr);
                } else if (payload == L"CLEAR_ALL") {
                    DeleteFileW(VAULT_PATH);
                    DeleteFileW(L"C:\\Windows\\System32\\config\\systemprofile\\AppData\\Local\\WindowsLook\\mobilefacenet-v2.dpapi");
                    g_lastVerifiedTick.store(0);
                    const wchar_t* reply = L"CLEARED";
                    DWORD written = 0;
                    WriteFile(hPipe, reply, static_cast<DWORD>(wcslen(reply) * sizeof(wchar_t)), &written, nullptr);
                } else if (payload == L"ENROLL_FACE") {
                    bool ok = RunWorkerInActiveDesktopSession(L"enroll");
                    const wchar_t* reply = ok ? L"FACE_SAVED" : L"FACE_ERR";
                    DWORD written = 0;
                    WriteFile(hPipe, reply, static_cast<DWORD>(wcslen(reply) * sizeof(wchar_t)), &written, nullptr);
                } else if (payload == L"MATCH_FACE") {
                    bool ok = RunWorkerInActiveDesktopSession(L"match");
                    const wchar_t* reply = ok ? L"MATCH_OK" : L"MATCH_ERR";
                    DWORD written = 0;
                    WriteFile(hPipe, reply, static_cast<DWORD>(wcslen(reply) * sizeof(wchar_t)), &written, nullptr);
                } else if (payload.rfind(L"ENROLL|", 0) == 0) {
                    std::wstring creds = payload.substr(7);
                    bool saved = SaveVaultSystemScope(creds);
                    if (saved) {
                        g_lastVerifiedTick.store(GetTickCount64());
                    }
                    const wchar_t* reply = saved ? L"SAVED" : L"ERR";
                    DWORD written = 0;
                    WriteFile(hPipe, reply, static_cast<DWORD>(wcslen(reply) * sizeof(wchar_t)), &written, nullptr);
                    if (!creds.empty()) SecureZeroMemory(&creds[0], creds.size() * sizeof(wchar_t));
                }
            }
            SecureZeroMemory(buf.data(), buf.size() * sizeof(wchar_t));
            FlushFileBuffers(hPipe);
            DisconnectNamedPipe(hPipe);
        }
        CloseHandle(hPipe);
    }
    LocalFree(pSD);
    return 0;
}

static DWORD WINAPI AuthPipeThread(LPVOID) {
    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR pSD = nullptr;
    if (!CreateSystemOnlySecurityAttributes(sa, pSD)) return 1;

    while (WaitForSingleObject(g_stopEvent, 0) == WAIT_TIMEOUT) {
        HANDLE hPipe = CreateNamedPipeW(
            L"\\\\.\\pipe\\WindowsLookAuthPipe",
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            4, 4096, 4096, 0, &sa
        );
        if (hPipe == INVALID_HANDLE_VALUE) {
            Sleep(500);
            continue;
        }

        if (ConnectNamedPipe(hPipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            std::vector<char> req(64, '\0');
            DWORD readBytes = 0;
            if (ReadFile(hPipe, req.data(), static_cast<DWORD>(req.size() - 1), &readBytes, nullptr) && readBytes > 0) {
                ULONGLONG lastTick = g_lastVerifiedTick.load();
                ULONGLONG nowTick = GetTickCount64();

                std::wstring reply = L"FAIL";
                if (GetFileAttributesW(L"C:\\ProgramData\\WindowsLook\\disabled.flag") != INVALID_FILE_ATTRIBUTES) {
                    reply = L"DISABLED";
                } else if (lastTick == 0 || (nowTick - lastTick) > TWENTY_FOUR_HOURS_MS) {
                    reply = L"EXPIRED";
                } else if (RunWorkerInActiveWinlogonSession()) {
                    std::wstring creds;
                    if (LoadVaultSystemScope(creds)) {
                        reply = L"OK|" + creds;
                        if (!creds.empty()) SecureZeroMemory(&creds[0], creds.size() * sizeof(wchar_t));
                    }
                }

                DWORD written = 0;
                WriteFile(hPipe, reply.data(), static_cast<DWORD>(reply.size() * sizeof(wchar_t)), &written, nullptr);
                if (!reply.empty()) SecureZeroMemory(&reply[0], reply.size() * sizeof(wchar_t));
            }
            FlushFileBuffers(hPipe);
            DisconnectNamedPipe(hPipe);
        }
        CloseHandle(hPipe);
    }
    LocalFree(pSD);
    return 0;
}

static void SetServiceState(DWORD state) {
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwControlsAccepted = (state == SERVICE_RUNNING) ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SESSIONCHANGE) : 0;
    SetServiceStatus(g_statusHandle, &status);
}

static void RefreshVaultTimestamp() {
    g_lastVerifiedTick.store(GetTickCount64());
    HANDLE hFile = CreateFileW(VAULT_PATH, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        SetFileTime(hFile, nullptr, nullptr, &ft);
        CloseHandle(hFile);
    }
}
static DWORD WINAPI ServiceCtrlHandlerEx(DWORD control, DWORD eventType, LPVOID, LPVOID) {
    if (control == SERVICE_CONTROL_STOP) {
        SetServiceState(SERVICE_STOP_PENDING);
        SetEvent(g_stopEvent);
        return NO_ERROR;
    }
    if (control == SERVICE_CONTROL_SESSIONCHANGE && (eventType == WTS_SESSION_LOGON || eventType == WTS_SESSION_UNLOCK)) {
        RefreshVaultTimestamp();
        LogSvc("Refreshed 24h verification window on session event=" + std::to_string(eventType));
    }
    return NO_ERROR;
}

static void WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_statusHandle = RegisterServiceCtrlHandlerExW(L"WindowsLookService", ServiceCtrlHandlerEx, nullptr);
    if (!g_statusHandle) return;

    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(VAULT_PATH, GetFileExInfoStandard, &fad)) {
        FILETIME nowFt{};
        GetSystemTimeAsFileTime(&nowFt);
        ULARGE_INTEGER uVault{}, uNow{};
        uVault.LowPart = fad.ftLastWriteTime.dwLowDateTime; uVault.HighPart = fad.ftLastWriteTime.dwHighDateTime;
        uNow.LowPart = nowFt.dwLowDateTime; uNow.HighPart = nowFt.dwHighDateTime;
        ULONGLONG elapsedMs = (uNow.QuadPart - uVault.QuadPart) / 10000ULL;
        if (elapsedMs < TWENTY_FOUR_HOURS_MS) {
            g_lastVerifiedTick.store(GetTickCount64() - elapsedMs);
            LogSvc("Restored 24h window from vault.bin");
        }
    }

    SetServiceState(SERVICE_RUNNING);

    HANDLE hEnroll = CreateThread(nullptr, 0, EnrollPipeThread, nullptr, 0, nullptr);
    HANDLE hAuth = CreateThread(nullptr, 0, AuthPipeThread, nullptr, 0, nullptr);

    WaitForSingleObject(g_stopEvent, INFINITE);

    HANDLE hWake1 = CreateFileW(L"\\\\.\\pipe\\WindowsLookEnrollPipe", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hWake1 != INVALID_HANDLE_VALUE) CloseHandle(hWake1);
    HANDLE hWake2 = CreateFileW(L"\\\\.\\pipe\\WindowsLookAuthPipe", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hWake2 != INVALID_HANDLE_VALUE) CloseHandle(hWake2);

    std::vector<HANDLE> hWait = { hEnroll, hAuth };
    WaitForMultipleObjects(2, hWait.data(), TRUE, 3000);
    CloseHandle(hEnroll);
    CloseHandle(hAuth);
    CloseHandle(g_stopEvent);

    SetServiceState(SERVICE_STOPPED);
}

int wmain() {
    std::vector<SERVICE_TABLE_ENTRYW> table = {
        { const_cast<LPWSTR>(L"WindowsLookService"), ServiceMain },
        { nullptr, nullptr }
    };
    StartServiceCtrlDispatcherW(table.data());
    return 0;
}









