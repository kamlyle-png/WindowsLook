#include <string>
#include <vector>
#include "WindowsLookCredential.h"
#include "guid.h"
#include <shlwapi.h>
#include <objidl.h>
#include <gdiplus.h>

#pragma comment(lib, "gdiplus.lib")

typedef ICredentialProviderCredential2* Cred2Ptr;
typedef std::vector<wchar_t> WCharBuf;
typedef BYTE* BytePtr;
typedef KERB_INTERACTIVE_UNLOCK_LOGON* KerbUnlockPtr;

extern void DllAddRef();
extern void DllRelease();

enum WINDOWSLOOK_FIELD_ID {
    GFI_TILEIMAGE = 0,
    GFI_LABEL = 1,
    GFI_STATUS = 2,
    GFI_NUM_FIELDS = 3
};

static void WipeWString(std::wstring& s) {
    if (!s.empty()) {
        SecureZeroMemory(&s.front(), s.size() * sizeof(wchar_t));
        s.clear();
    }
}

static HBITMAP CreateWindowsLookFaceTileBitmap() {
    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    if (Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr) != Gdiplus::Ok) return nullptr;

    const int size = 128;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HDC screenDC = GetDC(nullptr);
    HBITMAP hBmp = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
    ReleaseDC(nullptr, screenDC);

    if (hBmp && pBits) {
        ZeroMemory(pBits, size * size * 4);
        HDC memDC = CreateCompatibleDC(nullptr);
        HGDIOBJ oldBmp = SelectObject(memDC, hBmp);

        {
            Gdiplus::Graphics g(memDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

            g.TranslateTransform(size * 0.5f, size * 0.5f);
            g.ScaleTransform((size / 48.0f) * 1.55f, (size / 48.0f) * 1.55f);
            g.TranslateTransform(-24.0f, -24.0f);

            Gdiplus::Color white(255, 255, 255, 255);
            Gdiplus::Pen pen(white, 2.9f);
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            pen.SetLineJoin(Gdiplus::LineJoinRound);

            const float left = 11.5f, top = 11.5f, right = 36.5f, bottom = 36.5f, r = 6.5f, tail = 3.5f;
            Gdiplus::GraphicsPath p;
            p.AddLine(left, top + r + tail, left, top + r);
            p.AddArc(left, top, r * 2.0f, r * 2.0f, 180.0f, 90.0f);
            p.AddLine(left + r, top, left + r + tail, top);

            p.StartFigure();
            p.AddLine(right - r - tail, top, right - r, top);
            p.AddArc(right - r * 2.0f, top, r * 2.0f, r * 2.0f, 270.0f, 90.0f);
            p.AddLine(right, top + r, right, top + r + tail);

            p.StartFigure();
            p.AddLine(right, bottom - r - tail, right, bottom - r);
            p.AddArc(right - r * 2.0f, bottom - r * 2.0f, r * 2.0f, r * 2.0f, 0.0f, 90.0f);
            p.AddLine(right - r, bottom, right - r - tail, bottom);

            p.StartFigure();
            p.AddLine(left + r + tail, bottom, left + r, bottom);
            p.AddArc(left, bottom - r * 2.0f, r * 2.0f, r * 2.0f, 90.0f, 90.0f);
            p.AddLine(left, bottom - r, left, bottom - r - tail);
            g.DrawPath(&pen, &p);

            g.DrawLine(&pen, 19.5f, 20.5f, 19.5f, 22.5f);
            g.DrawLine(&pen, 28.5f, 20.5f, 28.5f, 22.5f);

            Gdiplus::GraphicsPath smile;
            smile.AddBezier(Gdiplus::PointF(19.0f, 28.0f), Gdiplus::PointF(20.4f, 29.8f), Gdiplus::PointF(22.3f, 30.7f), Gdiplus::PointF(24.0f, 30.7f));
            smile.AddBezier(Gdiplus::PointF(24.0f, 30.7f), Gdiplus::PointF(25.7f, 30.7f), Gdiplus::PointF(27.6f, 29.8f), Gdiplus::PointF(29.0f, 28.0f));
            g.DrawPath(&pen, &smile);
        }

        SelectObject(memDC, oldBmp);
        DeleteDC(memDC);

        unsigned int* px = (unsigned int*)pBits;
        for (int i = 0; i < size * size; ++i) {
            unsigned int c = *(px + i);
            unsigned int b = c & 0xFF;
            if (b > 0) {
                *(px + i) = (b << 24) | (b << 16) | (b << 8) | b;
            } else {
                *(px + i) = 0;
            }
        }
    }

    Gdiplus::GdiplusShutdown(gdiToken);
    return hBmp;
}

