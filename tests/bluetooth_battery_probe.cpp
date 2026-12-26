// DeskPulse Bluetooth battery/charging diagnostic probe (read-only).
// Development tool: enumerates connected classic + BLE devices and prints raw
// battery percentages and any OS/GATT charging status. It never pairs, connects
// manually, disconnects, writes characteristics or changes Bluetooth settings.

#include <windows.h>
#include <setupapi.h>
#include <devpropdef.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <cstdio>
#include <string>
#include <vector>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Power.h>
#include <winrt/Windows.System.Power.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {

std::string Utf8(const wchar_t* s) {
    if (!s || !*s) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n - 1, nullptr, nullptr);
    return out;
}
std::string Utf8(const std::wstring& s) { return Utf8(s.c_str()); }

std::string GuidStr(const GUID& g) {
    wchar_t b[64]{};
    swprintf_s(b, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g.Data1, g.Data2, g.Data3,
              g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return Utf8(b);
}

std::string BytesHex(const std::vector<uint8_t>& v) {
    std::string out;
    char b[8];
    for (uint8_t x : v) {
        snprintf(b, sizeof(b), "%02X ", x);
        out += b;
    }
    if (!out.empty()) out.pop_back();
    return out;
}

std::vector<uint8_t> ReadBuffer(const winrt::Windows::Storage::Streams::IBuffer& buf) {
    std::vector<uint8_t> bytes;
    if (!buf) return bytes;
    const uint32_t len = buf.Length();
    bytes.resize(len);
    if (len) {
        winrt::Windows::Storage::Streams::DataReader r = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buf);
        for (uint32_t i = 0; i < len; ++i) bytes[i] = r.ReadByte();
    }
    return bytes;
}

const wchar_t* BatteryStatusName(winrt::Windows::System::Power::BatteryStatus s) {
    using winrt::Windows::System::Power::BatteryStatus;
    switch (s) {
        case BatteryStatus::NotPresent: return L"NotPresent";
        case BatteryStatus::Discharging: return L"Discharging";
        case BatteryStatus::Idle: return L"Idle";
        case BatteryStatus::Charging: return L"Charging";
        default: return L"Unknown";
    }
}

void ProbePowerBattery(const wchar_t* label, const winrt::hstring& id) {
    const std::string labelU = Utf8(label);
    try {
        using winrt::Windows::Devices::Power::Battery;
        auto battery = Battery::FromIdAsync(id).get();
        if (!battery) {
            std::printf("    Battery::FromIdAsync(%s): NULL\n", labelU.c_str());
            return;
        }
        auto report = battery.GetReport();
        if (!report) {
            std::printf("    Battery::FromIdAsync(%s): report NULL\n", labelU.c_str());
            return;
        }
        const auto full = report.FullChargeCapacityInMilliwattHours();
        const auto remaining = report.RemainingCapacityInMilliwattHours();
        const auto rate = report.ChargeRateInMilliwatts();
        std::printf("    Battery::FromIdAsync(%s): status=%s(0x%X) full=%d remaining=%d rate=%d\n",
                    labelU.c_str(), Utf8(BatteryStatusName(report.Status())).c_str(),
                    static_cast<unsigned>(report.Status()),
                    full ? full.Value() : -1, remaining ? remaining.Value() : -1,
                    rate ? rate.Value() : -1);
    } catch (const winrt::hresult_error& e) {
        std::printf("    Battery::FromIdAsync(%s): HRESULT 0x%08X\n", labelU.c_str(),
                    static_cast<unsigned>(e.code().value));
    } catch (...) {
        std::printf("    Battery::FromIdAsync(%s): exception\n", labelU.c_str());
    }
}

