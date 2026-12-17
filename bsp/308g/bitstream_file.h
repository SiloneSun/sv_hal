#ifndef BSP_308G_BITSTREAM_FILE_H
#define BSP_308G_BITSTREAM_FILE_H

#include "raw_bitstream_file.h"
#include "sv_element_customize.h"

namespace bsp_308g {

// 复用 sv_element 的软件回调输入；文件打开、写入和收尾由本地实现维护。
class bitstream_file final : public sv::sv_element_customize {
public:
    explicit bitstream_file(const std::string& name);
    ~bitstream_file() override;
    bool set_path(const std::string& path);
    bool start() override;
    std::string created_path() const { return m_file.created_path(); }
    bool stop() override;
protected:
    bool can_connected(std::shared_ptr<sv::sv_port_out> upstream,
                       std::shared_ptr<sv::sv_port_in> input) override;
    void data_cb_custom(int port, mem_pool::buf_ptr buffer) override;
private:
    static constexpr int kInputPort = 0;
    static constexpr int kInputCount = 1;
    static constexpr int kOutputCount = 0;
    raw_bitstream_file m_file;
};

}
#endif