static volatile long g_notifiedAuth = 0;
static volatile long g_cancelAuth = 0;

WindowsLookCredential::WindowsLookCredential()
    : _cRef(1), _cpus(CPUS_INVALID), _pProviderEvents(nullptr), _pCredEvents(nullptr),
      _upAdviseContext(0), _hThread(nullptr), _bAuthenticated(false),
      _statusText(L"") {
    InterlockedExchange(&g_notifiedAuth, 0);
    InterlockedExchange(&g_cancelAuth, 0);
    InitializeCriticalSection(&_cs);
    DllAddRef();
}

WindowsLookCredential::~WindowsLookCredential() {
    InterlockedExchange(&g_cancelAuth, 1);
    if (_hThread) {
        WaitForSingleObject(_hThread, 2000);
        CloseHandle(_hThread);
        _hThread = nullptr;
    }
    if (_pProviderEvents) { _pProviderEvents->Release(); _pProviderEvents = nullptr; }
    if (_pCredEvents) { _pCredEvents->Release(); _pCredEvents = nullptr; }
    WipeWString(_password);
    DeleteCriticalSection(&_cs);
    DllRelease();
}

HRESULT WindowsLookCredential::Initialize(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, ICredentialProviderEvents* pEvents, UINT_PTR upAdviseContext, PCWSTR pszUserSid) {
    _cpus = cpus;
    _upAdviseContext = upAdviseContext;
    if (pszUserSid) _userSid = pszUserSid;
    if (pEvents) {
        _pProviderEvents = pEvents;
        _pProviderEvents->AddRef();
    }
    return S_OK;
}

IFACEMETHODIMP WindowsLookCredential::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICredentialProviderCredential) || IsEqualIID(riid, IID_ICredentialProviderCredential2)) {
        *ppv = (Cred2Ptr)this;
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) WindowsLookCredential::AddRef() { return InterlockedIncrement(&_cRef); }
IFACEMETHODIMP_(ULONG) WindowsLookCredential::Release() {
    ULONG cRef = InterlockedDecrement(&_cRef);
    if (!cRef) delete this;
    return cRef;
}

IFACEMETHODIMP WindowsLookCredential::Advise(ICredentialProviderCredentialEvents* pcpce) {
    EnterCriticalSection(&_cs);
    if (_pCredEvents) _pCredEvents->Release();
    _pCredEvents = pcpce;
    if (_pCredEvents) _pCredEvents->AddRef();
    LeaveCriticalSection(&_cs);
    return S_OK;
}

IFACEMETHODIMP WindowsLookCredential::UnAdvise() {
    InterlockedExchange(&g_cancelAuth, 1);
    EnterCriticalSection(&_cs);
    if (_pCredEvents) { _pCredEvents->Release(); _pCredEvents = nullptr; }
    LeaveCriticalSection(&_cs);
    return S_OK;
}

IFACEMETHODIMP WindowsLookCredential::SetSelected(BOOL* pbAutoLogon) {
    InterlockedExchange(&g_cancelAuth, 0);
    EnterCriticalSection(&_cs);
    *pbAutoLogon = _bAuthenticated ? TRUE : FALSE;
    if (_hThread && WaitForSingleObject(_hThread, 0) == WAIT_OBJECT_0) {
        CloseHandle(_hThread);
        _hThread = nullptr;
    }
    if (!_hThread && !_bAuthenticated) {
        AddRef();
        _hThread = CreateThread(nullptr, 0, AuthThreadProc, this, 0, nullptr);
        if (!_hThread) {
            Release();
        }
    }
    LeaveCriticalSection(&_cs);
    return S_OK;
}

