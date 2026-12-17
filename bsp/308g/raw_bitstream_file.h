#ifndef BSP_308G_RAW_BITSTREAM_FILE_H
#define BSP_308G_RAW_BITSTREAM_FILE_H

#include <cstddef>
#include <mutex>
#include <string>

namespace bsp_308g {

// 同步文件写入，不依赖 SDK、不拥有编码数据，不新增队列或线程。
class raw_bitstream_file final {
public:
    ~raw_bitstream_file();
    bool set_path(const std::string& path);
    bool start();
    std::string created_path() const;
    bool append(const void* data, std::size_t size);
    // 首次反馈写入/同步/关闭错误；再次调用只完成清理确认，不抹去此前错误日志。
    bool stop();
private:
    void record_error(const char* operation, int error);
    mutable std::mutex m_mutex;
    bool m_created = false;
    std::string m_path;
    int m_fd = -1;
    bool m_accepting = false;
    bool m_incomplete = false;
    bool m_cleanup_retry_required = false;
};

}
#endif
