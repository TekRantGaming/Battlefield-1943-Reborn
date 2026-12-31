// What kind of disk a folder lies on. For whoever reads a file ahead of time: that helps a hard disk, whose arm goes
// back and forth for every small read, and gains nothing on an SSD.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <optional>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#else
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#endif

namespace bf {

// True for a hard disk, false for an SSD or a card. Empty when the system does not say: a network drive, some raids.
// Needs no special rights and does not wake a disk that sleeps.
inline std::optional<bool> disk_seeks(const std::filesystem::path& folder) {
  if (std::getenv("BF_DEV_SLOW_DISK")) return true;  // a test plays one (port/app/reborn_side/slow_disk.cpp)
#if defined(_WIN32)
  wchar_t mount[MAX_PATH + 1], name[64];
  if (!GetVolumePathNameW(folder.c_str(), mount, MAX_PATH + 1) || !GetVolumeNameForVolumeMountPointW(mount, name, 64))
    return {};
  std::wstring volume = name;
  volume.pop_back();  // the volume, not its first folder
  const HANDLE disk =
      CreateFileW(volume.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (disk == INVALID_HANDLE_VALUE) return {};
  STORAGE_PROPERTY_QUERY question{};
  question.PropertyId = StorageDeviceSeekPenaltyProperty;
  question.QueryType = PropertyStandardQuery;
  DEVICE_SEEK_PENALTY_DESCRIPTOR answer{};
  DWORD bytes = 0;
  const bool known = DeviceIoControl(disk, IOCTL_STORAGE_QUERY_PROPERTY, &question, sizeof(question), &answer,
                                     sizeof(answer), &bytes, nullptr) &&
                     bytes >= sizeof(answer);
  CloseHandle(disk);
  if (!known) return {};
  return answer.IncursSeekPenalty != 0;
#else
  struct stat place {};
  if (stat(folder.c_str(), &place)) return {};
  const std::string block = "/sys/dev/block/" + std::to_string(major(place.st_dev)) + ":" + std::to_string(minor(place.st_dev));
  for (const char* const at : {"/queue/rotational", "/../queue/rotational"}) {  // of the disk, of a part of it
    if (std::FILE* const file = std::fopen((block + at).c_str(), "r")) {
      const int answer = std::fgetc(file);
      std::fclose(file);
      if (answer == '0' || answer == '1') return answer == '1';
    }
  }
  return {};
#endif
}

}  // namespace bf
