#pragma once

#include <windows.h>
#include <wlanapi.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Radios.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace quick {

struct Network {
    GUID adapter{};
    DOT11_SSID ssid{};
    DOT11_AUTH_ALGORITHM auth{};
    DOT11_CIPHER_ALGORITHM cipher{};
    std::wstring name, profile;
    ULONG signal = 0;
    bool connected = false;
    bool connectable = false;
    bool open = false;
    bool personal = false;
};

struct WifiList {
    std::vector<Network> rows;
    std::wstring status;
    bool locationAccessDenied = false;
};

struct PairPrompt {
    using Kind = winrt::Windows::Devices::Enumeration::DevicePairingKinds;
    std::mutex mutex;
    Kind kind = Kind::None;
    std::wstring pin;
    std::optional<bool> accepted;
    std::wstring answer;
    bool finished = false;
};

using Device = winrt::Windows::Devices::Enumeration::DeviceInformation;
using RadioKind = winrt::Windows::Devices::Radios::RadioKind;
using RadioState = winrt::Windows::Devices::Radios::RadioState;

enum class HotspotState { Unknown, On, Off, Busy, Unavailable };
struct HotspotInfo {
    HotspotState state = HotspotState::Unknown;
    unsigned clients = 0;
    unsigned maxClients = 8;
    std::wstring ssid;
    std::wstring error;
};

WifiList GetWifi(bool scan, const std::atomic_bool& cancel);
std::wstring Connect(const Network& network, std::wstring& password, bool remember, const std::atomic_bool& cancel);
std::vector<Device> GetBluetooth();
std::wstring Pair(const Device& device, std::shared_ptr<PairPrompt> prompt,
                  std::shared_ptr<std::atomic_bool> cancel);
RadioState GetRadio(RadioKind kind);
std::wstring SetRadio(RadioKind kind, bool on);
HotspotInfo GetHotspot();
std::wstring SetHotspot(bool on);
std::optional<int> Brightness(std::optional<int> value = std::nullopt);
void ClearSecret(std::wstring& secret);

}
