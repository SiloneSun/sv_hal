#include "raw_bitstream_file.h"
#include "utils/logging.h"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace bsp_308g {

raw_bitstream_file::~raw_bitstream_file()
{
    if (!stop()) { stop(); }
}

bool raw_bitstream_file::set_path(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fd >= 0 || m_cleanup_retry_required || path.empty() ||
        path.find('\0') != std::string::npos) {
        // 状态由当前锁保护；仅失败时记录，不读取或修改文件内容。
        SV_LOG_ERROR("bsp.bitstream", "308G raw file set_path rejected: fd=%d cleanup_retry=%d accepting=%d incomplete=%d created=%d empty=%d embedded_nul=%d old_path=%s",
                     m_fd, m_cleanup_retry_required, m_accepting, m_incomplete, m_created,
                     path.empty(), path.find('\0') != std::string::npos, m_path.c_str());
        return false;
    }
    m_path = path;
    m_created = false;
    return true;
}

std::string raw_bitstream_file::created_path() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_created ? m_path : std::string{};
}

bool raw_bitstream_file::start()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fd >= 0 || m_cleanup_retry_required || m_path.empty()) { return false; }
    // 检查与创建是同一原子操作，不依赖 app 预先检查路径是否存在。
    const auto fd = ::open(m_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) {
        SV_LOG_ERROR("bsp.bitstream", "308G bitstream file: open '%s' failed, errno=%d", m_path.c_str(), errno);
        return false;
    }
    m_fd = fd;
    m_created = true;
    m_accepting = true;
    m_incomplete = false;
    return true;
}

void raw_bitstream_file::record_error(const char* operation, int error)
{
    // 调用方持有文件锁；第一次错误后关闭接收入口，避免持续刷屏。
    if (!m_incomplete) {
        SV_LOG_ERROR("bsp.bitstream", "308G bitstream file: %s '%s' failed, errno=%d; recording incomplete",
             operation, m_path.c_str(), error);
    }
    m_incomplete = true;
    m_accepting = false;
    return;
}

bool raw_bitstream_file::append(const void* data, std::size_t size)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_accepting || m_fd < 0) { return false; }
    if (!size) { return true; }
    if (!data) { record_error("invalid buffer", EINVAL); return false; }
    auto* current = static_cast<const char*>(data);
    while (size) {
        const auto written = ::write(m_fd, current, size);
        if (written < 0 && errno == EINTR) { continue; }
        if (written <= 0) {
            record_error("write", written < 0 ? errno : EIO);
            return false;
        }
        current += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

bool raw_bitstream_file::stop()
{
    // 与 append 共用锁，取得锁时本节点已经接受的同步写入均已结束。
    std::lock_guard<std::mutex> lock(m_mutex);
    m_accepting = false;
    if (m_fd < 0) {
        if (m_cleanup_retry_required) {
            SV_LOG_WARN("bsp.bitstream", "308G bitstream file: cleanup complete for incomplete recording '%s'", m_path.c_str());
            m_cleanup_retry_required = false;
        }
        return true;
    }
    int synced;
    do { synced = ::fsync(m_fd); } while (synced < 0 && errno == EINTR);
    if (synced < 0) { record_error("fsync", errno); }
    const auto fd = m_fd;
    m_fd = -1;
    // Linux close 出错（含 EINTR）时描述符也已释放；不能重试而误关复用后的 fd。
    if (::close(fd) < 0) { record_error("close", errno); }
    if (m_incomplete) {
        SV_LOG_ERROR("bsp.bitstream", "308G bitstream file: recording incomplete '%s'; stop reports failure", m_path.c_str());
        m_cleanup_retry_required = true;
        return false;
    }
    return true;
}

}
