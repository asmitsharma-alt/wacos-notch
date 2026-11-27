#define NOMINMAX
#include "quick_devices.h"

#include <wbemidl.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <thread>
#include <tuple>

namespace quick {
namespace {
using namespace std::chrono_literals;
using namespace winrt::Windows::Devices::Enumeration;
using namespace winrt::Windows::Devices::Radios;

struct Wlan {
    HANDLE handle{};
    Wlan() {
        DWORD version = 0;
        WlanOpenHandle(2, nullptr, &version, &handle);
    }
    ~Wlan() { if (handle) WlanCloseHandle(handle, nullptr); }
    Wlan(const Wlan&) = delete;
    Wlan& operator=(const Wlan&) = delete;
};

struct WlanFree {
    void operator()(void* value) const { WlanFreeMemory(value); }
};

bool SameSsid(const DOT11_SSID& a, const DOT11_SSID& b) {
    return a.uSSIDLength <= sizeof(a.ucSSID) && a.uSSIDLength == b.uSSIDLength &&
           std::memcmp(a.ucSSID, b.ucSSID, a.uSSIDLength) == 0;
}

std::wstring SsidName(const DOT11_SSID& ssid) {
    wchar_t name[32]{};
    const int size = static_cast<int>(ssid.uSSIDLength);
    const char* bytes = reinterpret_cast<const char*>(ssid.ucSSID);
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, size, name, 32);
    std::wstring label;
    for (int i = 0; i < (count ? count : size); ++i) {
        wchar_t c = count ? name[i] : static_cast<unsigned char>(bytes[i]);
        if (c < 32 || (c >= 127 && c <= 159) || (c >= 0x202a && c <= 0x202e) ||
            (c >= 0x2066 && c <= 0x2069)) c = 0xfffd;
        label.push_back(c);
    }
    return label;
}

std::wstring SsidHex(const DOT11_SSID& ssid) {
    std::wstring hex;
    for (ULONG i = 0; i < ssid.uSSIDLength; ++i) {
        constexpr wchar_t digits[] = L"0123456789ABCDEF";
        auto byte = ssid.ucSSID[i];
        hex += digits[byte >> 4];
        hex += digits[byte & 15];
    }
    return hex;
}

void AppendXml(std::wstring& result, const std::wstring& value) {
    for (wchar_t c : value) {
        switch (c) {
        case L'&': result += L"&amp;"; break;
        case L'<': result += L"&lt;"; break;
        case L'>': result += L"&gt;"; break;
        default: result += c; break;
        }
    }
}

struct Secret {
    std::wstring value;
    ~Secret() { ClearSecret(value); }
};

bool Connected(HANDLE handle, const Network& network) {
    DWORD size = 0;
    void* data = nullptr;
    if (WlanQueryInterface(handle, &network.adapter, wlan_intf_opcode_current_connection,
                           nullptr, &size, &data, nullptr) != ERROR_SUCCESS) return false;
    std::unique_ptr<void, WlanFree> connection(data);
    if (size < sizeof(WLAN_CONNECTION_ATTRIBUTES)) return false;
    const auto& connected = *static_cast<WLAN_CONNECTION_ATTRIBUTES*>(data);
    return connected.isState == wlan_interface_state_connected &&
           SameSsid(connected.wlanAssociationAttributes.dot11Ssid, network.ssid) &&
           connected.wlanSecurityAttributes.dot11AuthAlgorithm == network.auth &&
           connected.wlanSecurityAttributes.dot11CipherAlgorithm == network.cipher;
}

struct WlanEvents {
    enum class Purpose { Scan, Connect };
    HANDLE wlan;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Purpose purpose;
    const Network* network;
    std::atomic<DWORD> reason{WLAN_REASON_CODE_SUCCESS};
    bool registered = false;

