#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
namespace sv { class sv_element; class sv_vif; class sv_isp; class sv_scl; class sv_custom_pull_phy; }
namespace see0115 {
class element_control;
class sv_preview_isp;
class sv_linux_fb;
enum class preview_role : unsigned { sensor, isp, scl, linux_fb };
// One fixed SEE0115 hardware chain, shared by the four adaptor endpoints.
// Control calls are serialized by the application, frames run on the pull thread.
class preview_session {
public:
    preview_session();
    ~preview_session();
    std::int8_t init(preview_role role);
    std::int8_t deinit(preview_role role);
    std::int8_t start(preview_role role);
    std::int8_t stop(preview_role role);
    std::int8_t connect(preview_role from, preview_role to);
    std::int8_t disconnect(preview_role from, preview_role to);
    std::int32_t set_output_size(std::uint32_t width, std::uint32_t height);
    std::int32_t set_device(const std::string& path);
private:
    bool prepare();
    void release();
    std::shared_ptr<sv::sv_element> native(preview_role role);
    std::array<bool, 4> m_initialized{};
    std::array<bool, 4> m_started{};
    std::array<bool, 3> m_connected{};
    std::unique_ptr<element_control> m_control;
    std::shared_ptr<sv::sv_vif> m_vif;
    std::shared_ptr<sv_preview_isp> m_isp;
    std::shared_ptr<sv::sv_scl> m_scl;
    std::shared_ptr<sv::sv_custom_pull_phy> m_pull; // HAL output 0 -> native SCL output 1.
    std::shared_ptr<sv_linux_fb> m_fb;
    bool m_pull_started = false;
    std::string m_device = "/dev/fb0";
};
}