void ProbeClassic(const winrt::Windows::Devices::Enumeration::DeviceInformation& info) {
    using namespace winrt::Windows::Devices::Bluetooth;
    try {
        auto dev = BluetoothDevice::FromIdAsync(info.Id()).get();
        if (!dev) {
            std::printf("    classic BluetoothDevice: NULL\n");
        } else {
            std::printf("    classic BluetoothDevice: address=%012llX connStatus=%d\n",
                        static_cast<unsigned long long>(dev.BluetoothAddress()),
                        static_cast<int>(dev.ConnectionStatus()));
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("    classic BluetoothDevice: HRESULT 0x%08X\n", static_cast<unsigned>(e.code().value));
    }
    ProbePowerBattery(L"classic-id", info.Id());
}

void ProbeBle(const winrt::Windows::Devices::Enumeration::DeviceInformation& info) {
    using namespace winrt::Windows::Devices::Bluetooth;
    namespace Gatt = winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
    try {
        auto dev = BluetoothLEDevice::FromIdAsync(info.Id()).get();
        if (!dev) {
            std::printf("    BLE device: NULL\n");
        } else {
            std::printf("    BLE device: connStatus=%d address=%012llX\n",
                        static_cast<int>(dev.ConnectionStatus()),
                        static_cast<unsigned long long>(dev.BluetoothAddress()));
            for (int cache = 0; cache < 2; ++cache) {
                const auto mode = cache == 0 ? BluetoothCacheMode::Cached : BluetoothCacheMode::Uncached;
                const char* cacheName = cache == 0 ? "Cached" : "Uncached";
                try {
                    auto sr = dev.GetGattServicesForUuidAsync(Gatt::GattServiceUuids::Battery(), mode).get();
                    std::printf("    GATT 0x180F (%s): status=%d services=%u\n", cacheName,
                                static_cast<int>(sr.Status()), sr.Services().Size());
                    if (sr.Status() != Gatt::GattCommunicationStatus::Success || sr.Services().Size() == 0) continue;
                    auto service = sr.Services().GetAt(0);
                    auto cr = service.GetCharacteristicsAsync(mode).get();
                    std::printf("      characteristics (%s): status=%d count=%u\n", cacheName,
                                static_cast<int>(cr.Status()), cr.Characteristics().Size());
                    if (cr.Status() != Gatt::GattCommunicationStatus::Success) continue;
                    for (uint32_t i = 0; i < cr.Characteristics().Size(); ++i) {
                        auto ch = cr.Characteristics().GetAt(i);
                        const GUID u = ch.Uuid();
                        const auto props = ch.CharacteristicProperties();
                        std::printf("      char %s props=0x%X\n", GuidStr(u).c_str(),
                                    static_cast<unsigned>(props));
                        if (static_cast<uint32_t>(props) & 0x02u) {  // Read
                            try {
                                auto vr = ch.ReadValueAsync(mode).get();
                                auto bytes = vr.Status() == Gatt::GattCommunicationStatus::Success
                                                 ? ReadBuffer(vr.Value()) : std::vector<uint8_t>{};
                                const std::string hex = BytesHex(bytes);
                                std::printf("        read(%s): status=%d len=%u bytes=[%s] dec=%u\n", cacheName,
                                            static_cast<int>(vr.Status()), static_cast<unsigned>(bytes.size()),
                                            hex.c_str(), bytes.empty() ? 0u : static_cast<unsigned>(bytes[0]));
                            } catch (const winrt::hresult_error& e) {
                                std::printf("        read(%s): HRESULT 0x%08X\n", cacheName,
                                            static_cast<unsigned>(e.code().value));
                            }
                        }
                    }
                } catch (const winrt::hresult_error& e) {
                    std::printf("    GATT 0x180F (%s): HRESULT 0x%08X\n", cacheName,
                                static_cast<unsigned>(e.code().value));
                }
            }
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("    BLE device: HRESULT 0x%08X\n", static_cast<unsigned>(e.code().value));
    }
    ProbePowerBattery(L"ble-id", info.Id());
}

void PrintDeviceProperties(const winrt::Windows::Devices::Enumeration::DeviceInformation& info) {
    using winrt::Windows::Foundation::IPropertyValue;
    using winrt::Windows::Foundation::PropertyType;
    try {
        auto props = info.Properties();
        std::printf("    properties=%u\n", props.Size());
        for (auto const& kv : props) {
            const std::string key = Utf8(std::wstring(kv.Key().c_str()));
            std::printf("      %s = ", key.c_str());
            auto pv = kv.Value() ? kv.Value().try_as<IPropertyValue>() : nullptr;
            if (!pv) {
                std::printf("(non-IPropertyValue)\n");
            } else {
                switch (pv.Type()) {
                    case PropertyType::UInt8:
                        std::printf("%u (UInt8)\n", static_cast<unsigned>(pv.GetUInt8())); break;
                    case PropertyType::Int32:
                        std::printf("%d (Int32)\n", pv.GetInt32()); break;
                    case PropertyType::UInt32:
                        std::printf("%u (UInt32)\n", pv.GetUInt32()); break;
                    case PropertyType::UInt64:
                        std::printf("%llu (UInt64)\n", static_cast<unsigned long long>(pv.GetUInt64())); break;
                    case PropertyType::Boolean:
                        std::printf("%s (Boolean)\n", pv.GetBoolean() ? "true" : "false"); break;
                    case PropertyType::String:
                        std::printf("\"%s\" (String)\n", Utf8(std::wstring(pv.GetString().c_str())).c_str()); break;
                    default:
                        std::printf("(PropertyType %d)\n", static_cast<int>(pv.Type())); break;
                }
            }
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("    properties: HRESULT 0x%08X\n", static_cast<unsigned>(e.code().value));
    } catch (...) {
        std::printf("    properties: exception\n");
    }
}

void ProbeAllGattServices(const winrt::Windows::Devices::Bluetooth::BluetoothLEDevice& dev) {
    namespace Gatt = winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
    using winrt::Windows::Devices::Bluetooth::BluetoothCacheMode;
    try {
        auto sr = dev.GetGattServicesAsync(BluetoothCacheMode::Cached).get();
        std::printf("    all GATT services (Cached): status=%d count=%u\n",
                    static_cast<int>(sr.Status()), sr.Services().Size());
        if (sr.Status() != Gatt::GattCommunicationStatus::Success) return;
        for (uint32_t i = 0; i < sr.Services().Size(); ++i) {
            auto svc = sr.Services().GetAt(i);
            std::printf("      service %s\n", GuidStr(svc.Uuid()).c_str());
            auto cr = svc.GetCharacteristicsAsync(BluetoothCacheMode::Cached).get();
            if (cr.Status() != Gatt::GattCommunicationStatus::Success) continue;
            for (uint32_t j = 0; j < cr.Characteristics().Size(); ++j) {
                auto ch = cr.Characteristics().GetAt(j);
                std::printf("        char %s props=0x%X\n", GuidStr(ch.Uuid()).c_str(),
                            static_cast<unsigned>(ch.CharacteristicProperties()));
            }
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("    all GATT services: HRESULT 0x%08X\n", static_cast<unsigned>(e.code().value));
    } catch (...) {
        std::printf("    all GATT services: exception\n");
    }
}

void Enumerate(const wchar_t* label, const winrt::hstring& selector, bool ble) {
    using winrt::Windows::Devices::Enumeration::DeviceInformation;
    try {
        auto infos = DeviceInformation::FindAllAsync(selector).get();
        std::printf("[%s] connected devices: %u\n", Utf8(label).c_str(), infos.Size());
        for (uint32_t i = 0; i < infos.Size(); ++i) {
            auto info = infos.GetAt(i);
            const std::string name = Utf8(std::wstring(info.Name().c_str()));
            const std::string id = Utf8(std::wstring(info.Id().c_str()));
            std::printf("  device[%u]: name=\"%s\"\n    Id=\"%s\" kind=%d enabled=%d\n",
                        i, name.c_str(), id.c_str(), static_cast<int>(info.Kind()),
                        info.IsEnabled() ? 1 : 0);
            PrintDeviceProperties(info);
            if (ble) {
                ProbeAllGattServices(winrt::Windows::Devices::Bluetooth::BluetoothLEDevice::FromIdAsync(info.Id()).get());
                ProbeBle(info);
            } else {
                ProbeClassic(info);
            }
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("[%s] enumeration HRESULT 0x%08X\n", Utf8(label).c_str(),
                    static_cast<unsigned>(e.code().value));
    }
}

void ProbeBatteryIdsFromUsb(const std::wstring& hidPath);

void ProbeHidDevices() {
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO set = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    std::printf("[HID collections] query=%s\n", set != INVALID_HANDLE_VALUE ? "ok" : "failed");
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hidGuid, i, &iface); ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &need, nullptr);
        if (need == 0) continue;
        std::vector<uint8_t> buf(need);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, &need, nullptr)) continue;
        const std::wstring path = detail->DevicePath;
        const std::string pathU = Utf8(path);
        std::string pathLower = pathU;
        for (char& ch : pathLower) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        if (pathLower.find("vid_3434") == std::string::npos && pathLower.find("pid_0c50") == std::string::npos) continue;
        HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            std::printf("  HID path=\"%s\" open failed err=%lu\n", pathU.c_str(), GetLastError());
            continue;
        }
        HIDD_ATTRIBUTES attr{};
        attr.Size = sizeof(attr);
        HidD_GetAttributes(h, &attr);
        PHIDP_PREPARSED_DATA pp = nullptr;
        HIDP_CAPS caps{};
        std::printf("  HID path=\"%s\" VID=%04X PID=%04X\n", pathU.c_str(), attr.VendorID, attr.ProductID);
        if (HidD_GetPreparsedData(h, &pp) && pp) {
            if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                std::printf("    caps: UsagePage=0x%04X Usage=0x%04X InputLen=%u OutputLen=%u FeatureLen=%u\n",
                            caps.UsagePage, caps.Usage, caps.InputReportByteLength, caps.OutputReportByteLength,
                            caps.FeatureReportByteLength);
                auto dumpCaps = [&](HIDP_REPORT_TYPE type, const char* name) {
                    USHORT n = caps.NumberInputValueCaps;
                    if (type == HidP_Feature) n = caps.NumberFeatureValueCaps;
                    else if (type == HidP_Output) n = caps.NumberOutputValueCaps;
                    if (n == 0) return;
                    std::vector<HIDP_VALUE_CAPS> vc(n);
                    if (HidP_GetValueCaps(type, vc.data(), &n, pp) != HIDP_STATUS_SUCCESS) return;
                    for (USHORT k = 0; k < n && k < 32; ++k) {
                        const HIDP_VALUE_CAPS& c = vc[k];
                        std::printf("      %s value: reportId=%u UsagePage=0x%04X Usage=0x%04X bits=%u count=%u\n",
                                    name, c.ReportID, c.UsagePage,
                                    c.IsRange ? c.Range.UsageMin : c.NotRange.Usage, c.BitSize, c.ReportCount);
                    }
                };
                dumpCaps(HidP_Input, "input");
                dumpCaps(HidP_Feature, "feature");
                dumpCaps(HidP_Output, "output");
            }
            HidD_FreePreparsedData(pp);
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    ProbeBatteryIdsFromUsb(std::wstring());
}