    WlanEvents(HANDLE handle, Purpose purpose, const Network* network = nullptr)
        : wlan(handle), purpose(purpose), network(network) {
        if (event) registered = WlanRegisterNotification(wlan, WLAN_NOTIFICATION_SOURCE_ACM, FALSE,
            Notify, this, nullptr, nullptr) == ERROR_SUCCESS;
    }
    ~WlanEvents() {
        if (registered) WlanRegisterNotification(wlan, WLAN_NOTIFICATION_SOURCE_NONE, FALSE,
                                                   nullptr, nullptr, nullptr, nullptr);
        if (event) CloseHandle(event);
    }
    static void WINAPI Notify(PWLAN_NOTIFICATION_DATA data, void* context) {
        auto& self = *static_cast<WlanEvents*>(context);
        const DWORD code = data->NotificationCode;
        if (self.purpose == Purpose::Scan) {
            if (code == wlan_notification_acm_scan_complete || code == wlan_notification_acm_scan_fail)
                SetEvent(self.event);
            return;
        }
        if (code != wlan_notification_acm_connection_complete || data->InterfaceGuid != self.network->adapter ||
            data->dwDataSize < sizeof(WLAN_CONNECTION_NOTIFICATION_DATA) || !data->pData) return;
        const auto& result = *static_cast<WLAN_CONNECTION_NOTIFICATION_DATA*>(data->pData);
        if (!SameSsid(result.dot11Ssid, self.network->ssid)) return;
        self.reason = result.wlanReasonCode;
        SetEvent(self.event);
    }
    void Wait(DWORD milliseconds) const {
        if (registered) WaitForSingleObject(event, milliseconds);
        else Sleep(milliseconds);
    }
};

std::wstring WlanFailure(DWORD code) {
    if (code == ERROR_ACCESS_DENIED) return L"Windows denied Wi-Fi access. Open Wi-Fi settings.";
    if (code == ERROR_NDIS_DOT11_POWER_STATE_INVALID) return L"Wi-Fi is off.";
    if (code == ERROR_SERVICE_NOT_ACTIVE) return L"The Windows Wi-Fi service is unavailable.";
    return L"Wi-Fi is unavailable right now.";
}

struct Bstr {
    BSTR value;
    explicit Bstr(const wchar_t* text) : value(SysAllocString(text)) {}
    ~Bstr() { SysFreeString(value); }
    operator BSTR() const { return value; }
};

struct Variant {
    VARIANT value{};
    ~Variant() { VariantClear(&value); }
};

winrt::com_ptr<IWbemClassObject> ActiveMonitor(IWbemServices* services, const wchar_t* query) {
    winrt::com_ptr<IEnumWbemClassObject> rows;
    if (FAILED(services->ExecQuery(Bstr(L"WQL"), Bstr(query),
                                  WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.put()))) return {};
    winrt::com_ptr<IWbemClassObject> row;
    ULONG count = 0;
    if (FAILED(rows->Next(2500, 1, row.put(), &count)) || count != 1) return {};
    return row;
}
}

void ClearSecret(std::wstring& secret) {
    if (!secret.empty()) SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));
    secret.clear();
}

