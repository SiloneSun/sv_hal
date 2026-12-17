#ifndef HAL_BITSTREAM_SINK_H
#define HAL_BITSTREAM_SINK_H

#include "hal_base_node.h"
#include <string>

namespace hal {

// 编码裸码流文件节点，不提供 MP4 封装，也不要求 app 逐包搬运数据。
class hal_bitstream_sink : public node {
public:
    ~hal_bitstream_sink() override = default;
    // 停止状态下设置下一次 start 的路径；复制路径，不保留调用方引用。
    // set_path 不创建文件；start 排他创建新文件，不覆盖/追加已有文件。
    // 创建失败必须返回错误，不能仅依赖 app 的存在性检查避免覆盖。
    virtual std::int32_t set_path(const std::string& path) = 0;
    // 可选的实际文件创建查询：成功返回时空路径表示本次set_path后尚未创建文件。
    // 必须在排他创建真正成功后记录，stop后保留，下一次set_path成功时清除。
    // start后续失败但已创建文件时仍须可查；不支持时调用方不能据候选路径删除文件。
    virtual std::int32_t get_created_path(std::string&) const { return CONTROL_UNSUPPORTED; }
    // pipeline 先停止上游 VENC，确认不再交付码流，再调用本节点 stop。
    // stop 关闭接收入口，等待已接受的数据写完，再关闭文件；
    // 无论同步写入或内部异步队列，成功返回后均不得再使用本次文件。
    // 写入/收尾失败须反馈，保留必要清理状态供重试，不得静默丢弃后报告成功。
    // 首次 stop 必须反馈本次写入错误；随后 stop 重试可以只确认资源已清理，
    // 其成功不代表此前录像完整，调用方不得丢弃第一次错误结果。
    // stop 保留准备资源供再次 start；不要求 HAL 或 app 搬运编码数据。
    // 目录选择、命名和编码格式选择由 app 负责，不根据后缀推断编码格式。

protected:
    hal_bitstream_sink(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif
