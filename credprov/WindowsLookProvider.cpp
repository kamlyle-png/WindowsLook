#include "WindowsLookCredential.h"
#include <shlwapi.h>
#include <new>

static const GUID WINDOWSLOOK_CPFG_LOGO = { 0x2d837775, 0xf6cd, 0x464e, { 0xa7, 0x45, 0x48, 0x2f, 0xd0, 0xb4, 0x74, 0x93 } };
extern void DllAddRef();
extern void DllRelease();

class WindowsLookProvider : public ICredentialProvider, public ICredentialProviderSetUserArray {
public:
    WindowsLookProvider() : _cRef(1), _cpus(CPUS_INVALID), _pEvents(nullptr), _upAdviseContext(0), _pCred(nullptr) {
        DllAddRef();
    }
    ~WindowsLookProvider() {
        if (_pEvents) _pEvents->Release();
        if (_pCred) _pCred->Release();
        DllRelease();
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICredentialProvider)) {
            *ppv = static_cast<ICredentialProvider*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_ICredentialProviderSetUserArray)) {
            *ppv = static_cast<ICredentialProviderSetUserArray*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG cRef = InterlockedDecrement(&_cRef);
        if (!cRef) delete this;
        return cRef;
    }

    IFACEMETHODIMP SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD) override {
        if (cpus != CPUS_LOGON && cpus != CPUS_UNLOCK_WORKSTATION) return E_NOTIMPL;
        _cpus = cpus;
        return S_OK;
    }

    IFACEMETHODIMP SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) override { return E_NOTIMPL; }

    IFACEMETHODIMP Advise(ICredentialProviderEvents* pcpe, UINT_PTR upAdviseContext) override {
        if (_pEvents) _pEvents->Release();
        _pEvents = pcpe;
        if (_pEvents) _pEvents->AddRef();
        _upAdviseContext = upAdviseContext;
        return S_OK;
    }

    IFACEMETHODIMP UnAdvise() override {
        if (_pEvents) { _pEvents->Release(); _pEvents = nullptr; }
        return S_OK;
    }

    IFACEMETHODIMP GetFieldDescriptorCount(DWORD* pdwCount) override {
        *pdwCount = 3;
        return S_OK;
    }

    IFACEMETHODIMP GetFieldDescriptorAt(DWORD dwIndex, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** ppcpfd) override {
        if (dwIndex >= 3) return E_INVALIDARG;
        auto* pfd = static_cast<CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR*>(CoTaskMemAlloc(sizeof(CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR)));
        if (!pfd) return E_OUTOFMEMORY;
        pfd->dwFieldID = dwIndex;
        if (dwIndex == 0) {
            pfd->cpft = CPFT_TILE_IMAGE;
            pfd->guidFieldType = WINDOWSLOOK_CPFG_LOGO;
            SHStrDupW(L"WindowsLook ID", &pfd->pszLabel);
        } else if (dwIndex == 1) {
            pfd->cpft = CPFT_LARGE_TEXT;
            pfd->guidFieldType = GUID_NULL;
            SHStrDupW(L"WindowsLook ID", &pfd->pszLabel);
        } else {
            pfd->cpft = CPFT_SMALL_TEXT;
            pfd->guidFieldType = GUID_NULL;
            SHStrDupW(L"Status", &pfd->pszLabel);
        }
        *ppcpfd = pfd;
        return S_OK;
    }

    IFACEMETHODIMP GetCredentialCount(DWORD* pdwCount, DWORD* pdwDefault, BOOL* pbAutoLogonWithDefault) override {
        if (!_pCred) {
            _pCred = new (std::nothrow) WindowsLookCredential();
            if (!_pCred) return E_OUTOFMEMORY;
            _pCred->Initialize(_cpus, _pEvents, _upAdviseContext, _userSid.empty() ? nullptr : _userSid.c_str());
        }
        *pdwCount = 1;
        *pdwDefault = 0;
        *pbAutoLogonWithDefault = TRUE;
        return S_OK;
    }

    IFACEMETHODIMP GetCredentialAt(DWORD dwIndex, ICredentialProviderCredential** ppcpc) override {
        if (dwIndex != 0 || !_pCred) return E_INVALIDARG;
        return _pCred->QueryInterface(IID_PPV_ARGS(ppcpc));
    }

    IFACEMETHODIMP SetUserArray(ICredentialProviderUserArray* users) override {
        DWORD count = 0;
        if (SUCCEEDED(users->GetCount(&count)) && count > 0) {
            ICredentialProviderUser* pUser = nullptr;
            if (SUCCEEDED(users->GetAt(0, &pUser))) {
                PWSTR pszSid = nullptr;
                if (SUCCEEDED(pUser->GetSid(&pszSid)) && pszSid) {
                    _userSid = pszSid;
                    CoTaskMemFree(pszSid);
                }
                pUser->Release();
            }
        }
        return S_OK;
    }

private:
    long _cRef;
    CREDENTIAL_PROVIDER_USAGE_SCENARIO _cpus;
    ICredentialProviderEvents* _pEvents;
    UINT_PTR _upAdviseContext;
    WindowsLookCredential* _pCred;
    std::wstring _userSid;
};

HRESULT WindowsLookProvider_CreateInstance(REFIID riid, void** ppv) {
    auto* pProv = new (std::nothrow) WindowsLookProvider();
    if (!pProv) return E_OUTOFMEMORY;
    HRESULT hr = pProv->QueryInterface(riid, ppv);
    pProv->Release();
    return hr;
}