WifiList GetWifi(bool scan, const std::atomic_bool& cancel) {
    Wlan wlan;
    if (!wlan.handle) return {{}, L"Windows Wi-Fi services are unavailable."};
    PWLAN_INTERFACE_INFO_LIST raw = nullptr;
    DWORD code = WlanEnumInterfaces(wlan.handle, nullptr, &raw);
    std::unique_ptr<WLAN_INTERFACE_INFO_LIST, WlanFree> adapters(raw);
    if (code != ERROR_SUCCESS) return {{}, WlanFailure(code)};
    if (!adapters->dwNumberOfItems) return {{}, L"No Wi-Fi adapter found."};
    if (scan) {
        WlanEvents events(wlan.handle, WlanEvents::Purpose::Scan);
        bool requested = false;
        for (DWORD i = 0; i < adapters->dwNumberOfItems; ++i) {
            if (cancel) return {};
            requested |= WlanScan(wlan.handle, &adapters->InterfaceInfo[i].InterfaceGuid, nullptr, nullptr, nullptr)
                         == ERROR_SUCCESS;
        }
        for (int i = 0; requested && !cancel && i < 16; ++i) events.Wait(150);
    }
    WifiList list;
    bool listed = false;
    for (DWORD i = 0; i < adapters->dwNumberOfItems && !cancel; ++i) {
        const GUID& id = adapters->InterfaceInfo[i].InterfaceGuid;
        PWLAN_AVAILABLE_NETWORK_LIST rawNetworks = nullptr;
        code = WlanGetAvailableNetworkList(wlan.handle, &id, 0, nullptr, &rawNetworks);
        std::unique_ptr<WLAN_AVAILABLE_NETWORK_LIST, WlanFree> networks(rawNetworks);
        if (code != ERROR_SUCCESS) {
            if (!listed) list.status = WlanFailure(code);
            if (code == ERROR_ACCESS_DENIED) list.locationAccessDenied = true;
            continue;
        }
        listed = true;
        for (DWORD j = 0; j < networks->dwNumberOfItems; ++j) {
            const auto& item = networks->Network[j];
            if (!item.dot11Ssid.uSSIDLength || item.dot11Ssid.uSSIDLength > sizeof(item.dot11Ssid.ucSSID) ||
                item.dot11BssType != dot11_BSS_type_infrastructure) continue;
            Network row;
            row.adapter = id;
            row.ssid = item.dot11Ssid;
            row.auth = item.dot11DefaultAuthAlgorithm;
            row.cipher = item.dot11DefaultCipherAlgorithm;
            row.name = SsidName(row.ssid);
            row.profile = item.strProfileName;
            row.signal = std::min<ULONG>(item.wlanSignalQuality, 100);
            row.connected = (item.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
            row.connectable = item.bNetworkConnectable != FALSE;
            row.open = !item.bSecurityEnabled;
            row.personal = row.cipher == DOT11_CIPHER_ALGO_CCMP &&
                           (row.auth == DOT11_AUTH_ALGO_RSNA_PSK || row.auth == DOT11_AUTH_ALGO_WPA3_SAE);
            auto existing = std::find_if(list.rows.begin(), list.rows.end(), [&](const Network& other) {
                return row.auth == other.auth && row.cipher == other.cipher && SameSsid(row.ssid, other.ssid);
            });
            if (existing == list.rows.end()) list.rows.push_back(std::move(row));
            else if (std::tuple(row.connected, row.connectable, !row.profile.empty(), row.signal) >
                     std::tuple(existing->connected, existing->connectable, !existing->profile.empty(), existing->signal))
                *existing = std::move(row);
        }
    }
    std::stable_sort(list.rows.begin(), list.rows.end(), [](const Network& a, const Network& b) {
        return std::tuple(!a.connected, 100 - a.signal, a.name) < std::tuple(!b.connected, 100 - b.signal, b.name);
    });
    if (listed && !list.rows.empty()) {
        list.locationAccessDenied = false;
        list.status = L"Choose a network to connect.";
    } else if (list.locationAccessDenied) {
        list.status = L"Allow location access to list Wi-Fi networks.";
    } else if (listed) {
        list.status = L"No nearby networks found.";
    }
    return list;
}

std::wstring Connect(const Network& network, std::wstring& password, bool remember, const std::atomic_bool& cancel) {
    Wlan wlan;
    if (!wlan.handle) return L"Windows Wi-Fi services are unavailable.";
    WLAN_CONNECTION_PARAMETERS params{};
    params.dot11BssType = dot11_BSS_type_infrastructure;
    Secret xml;
    auto ssid = network.ssid;
    std::wstring profileName = network.name + L" [" + SsidHex(ssid) + L"]";
    if (!network.profile.empty()) {
        params.wlanConnectionMode = wlan_connection_mode_profile;
        params.strProfile = network.profile.c_str();
    } else {
        if (!network.open && !network.personal) return L"Open Windows Wi-Fi settings to connect to this network.";
        // Reserve for XML and worst-case escaping so key material does not move between allocations.
        xml.value.reserve(1400);
        xml.value = L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\"><name>";
        AppendXml(xml.value, profileName);
        xml.value += L"</name><SSIDConfig><SSID><hex>" + SsidHex(ssid) +
                     L"</hex></SSID></SSIDConfig><connectionType>ESS</connectionType>"
                     L"<connectionMode>manual</connectionMode><MSM><security><authEncryption><authentication>";
        const bool sae = network.auth == DOT11_AUTH_ALGO_WPA3_SAE;
        xml.value += network.open ? L"open" : sae ? L"WPA3SAE" : L"WPA2PSK";
        xml.value += L"</authentication><encryption>";
        xml.value += network.open ? L"none" : L"AES";
        xml.value += L"</encryption><useOneX>false</useOneX></authEncryption>";
        if (!network.open) {
            const bool hex = !sae && password.size() == 64 &&
                std::all_of(password.begin(), password.end(), [](wchar_t c) {
                    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
                });
            if (!hex && (password.size() < 8 || password.size() > 63 ||
                std::any_of(password.begin(), password.end(), [](wchar_t c) { return c < 32 || c > 126; })))
                return L"Enter an 8–63 character Wi-Fi password.";
            xml.value += hex ? L"<sharedKey><keyType>networkKey" : L"<sharedKey><keyType>passPhrase";
            xml.value += L"</keyType><protected>false</protected><keyMaterial>";
            AppendXml(xml.value, password);
            xml.value += L"</keyMaterial></sharedKey>";
        }
        xml.value += L"</security></MSM></WLANProfile>";
        params.strProfile = xml.value.c_str();
        params.wlanConnectionMode = wlan_connection_mode_temporary_profile;
    }
    params.pDot11Ssid = &ssid;
    ClearSecret(password);
    WlanEvents events(wlan.handle, WlanEvents::Purpose::Connect, &network);
    if (cancel) return {};
    DWORD error = WlanConnect(wlan.handle, &network.adapter, &params, nullptr);
    ClearSecret(xml.value);
    if (error != ERROR_SUCCESS) return WlanFailure(error);
    for (int attempt = 0; attempt < 120 && !cancel; ++attempt) {
        if (events.reason != WLAN_REASON_CODE_SUCCESS)
            return L"Could not connect. Check the password or try again.";
        if (Connected(wlan.handle, network)) {
            if (remember && network.profile.empty() &&
                WlanSaveTemporaryProfile(wlan.handle, &network.adapter, profileName.c_str(), nullptr,
                    WLAN_PROFILE_USER, FALSE, nullptr) != ERROR_SUCCESS)
                return L"Connected. Windows could not remember this network.";
            return L"Connected to " + network.name + L".";
        }
        events.Wait(200);
    }
    return cancel ? L"" : L"Connection timed out. Try again.";
}

std::vector<Device> GetBluetooth() {
    std::vector<Device> devices;
    auto protocols = L"System.Devices.Aep.ProtocolId:="
                     L"\"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}\" OR "
                     L"System.Devices.Aep.ProtocolId:=\"{bb7bb05e-5972-42b5-94fc-76eaa7084d49}\"";
    auto operation = Device::FindAllAsync(protocols,
        { L"System.Devices.Aep.IsConnected", L"System.Devices.Aep.IsPresent" },
        DeviceInformationKind::AssociationEndpoint);
    if (operation.wait_for(10s) != winrt::Windows::Foundation::AsyncStatus::Completed) {
        operation.Cancel();
        return devices;
    }
    for (const auto& row : operation.GetResults()) {
        auto properties = row.Properties();
        constexpr wchar_t present[] = L"System.Devices.Aep.IsPresent";
        const bool visible = !properties.HasKey(present) || winrt::unbox_value_or(properties.Lookup(present), true);
        if (!row.Name().empty() && (row.Pairing().IsPaired() || (visible && row.Pairing().CanPair())))
            devices.push_back(row);
    }
    std::stable_sort(devices.begin(), devices.end(), [](const Device& a, const Device& b) {
        return std::tuple(!a.Pairing().IsPaired(), a.Name()) < std::tuple(!b.Pairing().IsPaired(), b.Name());
    });
    return devices;
}

std::wstring Pair(const Device& device, std::shared_ptr<PairPrompt> prompt,
                  std::shared_ptr<std::atomic_bool> cancel) {
    using Kind = PairPrompt::Kind;
    auto custom = device.Pairing().Custom();
    auto token = custom.PairingRequested([prompt, cancel](const auto&, const DevicePairingRequestedEventArgs& args) {
        auto deferral = args.GetDeferral();
        try {
            const auto deadline = std::chrono::steady_clock::now() + 55s;
            {
                std::lock_guard lock(prompt->mutex);
                if (!*cancel) {
                    prompt->kind = args.PairingKind();
                    prompt->finished = false;
                    prompt->accepted.reset();
                    if (prompt->kind == Kind::DisplayPin || prompt->kind == Kind::ConfirmPinMatch)
                        prompt->pin = args.Pin().c_str();
                }
            }
            while (!*cancel && std::chrono::steady_clock::now() < deadline) {
                {
                    std::lock_guard lock(prompt->mutex);
                    if (prompt->accepted) {
                        if (*prompt->accepted) {
                            if (args.PairingKind() == Kind::ProvidePin) args.Accept(prompt->answer);
                            else args.Accept();
                        }
                        break;
                    }
                }
                std::this_thread::sleep_for(50ms);
            }
        } catch (...) {}
        {
            std::lock_guard lock(prompt->mutex);
            ClearSecret(prompt->pin);
            ClearSecret(prompt->answer);
            prompt->finished = true;
        }
        try { deferral.Complete(); } catch (...) {}
    });
    try {
        auto operation = custom.PairAsync(Kind::ConfirmOnly | Kind::DisplayPin | Kind::ProvidePin | Kind::ConfirmPinMatch);
        auto deadline = std::chrono::steady_clock::now() + 65s;
        while (!*cancel && operation.Status() == winrt::Windows::Foundation::AsyncStatus::Started &&
               std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(50ms);
        if (operation.Status() == winrt::Windows::Foundation::AsyncStatus::Started) operation.Cancel();
        auto status = operation.Status() == winrt::Windows::Foundation::AsyncStatus::Completed
            ? operation.GetResults().Status() : DevicePairingResultStatus::Failed;
        custom.PairingRequested(token);
        if (status == DevicePairingResultStatus::Paired || status == DevicePairingResultStatus::AlreadyPaired)
            return L"Paired with " + std::wstring(device.Name()) + L".";
    } catch (...) {
        custom.PairingRequested(token);
    }
    return *cancel ? L"" : L"Could not pair. Make the device discoverable and try again.";
}

RadioState GetRadio(RadioKind kind) {
    for (const auto& radio : Radio::GetRadiosAsync().get())
        if (radio.Kind() == kind) return radio.State();
    return RadioState::Unknown;
}

std::wstring SetRadio(RadioKind kind, bool on) {
    for (const auto& radio : Radio::GetRadiosAsync().get()) {
        if (radio.Kind() != kind) continue;
        auto result = radio.SetStateAsync(on ? RadioState::On : RadioState::Off).get();
        return result == RadioAccessStatus::Allowed ? L"" : L"Windows denied access to the radio.";
    }
    return L"No matching radio found.";
}

namespace {
namespace wnc = winrt::Windows::Networking::Connectivity;
namespace wnno = winrt::Windows::Networking::NetworkOperators;

wnno::NetworkOperatorTetheringManager FindTetheringManager(std::wstring& errOut) {
    try {
        wnc::ConnectionProfile profile = wnc::NetworkInformation::GetInternetConnectionProfile();
        if (!profile) {
            for (const auto& candidate : wnc::NetworkInformation::GetConnectionProfiles()) {
                if (!candidate) continue;
                if (candidate.GetNetworkConnectivityLevel() != wnc::NetworkConnectivityLevel::None) {
                    profile = candidate;
                    break;
                }
                if (!profile) profile = candidate;
            }
        }
        if (!profile) {
            errOut = L"Connect to Wi-Fi or Ethernet first to use Mobile Hotspot.";
            return nullptr;
        }
        const auto cap = wnno::NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(profile);
        using Cap = wnno::TetheringCapability;
        if (cap != Cap::Enabled) {
            if (cap == Cap::DisabledByHardwareLimitation)
                errOut = L"Wi-Fi hardware does not support Mobile Hotspot.";
            else if (cap == Cap::DisabledByGroupPolicy || cap == Cap::DisabledByOperator || cap == Cap::DisabledBySku)
                errOut = L"Mobile Hotspot is disabled by Windows policy.";
            else
                errOut = L"Mobile Hotspot is unavailable on the active connection.";
            return nullptr;
        }
        auto mgr = wnno::NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
        if (!mgr) errOut = L"Could not open Windows Mobile Hotspot.";
        return mgr;
    } catch (...) {
        errOut = L"Mobile Hotspot is unavailable right now.";
        return nullptr;
    }
}
} // namespace

HotspotInfo GetHotspot() {
    HotspotInfo info;
    auto mgr = FindTetheringManager(info.error);
    if (!mgr) {
        info.state = HotspotState::Unavailable;
        return info;
    }
    try {
        using Op = wnno::TetheringOperationalState;
        switch (mgr.TetheringOperationalState()) {
        case Op::On: info.state = HotspotState::On; break;
        case Op::Off: info.state = HotspotState::Off; break;
        case Op::InTransition: info.state = HotspotState::Busy; break;
        default: info.state = HotspotState::Unknown; break;
        }
        info.clients = mgr.ClientCount();
        info.maxClients = mgr.MaxClientCount();
        if (auto cfg = mgr.GetCurrentAccessPointConfiguration())
            info.ssid = cfg.Ssid().c_str();
    } catch (...) {
        info.state = HotspotState::Unknown;
    }
    return info;
}

std::wstring SetHotspot(bool on) {
    std::wstring err;
    auto mgr = FindTetheringManager(err);
    if (!mgr) return err;
    try {
        using St = wnno::TetheringOperationStatus;
        auto result = on ? mgr.StartTetheringAsync().get() : mgr.StopTetheringAsync().get();
        const St status = result.Status();
        if (status == St::Success || (on && status == St::AlreadyOn)) return {};
        if (status == St::WiFiDeviceOff) return L"Turn on Wi-Fi first to enable Mobile Hotspot.";
        if (status == St::BluetoothDeviceOff) return L"Turn on Bluetooth or Wi-Fi first.";
        if (status == St::NetworkLimitedConnectivity) return L"No active internet connection to share.";
        if (status == St::OperationInProgress) return L"Mobile Hotspot is already switching. Try again.";
        if (status == St::BandInterference || status == St::RadioRestriction)
            return L"Wi-Fi radio cannot host Hotspot on the current band.";
        return L"Windows could not change Mobile Hotspot.";
    } catch (...) {
        return L"Open Windows Mobile Hotspot settings to change it.";
    }
}

namespace {
std::optional<int> WmiBrightness(IWbemServices* services, std::optional<int> value) {
    if (value) {
        auto monitor = ActiveMonitor(services, L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
        if (!monitor) return {};
        Variant path;
        if (FAILED(monitor->Get(L"__PATH", 0, &path.value, nullptr, nullptr)) || path.value.vt != VT_BSTR) return {};
        winrt::com_ptr<IWbemClassObject> methods, signature, params;
        const Bstr method(L"WmiSetBrightness");
        if (FAILED(services->GetObject(Bstr(L"WmiMonitorBrightnessMethods"), 0, nullptr, methods.put(), nullptr)) ||
            FAILED(methods->GetMethod(method, 0, signature.put(), nullptr)) ||
            FAILED(signature->SpawnInstance(0, params.put()))) return {};
        Variant brightness, timeout;
        brightness.value.vt = VT_UI1;
        brightness.value.bVal = static_cast<BYTE>(std::clamp(*value, 0, 100));
        timeout.value.vt = VT_I4;
        timeout.value.lVal = 0;
        winrt::com_ptr<IWbemClassObject> output;
        Variant result;
        if (FAILED(params->Put(L"Brightness", 0, &brightness.value, 0)) ||
            FAILED(params->Put(L"Timeout", 0, &timeout.value, 0)) ||
            FAILED(services->ExecMethod(path.value.bstrVal, method, 0, nullptr, params.get(), output.put(), nullptr)) ||
            !output || FAILED(output->Get(L"ReturnValue", 0, &result.value, nullptr, nullptr)) ||
            (result.value.vt == VT_I4 && result.value.lVal != 0)) return {};
    }
    auto monitor = ActiveMonitor(services, L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    Variant result;
    if (monitor && SUCCEEDED(monitor->Get(L"CurrentBrightness", 0, &result.value, nullptr, nullptr)) &&
        result.value.vt == VT_UI1) return result.value.bVal;
    return {};
}

std::optional<int> DdcBrightness(std::optional<int> value) {
    HMONITOR monitor = MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!monitor || !GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || !count) return {};
    std::vector<PHYSICAL_MONITOR> monitors(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, monitors.data())) return {};
    std::optional<int> result;
    for (const auto& physical : monitors) {
        DWORD minVal = 0, curVal = 0, maxVal = 0;
        if (!GetMonitorBrightness(physical.hPhysicalMonitor, &minVal, &curVal, &maxVal) || maxVal <= minVal)
            continue;
        if (value) {
            const int clamped = std::clamp(*value, 0, 100);
            const DWORD target = minVal + static_cast<DWORD>(
                (static_cast<ULONGLONG>(maxVal - minVal) * clamped + 50) / 100);
            if (!SetMonitorBrightness(physical.hPhysicalMonitor, target)) continue;
            curVal = target;
        }
        result = static_cast<int>(((curVal - minVal) * 100ULL + (maxVal - minVal) / 2) / (maxVal - minVal));
        break;
    }
    DestroyPhysicalMonitors(count, monitors.data());
    return result;
}
}

std::optional<int> Brightness(std::optional<int> value) {
    winrt::com_ptr<IWbemLocator> locator;
    if (SUCCEEDED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(locator.put())))) {
        winrt::com_ptr<IWbemServices> services;
        if (SUCCEEDED(locator->ConnectServer(Bstr(L"ROOT\\WMI"), nullptr, nullptr, nullptr,
                                             WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, services.put())) &&
            SUCCEEDED(CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                        RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE))) {
            if (auto wmi = WmiBrightness(services.get(), value)) return wmi;
        }
    }
    return DdcBrightness(value);
}

}
