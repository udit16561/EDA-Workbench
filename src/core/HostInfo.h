#pragma once

// v1.5 Z1/Z1b: what this PC offers a long job: cores, memory, the disks a spill folder could use, power.
// probe*() ask Windows; the choosers below are pure functions of the probed values (unit-tested with
// made-up machines).

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace eda {

enum class DiskKind { Unknown, Ssd, Hdd, Network, Removable };
const char* diskKindName(DiskKind kind);  // "SSD", "hard disk", "network drive", "removable drive", "unknown disk"

struct DriveInfo {
    std::filesystem::path folder;  // the candidate folder (the drive is the one it is on)
    DiskKind kind = DiskKind::Unknown;
    std::uint64_t freeBytes = 0, totalBytes = 0;
};

struct PowerInfo {
    bool known = false;
    bool onBattery = false;
    int batteryPercent = -1;  // -1 = no battery or unknown
    bool batterySaver = false;
};

struct HostInfo {
    unsigned physicalCores = 0, logicalCores = 0;
    std::uint64_t totalRamBytes = 0, freeRamBytes = 0;
    PowerInfo power;
};

HostInfo probeHost();
DriveInfo probeDrive(const std::filesystem::path& folder);  // kind and free space of the drive under folder
PowerInfo probePower();

// The spill folder: the fastest local drive (SSD, then unknown, then hard disk; never a network or removable
// drive) among the candidates that keeps at least `needBytes` plus a reserve free. Ties keep the order given
// (the first candidate is the session's own folder). nullopt = no candidate has room.
std::optional<DriveInfo> chooseSpillDrive(const std::vector<DriveInfo>& candidates, std::uint64_t needBytes);

// DuckDB's max_temp_directory_size for a drive: half of its free space, leaving at least 5 GiB (and 10 % of
// the drive) to Windows and other programs; at least 1 GiB when the drive has that much room at all.
std::uint64_t spillCapBytes(const DriveInfo& drive);

// "12 GiB" style value DuckDB accepts.
std::string duckdbBytes(std::uint64_t bytes);

}  // namespace eda
