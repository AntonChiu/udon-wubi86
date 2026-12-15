#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <msctf.h>
#include <objbase.h>
#include <oleauto.h>

#include "guids.hpp"
#include "text_service.hpp"

#include <atomic>
#include <string>

namespace wubi::tsf {

std::atomic<long> g_dll_ref_count{0};
HMODULE g_hInst = nullptr;

namespace {

constexpr wchar_t kProfileDesc[] = L"乌冬五笔86";

class ClassFactory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override {
        if (!ppvObj) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppvObj = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        ++g_dll_ref_count;
        return 2;
    }

    STDMETHODIMP_(ULONG) Release() override {
        --g_dll_ref_count;
        return 1;
    }

    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppvObj) override {
        if (pUnkOuter != nullptr) return CLASS_E_NOAGGREGATION;
        auto* svc = new (std::nothrow) TextService();
        if (!svc) return E_OUTOFMEMORY;
        const HRESULT hr = svc->QueryInterface(riid, ppvObj);
        svc->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) {
            ++g_dll_ref_count;
        } else {
            --g_dll_ref_count;
        }
        return S_OK;
    }
};

ClassFactory g_factory;

std::wstring guid_to_wstring(REFGUID guid) {
    wchar_t buf[64]{};
    StringFromGUID2(guid, buf, 64);
    return buf;
}

bool register_com_server() {
    wchar_t dll_path[MAX_PATH * 2]{};
    const DWORD path_len = GetModuleFileNameW(g_hInst, dll_path, static_cast<DWORD>(std::size(dll_path)));
    if (path_len == 0) return false;

    const std::wstring clsid_str = guid_to_wstring(CLSID_UdonWubi86TextService);
    const std::wstring key_path = L"CLSID\\" + clsid_str;
    const std::wstring inproc_path = key_path + L"\\InprocServer32";

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, key_path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    RegSetValueExW(hKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(kProfileDesc), sizeof(kProfileDesc));
    RegCloseKey(hKey);

    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, inproc_path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    RegSetValueExW(hKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(dll_path), (path_len + 1) * sizeof(wchar_t));
    constexpr wchar_t kThreading[] = L"Apartment";
    RegSetValueExW(hKey, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(kThreading), sizeof(kThreading));
    RegCloseKey(hKey);
    return true;
}

void unregister_com_server() {
    const std::wstring clsid_str = guid_to_wstring(CLSID_UdonWubi86TextService);
    const std::wstring key_path = L"CLSID\\" + clsid_str;
    RegDeleteTreeW(HKEY_CLASSES_ROOT, key_path.c_str());
}

const GUID kCategories[] = {
    GUID_TFCAT_TIP_KEYBOARD,
    GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
    GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    GUID_TFCAT_TIPCAP_UIELEMENTENABLED,
    GUID_TFCAT_TIPCAP_SECUREMODE,
};

void register_tsf_categories() {
    ITfCategoryMgr* pCatMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(
            CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
            IID_ITfCategoryMgr, reinterpret_cast<void**>(&pCatMgr)))) {
        for (const GUID& cat : kCategories) {
            pCatMgr->RegisterCategory(CLSID_UdonWubi86TextService, cat, CLSID_UdonWubi86TextService);
        }
        pCatMgr->Release();
    }
}

bool is_profile_already_registered_for_path(const std::wstring& expected_dll_path) {
    if (expected_dll_path.empty()) {
        return false;
    }

    const std::wstring clsid_str = guid_to_wstring(CLSID_UdonWubi86TextService);
    const std::wstring inproc_path = L"CLSID\\" + clsid_str + L"\\InprocServer32";
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, inproc_path.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t reg_path[MAX_PATH * 2]{};
    DWORD cb = sizeof(reg_path);
    DWORD type = 0;
    const LONG qres = RegQueryValueExW(hKey, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(reg_path), &cb);
    RegCloseKey(hKey);
    if (qres != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        _wcsicmp(reg_path, expected_dll_path.c_str()) != 0) {
        return false;
    }

    const LANGID langid = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
    ITfInputProcessorProfileMgr* pProfMgr = nullptr;
    if (FAILED(CoCreateInstance(
            CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
            IID_ITfInputProcessorProfileMgr, reinterpret_cast<void**>(&pProfMgr))) || !pProfMgr) {
        return false;
    }
    TF_INPUTPROCESSORPROFILE prof{};
    const HRESULT hrProf = pProfMgr->GetProfile(
        TF_PROFILETYPE_INPUTPROCESSOR, langid, CLSID_UdonWubi86TextService, GUID_UdonWubi86Profile, nullptr, &prof);
    pProfMgr->Release();
    if (FAILED(hrProf) || prof.dwProfileType != TF_PROFILETYPE_INPUTPROCESSOR) {
        return false;
    }

    ITfInputProcessorProfiles* pProfs = nullptr;
    if (FAILED(CoCreateInstance(
            CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
            IID_ITfInputProcessorProfiles, reinterpret_cast<void**>(&pProfs))) || !pProfs) {
        return false;
    }
    BSTR bstrDesc = nullptr;
    const HRESULT hrDesc = pProfs->GetLanguageProfileDescription(
        CLSID_UdonWubi86TextService, langid, GUID_UdonWubi86Profile, &bstrDesc);
    pProfs->Release();
    const bool desc_ok = SUCCEEDED(hrDesc) && bstrDesc != nullptr && wcscmp(bstrDesc, kProfileDesc) == 0;
    if (bstrDesc) {
        SysFreeString(bstrDesc);
    }
    return desc_ok;
}