IFACEMETHODIMP WindowsLookCredential::SetDeselected() {
    InterlockedExchange(&g_cancelAuth, 1);
    return S_OK;
}

IFACEMETHODIMP WindowsLookCredential::GetFieldState(DWORD dwFieldID, CREDENTIAL_PROVIDER_FIELD_STATE* pcpfs, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* pcpfis) {
    if (dwFieldID >= GFI_NUM_FIELDS) return E_INVALIDARG;
    if (dwFieldID == GFI_STATUS) {
        EnterCriticalSection(&_cs);
        bool hasText = !_statusText.empty();
        LeaveCriticalSection(&_cs);
        *pcpfs = hasText ? CPFS_DISPLAY_IN_BOTH : CPFS_HIDDEN;
    } else {
        *pcpfs = CPFS_DISPLAY_IN_BOTH;
    }
    *pcpfis = CPFIS_NONE;
    return S_OK;
}

IFACEMETHODIMP WindowsLookCredential::GetStringValue(DWORD dwFieldID, PWSTR* ppwsz) {
    if (dwFieldID == GFI_LABEL) return SHStrDupW(L"WindowsLook ID", ppwsz);
    if (dwFieldID == GFI_STATUS) {
        EnterCriticalSection(&_cs);
        HRESULT hr = SHStrDupW(_statusText.c_str(), ppwsz);
        LeaveCriticalSection(&_cs);
        return hr;
    }
    return E_INVALIDARG;
}

IFACEMETHODIMP WindowsLookCredential::GetBitmapValue(DWORD dwFieldID, HBITMAP* phbmp) {
    if (dwFieldID == GFI_TILEIMAGE && phbmp) {
        *phbmp = CreateWindowsLookFaceTileBitmap();
        return (*phbmp != nullptr) ? S_OK : E_FAIL;
    }
    return E_NOTIMPL;
}

IFACEMETHODIMP WindowsLookCredential::GetCheckboxValue(DWORD, BOOL*, PWSTR*) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::GetSubmitButtonValue(DWORD, DWORD*) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::GetComboBoxValueCount(DWORD, DWORD*, DWORD*) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::GetComboBoxValueAt(DWORD, DWORD, PWSTR*) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::SetStringValue(DWORD, PCWSTR) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::SetCheckboxValue(DWORD, BOOL) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::SetComboBoxSelectedValue(DWORD, DWORD) { return E_NOTIMPL; }
IFACEMETHODIMP WindowsLookCredential::CommandLinkClicked(DWORD) { return E_NOTIMPL; }

IFACEMETHODIMP WindowsLookCredential::GetUserSid(PWSTR* ppwszSid) {
    if (_userSid.empty()) return E_NOTIMPL;
    return SHStrDupW(_userSid.c_str(), ppwszSid);
}

void WindowsLookCredential::UpdateStatus(PCWSTR pszText) {
    if (InterlockedCompareExchange(&g_cancelAuth, 0, 0) != 0) return;

    EnterCriticalSection(&_cs);
    _statusText = pszText ? pszText : L"";
    bool hasText = !_statusText.empty();
    ICredentialProviderCredentialEvents* pEvents = _pCredEvents;
    if (pEvents) pEvents->AddRef();
    LeaveCriticalSection(&_cs);

    if (pEvents) {
        pEvents->SetFieldState(this, GFI_STATUS, hasText ? CPFS_DISPLAY_IN_BOTH : CPFS_HIDDEN);
        pEvents->SetFieldString(this, GFI_STATUS, _statusText.c_str());
        pEvents->Release();
    }
}

DWORD WINAPI WindowsLookCredential::AuthThreadProc(LPVOID lpParam) {
    WindowsLookCredential* self = (WindowsLookCredential*)lpParam;
    self->RunPipeAuth();
    self->Release();
    return 0;
}

