#include "core/HostInfo.h"

#include <algorithm>
#include <system_error>

#include "core/ProcessMetrics.h"

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

namespace eda {

namespace {
constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;

int rank(DiskKind kind) {  // lower is faster; network and removable drives are never chosen
    switch (kind) {
        case DiskKind::Ssd: return 0;
        case DiskKind::Unknown: return 1;
        case DiskKind::Hdd: return 2;
        default: return 99;
    }
}

std::uint64_t reserveFor(const DriveInfo& d) { return std::max<std::uint64_t>(5 * kGiB, d.totalBytes / 10); }
}  // namespace

const char* diskKindName(DiskKind kind) {
    switch (kind) {
        case DiskKind::Ssd: return "SSD";
        case DiskKind::Hdd: return "hard disk";
        case DiskKind::Network: return "network drive";
        case DiskKind::Removable: return "removable drive";
        default: return "unknown disk";
    }
}

std::optional<DriveInfo> chooseSpillDrive(const std::vector<DriveInfo>& candidates, std::uint64_t needBytes) {
    std::optional<DriveInfo> best;
    for (const DriveInfo& d : candidates) {
        if (rank(d.kind) >= 99) continue;
        if (d.freeBytes < needBytes + reserveFor(d)) continue;
        if (!best || rank(d.kind) < rank(best->kind)) best = d;
    }
    return best;
}

std::uint64_t spillCapBytes(const DriveInfo& d) {
    const std::uint64_t reserve = reserveFor(d);
    if (d.freeBytes <= reserve) return std::min<std::uint64_t>(kGiB, d.freeBytes / 2);
    return std::max<std::uint64_t>(kGiB, std::min(d.freeBytes / 2, d.freeBytes - reserve));
}

std::string duckdbBytes(std::uint64_t bytes) { return std::to_string(bytes / (1024ull * 1024ull)) + "MiB"; }

#ifdef _WIN32
namespace {
DiskKind seekPenalty(const std::wstring& root) {  // root like L"C:"
    const std::wstring device = L"\\\\.\\" + root;
    // 0 access rights: enough for the storage property query, no administrator rights needed
    HANDLE h = CreateFileW(device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return DiskKind::Unknown;
    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceSeekPenaltyProperty;
    query.QueryType = PropertyStandardQuery;
    DEVICE_SEEK_PENALTY_DESCRIPTOR desc{};
    DWORD got = 0;
    const BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), &desc, sizeof(desc), &got, nullptr);
    CloseHandle(h);
    if (!ok || got < sizeof(desc)) return DiskKind::Unknown;
    return desc.IncursSeekPenalty ? DiskKind::Hdd : DiskKind::Ssd;
}
}  // namespace

DriveInfo probeDrive(const std::filesystem::path& folder) {
    DriveInfo d;
    d.folder = folder;
    std::error_code ec;
    std::filesystem::path probe = folder;
    while (!probe.empty() && !std::filesystem::exists(probe, ec) && probe.has_parent_path() && probe.parent_path() != probe) probe = probe.parent_path();
    ULARGE_INTEGER freeToCaller{}, total{}, totalFree{};
    if (GetDiskFreeSpaceExW(probe.wstring().c_str(), &freeToCaller, &total, &totalFree)) {
        d.freeBytes = freeToCaller.QuadPart;
        d.totalBytes = total.QuadPart;
    }
    const std::wstring rootName = std::filesystem::absolute(folder, ec).root_name().wstring();  // L"C:" or L"\\\\server\\share"
    if (rootName.size() >= 2 && rootName[0] == L'\\') {
        d.kind = DiskKind::Network;
        return d;
    }
    switch (GetDriveTypeW((rootName + L"\\").c_str())) {
        case DRIVE_REMOTE: d.kind = DiskKind::Network; break;
        case DRIVE_REMOVABLE: d.kind = DiskKind::Removable; break;
        case DRIVE_FIXED: d.kind = seekPenalty(rootName); break;
        default: d.kind = DiskKind::Unknown;
    }
    return d;
}

PowerInfo probePower() {
    PowerInfo p;
    SYSTEM_POWER_STATUS s{};
    if (!GetSystemPowerStatus(&s)) return p;
    p.known = s.ACLineStatus != 255;
    p.onBattery = s.ACLineStatus == 0;
    p.batteryPercent = (s.BatteryFlag & 128) || s.BatteryLifePercent == 255 ? -1 : int(s.BatteryLifePercent);
    p.batterySaver = s.SystemStatusFlag == 1;
    return p;
}
#else
DriveInfo probeDrive(const std::filesystem::path& folder) {
    DriveInfo d;
    d.folder = folder;
    std::error_code ec;
    const auto sp = std::filesystem::space(folder, ec);
    if (!ec) d.freeBytes = sp.available, d.totalBytes = sp.capacity;
    return d;
}
PowerInfo probePower() { return {}; }
#endif

HostInfo probeHost() {
    const SystemInfo si = querySystemInfo();
    HostInfo h;
    h.physicalCores = si.physicalCores;
    h.logicalCores = si.logicalCores;
    h.totalRamBytes = si.totalRamBytes;
    h.freeRamBytes = si.availableRamBytes;
    h.power = probePower();
    return h;
}

}  // namespace eda
