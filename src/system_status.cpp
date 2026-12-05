// 包含 initguid.h 以确保 MMDeviceEnumerator / IAudioEndpointVolume GUID 在 MinGW/MSVC 下均可直接解析
#include <initguid.h>
#include "system_status.hpp"
#include "com_ptr.hpp"

#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <shldisp.h>
#include <shellapi.h>
#include <wlanapi.h>
#include <bluetoothapis.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <wbemidl.h>
#include <oleauto.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace gd {

namespace {

bool AcquireEndpointVolume(ComPtr<IAudioEndpointVolume>& outVol) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(enumerator.GetAddressOf()));
    if (FAILED(hr) || !enumerator) return false;

    ComPtr<IMMDevice> device;
    hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, device.GetAddressOf());
    if (FAILED(hr) || !device) return false;

    hr = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER,
                          nullptr, reinterpret_cast<void**>(outVol.GetAddressOf()));
    return SUCCEEDED(hr) && outVol;
}

} // namespace

bool GetSystemAudioState(float& outLevel01, bool& outMuted) {
    outLevel01 = 0.5f;
    outMuted = false;

    ComPtr<IAudioEndpointVolume> vol;
    if (!AcquireEndpointVolume(vol)) return false;

    float lvl = 0.5f;
    BOOL muted = FALSE;
    if (FAILED(vol->GetMasterVolumeLevelScalar(&lvl))) return false;
    vol->GetMute(&muted);

    outLevel01 = std::clamp(lvl, 0.0f, 1.0f);
    outMuted = (muted != FALSE);
    return true;
}

bool AdjustSystemVolume(float delta, float& outLevel01, bool& outMuted) {
    ComPtr<IAudioEndpointVolume> vol;
    if (!AcquireEndpointVolume(vol)) return false;

    float lvl = 0.5f;
    if (FAILED(vol->GetMasterVolumeLevelScalar(&lvl))) return false;

    float next = std::clamp(lvl + delta, 0.0f, 1.0f);
    if (FAILED(vol->SetMasterVolumeLevelScalar(next, nullptr))) return false;

    if (delta > 0.0f && next > 0.01f) {
        vol->SetMute(FALSE, nullptr);
    }

    BOOL muted = FALSE;
    vol->GetMute(&muted);
    outLevel01 = next;
    outMuted = (muted != FALSE);
    return true;
}

bool SetSystemVolume(float level01, float& outLevel01, bool& outMuted) {
    ComPtr<IAudioEndpointVolume> vol;
    if (!AcquireEndpointVolume(vol)) return false;

    float clamped = std::clamp(level01, 0.0f, 1.0f);
    if (FAILED(vol->SetMasterVolumeLevelScalar(clamped, nullptr))) return false;
    if (clamped > 0.01f) {
        vol->SetMute(FALSE, nullptr);
    }

    BOOL muted = FALSE;
    vol->GetMute(&muted);
    outLevel01 = clamped;
    outMuted = (muted != FALSE);
    return true;
}

bool ToggleSystemMute(float& outLevel01, bool& outMuted) {
    ComPtr<IAudioEndpointVolume> vol;
    if (!AcquireEndpointVolume(vol)) return false;

    BOOL muted = FALSE;
    if (FAILED(vol->GetMute(&muted))) return false;
    BOOL nextMuted = (muted == FALSE) ? TRUE : FALSE;
    if (FAILED(vol->SetMute(nextMuted, nullptr))) return false;

    float lvl = 0.5f;
    vol->GetMasterVolumeLevelScalar(&lvl);
    outLevel01 = std::clamp(lvl, 0.0f, 1.0f);
    outMuted = (nextMuted != FALSE);
    return true;
}

void GetFormattedClock(std::wstring& outTimeHHMM,
                       std::wstring& outDateStr,
                       std::wstring& outFullTooltip) {
    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t timeBuf[16] = {};
    std::swprintf(timeBuf, 16, L"%02u:%02u", st.wHour, st.wMinute);
    outTimeHHMM = timeBuf;

    static constexpr const wchar_t* kWeekNames[] = {
        L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"
    };
    const wchar_t* weekStr = (st.wDayOfWeek <= 6) ? kWeekNames[st.wDayOfWeek] : L"";

    wchar_t dateBuf[32] = {};
    std::swprintf(dateBuf, 32, L"%u/%u %ls", st.wMonth, st.wDay, weekStr);
    outDateStr = dateBuf;

    wchar_t fullBuf[64] = {};
    std::swprintf(fullBuf, 64, L"%04u年%u月%u日 %ls %02u:%02u",
                  st.wYear, st.wMonth, st.wDay, weekStr, st.wHour, st.wMinute);
    outFullTooltip = fullBuf;
}