HRESULT register_tsf_profile() {
    ITfInputProcessorProfileMgr* pProfMgr = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
        IID_ITfInputProcessorProfileMgr, reinterpret_cast<void**>(&pProfMgr));
    if (FAILED(hr)) return hr;

    wchar_t dll_path[MAX_PATH * 2]{};
    const DWORD path_len = GetModuleFileNameW(g_hInst, dll_path, static_cast<DWORD>(std::size(dll_path)));
    const LANGID langid = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);

    hr = pProfMgr->RegisterProfile(
        CLSID_UdonWubi86TextService,
        langid,
        GUID_UdonWubi86Profile,
        kProfileDesc,
        static_cast<ULONG>(wcslen(kProfileDesc)),
        dll_path,
        path_len,
        0,
        nullptr,
        0,
        TRUE,
        0);
    pProfMgr->Release();
    if (FAILED(hr)) return hr;

    register_tsf_categories();
    return S_OK;
}

void unregister_tsf_profile() {
    ITfCategoryMgr* pCatMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(
            CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
            IID_ITfCategoryMgr, reinterpret_cast<void**>(&pCatMgr)))) {
        for (const GUID& cat : kCategories) {
            pCatMgr->UnregisterCategory(CLSID_UdonWubi86TextService, cat, CLSID_UdonWubi86TextService);
        }
        pCatMgr->Release();
    }

    ITfInputProcessorProfileMgr* pProfMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(
            CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
            IID_ITfInputProcessorProfileMgr, reinterpret_cast<void**>(&pProfMgr)))) {
        const LANGID langid = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
        pProfMgr->UnregisterProfile(CLSID_UdonWubi86TextService, langid, GUID_UdonWubi86Profile, 0);
        pProfMgr->Release();
    }
}

HRESULT install_layout_or_tip(bool uninstall) {
    HMODULE hInput = LoadLibraryW(L"input.dll");
    if (!hInput) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    using PFN_InstallLayoutOrTip = BOOL(WINAPI*)(LPCWSTR, DWORD);
    auto pfn = reinterpret_cast<PFN_InstallLayoutOrTip>(GetProcAddress(hInput, "InstallLayoutOrTip"));
    if (!pfn) {
        const DWORD err = GetLastError();
        FreeLibrary(hInput);
        return HRESULT_FROM_WIN32(err);
    }
    const std::wstring tip =
        L"0804:" + guid_to_wstring(CLSID_UdonWubi86TextService) + guid_to_wstring(GUID_UdonWubi86Profile);
    constexpr DWORD kIlotUninstall = 0x00000001;
    const BOOL ok = pfn(tip.c_str(), uninstall ? kIlotUninstall : 0);
    FreeLibrary(hInput);
    return ok ? S_OK : E_FAIL;
}

} // namespace

} // namespace wubi::tsf

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        wubi::tsf::g_hInst = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!IsEqualCLSID(rclsid, wubi::tsf::CLSID_UdonWubi86TextService)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    return wubi::tsf::g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow() {
    return (wubi::tsf::g_dll_ref_count.load() == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer() {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    wchar_t current_dll_path[MAX_PATH * 2]{};
    const DWORD path_len = GetModuleFileNameW(
        wubi::tsf::g_hInst, current_dll_path, static_cast<DWORD>(std::size(current_dll_path)));
    const std::wstring expected_path(current_dll_path, path_len);

    if (wubi::tsf::is_profile_already_registered_for_path(expected_path)) {
        if (!wubi::tsf::register_com_server()) {
            if (SUCCEEDED(hrCo)) CoUninitialize();
            return E_FAIL;
        }
        wubi::tsf::register_tsf_categories();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return S_OK;
    }

    // Clear any previously cached TIP profile/name before re-registering (helps fresh installs/renames)
    wubi::tsf::install_layout_or_tip(true);
    wubi::tsf::unregister_tsf_profile();

    if (!wubi::tsf::register_com_server()) {
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return E_FAIL;
    }
    const HRESULT hr = wubi::tsf::register_tsf_profile();
    if (SUCCEEDED(hr)) {
        wubi::tsf::install_layout_or_tip(false);
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return hr;
}

STDAPI DllUnregisterServer() {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wubi::tsf::install_layout_or_tip(true);
    wubi::tsf::unregister_tsf_profile();
    wubi::tsf::unregister_com_server();
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return S_OK;
}