void WindowsLookCredential::RunPipeAuth() {
UpdateStatus(L"");
std::wstring pipeStr;
    pipeStr.push_back((wchar_t)92);
    pipeStr.push_back((wchar_t)92);
    pipeStr += L".";
    pipeStr.push_back((wchar_t)92);
    pipeStr += L"pipe";
    pipeStr.push_back((wchar_t)92);
    pipeStr += L"WindowsLookAuthPipe";
    const wchar_t* pipePath = pipeStr.c_str();
HANDLE hPipe = INVALID_HANDLE_VALUE;
for (int i = 0; i < 20; ++i) {
if (InterlockedCompareExchange(&g_cancelAuth, 0, 0) != 0) return;
hPipe = CreateFileW(pipePath, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
if (hPipe != INVALID_HANDLE_VALUE) break;
Sleep(150);
}
if (hPipe == INVALID_HANDLE_VALUE) {
UpdateStatus(L"WindowsLook service unavailable - use password");
return;
}
const char* req = "AUTH";
DWORD written = 0;
WriteFile(hPipe, req, 4, &written, nullptr);
WCharBuf resp(1024, L'\0');
DWORD bytesRead = 0;
bool gotReply = false;
for (int poll = 0; poll < 75; ++poll) {
if (InterlockedCompareExchange(&g_cancelAuth, 0, 0) != 0) {
CloseHandle(hPipe);
return;
}
DWORD avail = 0;
if (PeekNamedPipe(hPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
if (ReadFile(hPipe, resp.data(), (DWORD)((resp.size() - 1) * sizeof(wchar_t)), &bytesRead, nullptr) && bytesRead > 0) {
gotReply = true;
}
break;
}
Sleep(200);
}
if (gotReply && InterlockedCompareExchange(&g_cancelAuth, 0, 0) == 0) {
std::wstring msg(resp.data(), bytesRead / sizeof(wchar_t));
if (msg.rfind(L"EXPIRED", 0) == 0) {
UpdateStatus(L"24-hour verification expired - sign in with Fingerprint or PIN");
} else if (msg.rfind(L"OK|", 0) == 0) {
size_t p1 = msg.find(L'|', 3);
size_t p2 = (p1 != std::wstring::npos) ? msg.find(L'|', p1 + 1) : std::wstring::npos;
if (p1 != std::wstring::npos && p2 != std::wstring::npos) {
EnterCriticalSection(&_cs);
_domain = msg.substr(3, p1 - 3);
_username = msg.substr(p1 + 1, p2 - (p1 + 1));
_password = msg.substr(p2 + 1);
_bAuthenticated = true;
_statusText = L"Face verified";
LeaveCriticalSection(&_cs);
if (_pProviderEvents && InterlockedCompareExchange(&g_notifiedAuth, 1, 0) == 0) {
_pProviderEvents->CredentialsChanged(_upAdviseContext);
}
}
} else {
UpdateStatus(L"Face not recognized - click arrow or press Enter to retry");
}
}
SecureZeroMemory(resp.data(), resp.size() * sizeof(wchar_t));
CloseHandle(hPipe);
}
IFACEMETHODIMP WindowsLookCredential::GetSerialization(
CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* pcpgsr,
CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs,
PWSTR* ppwszOptionalStatusText,
CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) {
*pcpgsr = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
*ppwszOptionalStatusText = nullptr;
*pcpsiOptionalStatusIcon = CPSI_NONE;
EnterCriticalSection(&_cs);
if (!_bAuthenticated) {
    if (_hThread && WaitForSingleObject(_hThread, 0) == WAIT_OBJECT_0) {
        CloseHandle(_hThread);
        _hThread = nullptr;
    }
    if (!_hThread) {
        InterlockedExchange(&g_cancelAuth, 0);
        AddRef();
        _hThread = CreateThread(nullptr, 0, AuthThreadProc, this, 0, nullptr);
        if (!_hThread) Release();
    }
    LeaveCriticalSection(&_cs);
    *pcpgsr = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
    return S_OK;
}
std::wstring dom = _domain;
std::wstring usr = _username;
std::wstring pwd = _password;
LeaveCriticalSection(&_cs);
DWORD domBytes = (DWORD)((dom.size() + 1) * sizeof(wchar_t));
DWORD usrBytes = (DWORD)((usr.size() + 1) * sizeof(wchar_t));
DWORD pwdBytes = (DWORD)((pwd.size() + 1) * sizeof(wchar_t));
DWORD totalSize = sizeof(KERB_INTERACTIVE_UNLOCK_LOGON) + domBytes + usrBytes + pwdBytes;
BytePtr pBuffer = (BytePtr)CoTaskMemAlloc(totalSize);
if (!pBuffer) return E_OUTOFMEMORY;
ZeroMemory(pBuffer, totalSize);
KerbUnlockPtr pUnlock = (KerbUnlockPtr)pBuffer;
pUnlock->Logon.MessageType = KerbInteractiveLogon;
BytePtr pCursor = pBuffer + sizeof(KERB_INTERACTIVE_UNLOCK_LOGON);
pUnlock->Logon.LogonDomainName.Length = (USHORT)(domBytes - sizeof(wchar_t));
pUnlock->Logon.LogonDomainName.MaximumLength = (USHORT)domBytes;
pUnlock->Logon.LogonDomainName.Buffer = (PWSTR)pCursor;
memcpy(pCursor, dom.c_str(), domBytes);
pCursor += domBytes;
pUnlock->Logon.UserName.Length = (USHORT)(usrBytes - sizeof(wchar_t));
pUnlock->Logon.UserName.MaximumLength = (USHORT)usrBytes;
pUnlock->Logon.UserName.Buffer = (PWSTR)pCursor;
memcpy(pCursor, usr.c_str(), usrBytes);
pCursor += usrBytes;
pUnlock->Logon.Password.Length = (USHORT)(pwdBytes - sizeof(wchar_t));
pUnlock->Logon.Password.MaximumLength = (USHORT)pwdBytes;
pUnlock->Logon.Password.Buffer = (PWSTR)pCursor;
memcpy(pCursor, pwd.c_str(), pwdBytes);
pUnlock->Logon.LogonDomainName.Buffer = (PWSTR)((BytePtr)pUnlock->Logon.LogonDomainName.Buffer - pBuffer);
pUnlock->Logon.UserName.Buffer = (PWSTR)((BytePtr)pUnlock->Logon.UserName.Buffer - pBuffer);
pUnlock->Logon.Password.Buffer = (PWSTR)((BytePtr)pUnlock->Logon.Password.Buffer - pBuffer);
WipeWString(pwd);
ULONG authPackage = 0;
HANDLE hLsa = nullptr;
if (LsaConnectUntrusted(&hLsa) == 0 && hLsa) {
LSA_STRING pkgName{};
pkgName.Buffer = (PCHAR)NEGOSSP_NAME_A;
pkgName.Length = (USHORT)strlen(NEGOSSP_NAME_A);
pkgName.MaximumLength = pkgName.Length + 1;
LsaLookupAuthenticationPackage(hLsa, &pkgName, &authPackage);
LsaDeregisterLogonProcess(hLsa);
}
pcpcs->ulAuthenticationPackage = authPackage;
pcpcs->clsidCredentialProvider = CLSID_WindowsLookCredentialProvider;
pcpcs->cbSerialization = totalSize;
pcpcs->rgbSerialization = pBuffer;
*pcpgsr = CPGSR_RETURN_CREDENTIAL_FINISHED;
return S_OK;
}IFACEMETHODIMP WindowsLookCredential::ReportResult(
NTSTATUS ntsStatus,
NTSTATUS ntsSubstatus,
PWSTR* ppwszOptionalStatusText,
CREDENTIAL_PROVIDER_STATUS_ICON* pcpsiOptionalStatusIcon) {
*ppwszOptionalStatusText = nullptr;
*pcpsiOptionalStatusIcon = CPSI_NONE;
if (ntsStatus != 0) {
EnterCriticalSection(&_cs);
_bAuthenticated = false;
WipeWString(_password);
_statusText = L"Sign-in failed - use password or PIN";
LeaveCriticalSection(&_cs);
SHStrDupW(L"Face sign-in failed - please enter your password or PIN.", ppwszOptionalStatusText);
*pcpsiOptionalStatusIcon = CPSI_ERROR;
}
return S_OK;
}

