void TriggerWinHotkey(WORD vk) {
    // 若用户点击显示桌面（Win+D），优先使用 COM IShellDispatch4::ToggleDesktop 避免修饰键粘滞或 UIPI 干扰
    if (vk == 'D') {
        ComPtr<IShellDispatch4> shell4;
        if (SUCCEEDED(CoCreateInstance(CLSID_Shell, nullptr, CLSCTX_INPROC_SERVER,
                                       __uuidof(IShellDispatch4),
                                       reinterpret_cast<void**>(shell4.GetAddressOf()))) && shell4) {
            if (SUCCEEDED(shell4->ToggleDesktop())) {
                return;
            }
        }
    }

    // 先释放当前可能按住的修饰键（如 Ctrl/Shift/Alt），防止组合键变异
    std::vector<INPUT> seq;
    const WORD mods[] = {VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_MENU, VK_LMENU, VK_RMENU};
    for (WORD m : mods) {
        if (GetAsyncKeyState(m) & 0x8000) {
            INPUT up{};
            up.type = INPUT_KEYBOARD;
            up.ki.wVk = m;
            up.ki.dwFlags = KEYEVENTF_KEYUP;
            seq.push_back(up);
        }
    }

    auto addKey = [&](WORD k, DWORD flags = 0) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = k;
        in.ki.dwFlags = flags;
        seq.push_back(in);
    };
    addKey(VK_LWIN, 0);
    addKey(vk, 0);
    addKey(vk, KEYEVENTF_KEYUP);
    addKey(VK_LWIN, KEYEVENTF_KEYUP);

    SendInput(static_cast<UINT>(seq.size()), seq.data(), sizeof(INPUT));
}

void OpenWindowsSettingsUri(const wchar_t* uri) {
    if (!uri || uri[0] == L'\0') return;
    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenSystemSoundSettings() {
    OpenWindowsSettingsUri(L"ms-settings:sound");
}

namespace {

bool ConnectWmiRoot(ComPtr<IWbemServices>& outSvc) {
    static bool sSecInited = false;
    if (!sSecInited) {
        CoInitializeSecurity(nullptr, -1, nullptr, nullptr,
                             RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
                             nullptr, EOAC_NONE, nullptr);
        sSecInited = true;
    }

    ComPtr<IWbemLocator> loc;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(loc.GetAddressOf()));
    if (FAILED(hr) || !loc) return false;

    BSTR ns = SysAllocString(L"ROOT\\WMI");
    if (!ns) return false;
    hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, outSvc.GetAddressOf());
    SysFreeString(ns);
    if (FAILED(hr) || !outSvc) return false;

    CoSetProxyBlanket(outSvc.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                      RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return true;
}

bool QueryWmiBrightness01(float& outBrightness01) {
    ComPtr<IWbemServices> svc;
    if (!ConnectWmiRoot(svc)) return false;

    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    if (!lang || !query) {
        if (lang) SysFreeString(lang);
        if (query) SysFreeString(query);
        return false;
    }

    ComPtr<IEnumWbemClassObject> enumObj;
    HRESULT hr = svc->ExecQuery(lang, query,
                                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                nullptr, enumObj.GetAddressOf());
    SysFreeString(lang);
    SysFreeString(query);
    if (FAILED(hr) || !enumObj) return false;

    ComPtr<IWbemClassObject> obj;
    ULONG ret = 0;
    if (SUCCEEDED(enumObj->Next(1500, 1, obj.GetAddressOf(), &ret)) && ret == 1 && obj) {
        VARIANT vt{};
        VariantInit(&vt);
        if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &vt, nullptr, nullptr))) {
            int val = -1;
            if (vt.vt == VT_UI1) val = static_cast<int>(vt.bVal);
            else if (vt.vt == VT_I4) val = static_cast<int>(vt.lVal);
            else if (vt.vt == VT_UI4) val = static_cast<int>(vt.ulVal);
            VariantClear(&vt);
            if (val >= 0 && val <= 100) {
                outBrightness01 = std::clamp(static_cast<float>(val) / 100.0f, 0.0f, 1.0f);
                return true;
            }
        }
        VariantClear(&vt);
    }
    return false;
}

