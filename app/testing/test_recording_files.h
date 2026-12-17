#ifndef SX_APP_TEST_RECORDING_FILES_H
#define SX_APP_TEST_RECORDING_FILES_H
#include <string>
namespace sx_app {
// 文件管理只处理任务自身拿到的实际录像路径，不扫描/删除用户录像。
class test_recording_files {
public:
    virtual ~test_recording_files() = default;
    virtual bool has_space() const;
    virtual bool absent(const std::string& path) const;
    virtual bool within_limit(const std::string& path) const;
    virtual bool erase(const std::string& path) const;
};
}
#endif