void ProbeBatteryIdsFromUsb(const std::wstring&) {
    try {
        using winrt::Windows::Devices::Power::Battery;
        auto sel = Battery::GetDeviceSelector();
        std::printf("    Battery::GetDeviceSelector()=\"%s\"\n", Utf8(std::wstring(sel.c_str())).c_str());
        auto infos = winrt::Windows::Devices::Enumeration::DeviceInformation::FindAllAsync(sel).get();
        std::printf("    Battery selector devices: %u\n", infos.Size());
        for (uint32_t i = 0; i < infos.Size(); ++i) {
            auto info = infos.GetAt(i);
            std::printf("      battery device: name=\"%s\" id=\"%s\"\n",
                        Utf8(std::wstring(info.Name().c_str())).c_str(),
                        Utf8(std::wstring(info.Id().c_str())).c_str());
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("    Battery selector: HRESULT 0x%08X\n", static_cast<unsigned>(e.code().value));
    } catch (...) {
        std::printf("    Battery selector: exception\n");
    }
}

void ProbeBatteryServiceRegistry() {
    // Read-only dump of PKEY_Bluetooth_Battery across present BTHENUM/BTHLE devnodes.
    static const DEVPROPKEY kPkeyBluetoothBattery = {
        {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};
    HDEVINFO set = SetupDiGetClassDevsExW(nullptr, L"BTHENUM", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT,
                                          nullptr, nullptr, nullptr);
    std::printf("[PKEY_Bluetooth_Battery BTHENUM devnodes] query=%s\n", set != INVALID_HANDLE_VALUE ? "ok" : "failed");
    if (set != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA data{};
        data.cbSize = sizeof(data);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); ++i) {
            wchar_t iid[512]{};
            if (!SetupDiGetDeviceInstanceIdW(set, &data, iid, ARRAYSIZE(iid), nullptr)) continue;
            DEVPROPTYPE type = 0;
            BYTE value = 0;
            DWORD required = 0;
            if (SetupDiGetDevicePropertyW(set, &data, &kPkeyBluetoothBattery, &type, &value, sizeof(value),
                                          &required, 0)) {
                std::printf("  %s -> type=%lu value=%u\n", Utf8(iid).c_str(), type, value);
            } else if (GetLastError() != ERROR_NOT_FOUND) {
                std::printf("  %s -> property error %lu\n", Utf8(iid).c_str(), GetLastError());
            }
        }
        SetupDiDestroyDeviceInfoList(set);
    }
}

}  // namespace

int wmain() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::printf("DeskPulse Bluetooth battery diagnostic probe — %04u-%02u-%02u %02u:%02u:%02u local\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    using winrt::Windows::Devices::Bluetooth::BluetoothDevice;
    using winrt::Windows::Devices::Bluetooth::BluetoothLEDevice;
    using winrt::Windows::Devices::Bluetooth::BluetoothConnectionStatus;
    Enumerate(L"classic-connected",
              BluetoothDevice::GetDeviceSelectorFromConnectionStatus(BluetoothConnectionStatus::Connected), false);
    Enumerate(L"ble-connected",
              BluetoothLEDevice::GetDeviceSelectorFromConnectionStatus(BluetoothConnectionStatus::Connected), true);
    ProbeHidDevices();
    ProbeBatteryServiceRegistry();
    winrt::uninit_apartment();
    return 0;
}