bool SetWmiBrightness01(float level01) {
    ComPtr<IWbemServices> svc;
    if (!ConnectWmiRoot(svc)) return false;

    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT InstanceName FROM WmiMonitorBrightnessMethods");
    if (!lang || !query) {
        if (lang) SysFreeString(lang);
        if (query) SysFreeString(query);
        return false;
    }

    ComPtr<IEnumWbemClassObject> enumObj;
    HRESULT hr = svc->ExecQuery(lang, query,
                                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                nullptr, enumObj.GetAddressOf());
    SysFreeString(lang);
    SysFreeString(query);
    if (FAILED(hr) || !enumObj) return false;

    ComPtr<IWbemClassObject> instObj;
    ULONG ret = 0;
    if (FAILED(enumObj->Next(1500, 1, instObj.GetAddressOf(), &ret)) || ret != 1 || !instObj) {
        return false;
    }

    VARIANT vtPath{};
    VariantInit(&vtPath);
    if (FAILED(instObj->Get(L"__RELPATH", 0, &vtPath, nullptr, nullptr)) || vtPath.vt != VT_BSTR) {
        VariantClear(&vtPath);
        return false;
    }

    BSTR clsName = SysAllocString(L"WmiMonitorBrightnessMethods");
    BSTR mtdName = SysAllocString(L"WmiSetBrightness");
    ComPtr<IWbemClassObject> clsObj;
    bool ok = false;
    if (clsName && mtdName &&
        SUCCEEDED(svc->GetObject(clsName, 0, nullptr, clsObj.GetAddressOf(), nullptr)) && clsObj) {
        ComPtr<IWbemClassObject> inSig;
        if (SUCCEEDED(clsObj->GetMethod(mtdName, 0, inSig.GetAddressOf(), nullptr)) && inSig) {
            ComPtr<IWbemClassObject> inInst;
            if (SUCCEEDED(inSig->SpawnInstance(0, inInst.GetAddressOf())) && inInst) {
                VARIANT vtTimeout{};
                VariantInit(&vtTimeout);
                vtTimeout.vt = VT_I4;
                vtTimeout.lVal = 0;
                inInst->Put(L"Timeout", 0, &vtTimeout, 0);

                VARIANT vtBright{};
                VariantInit(&vtBright);
                vtBright.vt = VT_UI1;
                vtBright.bVal = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(level01 * 100.0f)), 0, 100));
                inInst->Put(L"Brightness", 0, &vtBright, 0);

                HRESULT execHr = svc->ExecMethod(vtPath.bstrVal, mtdName, 0, nullptr, inInst.Get(), nullptr, nullptr);
                ok = SUCCEEDED(execHr);
            }
        }
    }
    if (clsName) SysFreeString(clsName);
    if (mtdName) SysFreeString(mtdName);
    VariantClear(&vtPath);
    return ok;
}

bool QueryDdcBrightness01(float& outBrightness01) {
    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) return false;
    std::vector<PHYSICAL_MONITOR> pms(count);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, count, pms.data())) return false;

    bool ok = false;
    DWORD minB = 0, curB = 0, maxB = 0;
    if (GetMonitorBrightness(pms[0].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
        outBrightness01 = std::clamp(static_cast<float>(curB - minB) / static_cast<float>(maxB - minB), 0.0f, 1.0f);
        ok = true;
    }
    DestroyPhysicalMonitors(count, pms.data());
    return ok;
}

bool SetDdcBrightness01(float level01) {
    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) return false;
    std::vector<PHYSICAL_MONITOR> pms(count);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, count, pms.data())) return false;

    bool ok = false;
    DWORD minB = 0, curB = 0, maxB = 0;
    if (GetMonitorBrightness(pms[0].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
        DWORD target = minB + static_cast<DWORD>(std::lround(std::clamp(level01, 0.0f, 1.0f) * (maxB - minB)));
        ok = (SetMonitorBrightness(pms[0].hPhysicalMonitor, target) != FALSE);
    }
    DestroyPhysicalMonitors(count, pms.data());
    return ok;
}

