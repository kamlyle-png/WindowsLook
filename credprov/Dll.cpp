#include <new>
#include <windows.h>
#include <unknwn.h>
#include <initguid.h>
#include "guid.h"

extern HRESULT WindowsLookProvider_CreateInstance(REFIID riid, void** ppv);

HINSTANCE g_hInst = nullptr;
long g_cDllRef = 0;

void DllAddRef() { InterlockedIncrement(&g_cDllRef); }
void DllRelease() { InterlockedDecrement(&g_cDllRef); }

class CClassFactory : public IClassFactory {
public:
    CClassFactory() : _cRef(1) { DllAddRef(); }
    ~CClassFactory() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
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

    IFACEMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        return WindowsLookProvider_CreateInstance(riid, ppv);
    }

    IFACEMETHODIMP LockServer(BOOL bLock) override {
        if (bLock) DllAddRef();
        else DllRelease();
        return S_OK;
    }

private:
    long _cRef;
};

STDAPI DllCanUnloadNow() {
    return (g_cDllRef == 0) ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, CLSID_WindowsLookCredentialProvider)) return CLASS_E_CLASSNOTAVAILABLE;

    CClassFactory* pFactory = new (std::nothrow) CClassFactory();
    if (!pFactory) return E_OUTOFMEMORY;

    HRESULT hr = pFactory->QueryInterface(riid, ppv);
    pFactory->Release();
    return hr;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) { g_hInst = hModule; DisableThreadLibraryCalls(hModule); }
    return TRUE;
}


