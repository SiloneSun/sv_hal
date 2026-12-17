#include "test_recording_files.h"
#include <cerrno>
#include <cstdint>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace sx_app {
namespace {
constexpr std::uint64_t kMinimumFreeBytes = 32u * 1024u * 1024u;
constexpr std::uint64_t kMaximumRecordingBytes = 8u * 1024u * 1024u;
bool owned_recording_path(const std::string& path)
{
    const auto prefix = path.rfind("/sdcard/record_", 0) == 0 ? 8u :
                        path.rfind("/tmp/record_", 0) == 0 ? 5u : 0u;
    return prefix && path.find('/', prefix) == std::string::npos && path.find("..") == std::string::npos;
}
}
bool test_recording_files::has_space() const
{
    struct stat metadata{};
    const char* directory = "/tmp";
    if (::stat("/sdcard", &metadata) == 0) {
        if (S_ISDIR(metadata.st_mode)) { directory = "/sdcard"; }
    } else if (errno != ENOENT) { return false; }
    struct statvfs space{};
    if (::statvfs(directory, &space) != 0 || !space.f_frsize) { return false; }
    // 比较块数，避免乘法溢出。
    return space.f_bavail >= (kMinimumFreeBytes + space.f_frsize - 1) / space.f_frsize;
}
bool test_recording_files::absent(const std::string& path) const
{
    if (!owned_recording_path(path)) { return false; }
    struct stat info{};
    return ::lstat(path.c_str(), &info) != 0 && errno == ENOENT;
}

bool test_recording_files::within_limit(const std::string& path) const
{
    if (path.empty()) { return true; }
    if (!owned_recording_path(path)) { return false; }
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0) { return errno == ENOENT; }
    return S_ISREG(info.st_mode) && info.st_size >= 0 &&
           static_cast<std::uint64_t>(info.st_size) <= kMaximumRecordingBytes;
}
bool test_recording_files::erase(const std::string& path) const
{
    if (path.empty()) { return true; }
    if (!owned_recording_path(path)) { return false; }
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0) { return errno == ENOENT; }
    return S_ISREG(info.st_mode) && (::unlink(path.c_str()) == 0 || errno == ENOENT);
}
}