void QueryWifiInfo(bool& outConnected, std::wstring& outSsid) {
    outConnected = false;
    outSsid.clear();

    DWORD negVer = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &negVer, &hClient) != ERROR_SUCCESS || !hClient) return;

    PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
    if (WlanEnumInterfaces(hClient, nullptr, &pIfList) == ERROR_SUCCESS && pIfList) {
        for (DWORD i = 0; i < pIfList->dwNumberOfItems; ++i) {
            const WLAN_INTERFACE_INFO& info = pIfList->InterfaceInfo[i];
            if (info.isState != wlan_interface_state_connected) continue;

            DWORD dataSize = 0;
            PWLAN_CONNECTION_ATTRIBUTES pConn = nullptr;
            if (WlanQueryInterface(hClient, &info.InterfaceGuid, wlan_intf_opcode_current_connection,
                                   nullptr, &dataSize, reinterpret_cast<PVOID*>(&pConn), nullptr) == ERROR_SUCCESS &&
                pConn) {
                outConnected = true;
                ULONG ssidLen = pConn->wlanAssociationAttributes.dot11Ssid.uSSIDLength;
                if (ssidLen > 0 && ssidLen <= DOT11_SSID_MAX_LENGTH) {
                    const char* raw = reinterpret_cast<const char*>(pConn->wlanAssociationAttributes.dot11Ssid.ucSSID);
                    int wLen = MultiByteToWideChar(CP_UTF8, 0, raw, static_cast<int>(ssidLen), nullptr, 0);
                    if (wLen > 0) {
                        outSsid.resize(static_cast<size_t>(wLen));
                        MultiByteToWideChar(CP_UTF8, 0, raw, static_cast<int>(ssidLen), outSsid.data(), wLen);
                    }
                }
                WlanFreeMemory(pConn);
                break;
            }
        }
        WlanFreeMemory(pIfList);
    }
    WlanCloseHandle(hClient, nullptr);
}

void QueryBluetoothInfo(bool& outEnabled, bool& outConnected, std::wstring& outDevice) {
    outEnabled = false;
    outConnected = false;
    outDevice.clear();

    BLUETOOTH_FIND_RADIO_PARAMS rparams{sizeof(BLUETOOTH_FIND_RADIO_PARAMS)};
    HANDLE hRadio = nullptr;
    HBLUETOOTH_RADIO_FIND hFind = BluetoothFindFirstRadio(&rparams, &hRadio);
    if (!hFind) return;

    do {
        if (hRadio) {
            if (BluetoothIsConnectable(hRadio) || BluetoothIsDiscoverable(hRadio)) {
                outEnabled = true;
            } else {
                // 部分 Win11 适配器仅出站连接时 IsConnectable 为 FALSE，尝试搜索已记住设备确认电台工作
                outEnabled = true;
            }

            if (!outConnected) {
                BLUETOOTH_DEVICE_SEARCH_PARAMS sp{};
                sp.dwSize = sizeof(sp);
                sp.fReturnAuthenticated = TRUE;
                sp.fReturnRemembered = FALSE;
                sp.fReturnConnected = TRUE;
                sp.fReturnUnknown = FALSE;
                sp.fIssueInquiry = FALSE;
                sp.hRadio = hRadio;

                BLUETOOTH_DEVICE_INFO bdi{};
                bdi.dwSize = sizeof(bdi);
                HBLUETOOTH_DEVICE_FIND hDevFind = BluetoothFindFirstDevice(&sp, &bdi);
                if (hDevFind) {
                    do {
                        if (bdi.fConnected) {
                            outConnected = true;
                            outDevice = bdi.szName;
                            break;
                        }
                    } while (BluetoothFindNextDevice(hDevFind, &bdi));
                    BluetoothFindDeviceClose(hDevFind);
                }
            }
            CloseHandle(hRadio);
            hRadio = nullptr;
        }
    } while (BluetoothFindNextRadio(hFind, &hRadio));

    BluetoothFindRadioClose(hFind);
}

} // namespace

void QueryControlCenterState(ControlCenterState& outState) {
    outState = ControlCenterState{};

    QueryWifiInfo(outState.wifiConnected, outState.wifiSsid);
    QueryBluetoothInfo(outState.bluetoothEnabled, outState.bluetoothConnected, outState.bluetoothDevice);

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        outState.hasBattery = (sps.BatteryFlag != 128 && sps.BatteryLifePercent <= 100);
        outState.batteryPercent = outState.hasBattery ? static_cast<int>(sps.BatteryLifePercent) : 100;
        outState.batteryCharging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
        outState.batterySaver = (sps.SystemStatusFlag == 1);
    }

    if (QueryWmiBrightness01(outState.brightness01) || QueryDdcBrightness01(outState.brightness01)) {
        outState.brightnessSupported = true;
    }

    GetSystemAudioState(outState.volume01, outState.muted);
}

bool SetSystemBrightness(float level01) {
    float clamped = std::clamp(level01, 0.0f, 1.0f);
    if (SetWmiBrightness01(clamped)) return true;
    return SetDdcBrightness01(clamped);
}

} // namespace gd
