#include "hal/hal_node_factory.h"
#include "hal/hal_sensor.h"
#include "hal/hal_isp.h"
#include "hal/hal_scl.h"
#include "hal/hal_linux_fb.h"
#include "hal/hal_pipeline.h"
#include <csignal>
#include <chrono>
#include <thread>
namespace {
volatile std::sig_atomic_t g_exit_requested = 0;
void sig_handler(int)
{
    g_exit_requested = 1;
    return;
}
bool install_signals()
{
    struct sigaction action{};
    action.sa_handler = sig_handler;
    sigemptyset(&action.sa_mask);
    // Same signal-handler approach as sv_stream_demo; no cleanup in handler.
    return sigaction(SIGINT, &action, nullptr) == 0 && sigaction(SIGTERM, &action, nullptr) == 0 &&
           sigaction(SIGUSR1, &action, nullptr) == 0;
}
}
int main()
{
    if (!install_signals()) { return 1; }
    auto factory = hal::create_factory();
    if (!factory) { return 1; }
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(factory->create_hal_adaptor(hal::HW_TYPE_SENSOR));
    auto isp = std::dynamic_pointer_cast<hal::hal_isp>(factory->create_hal_adaptor(hal::HW_TYPE_ISP));
    auto scl = std::dynamic_pointer_cast<hal::hal_scl>(factory->create_hal_adaptor(hal::HW_TYPE_SCL));
    auto fb = std::dynamic_pointer_cast<hal::hal_linux_fb>(factory->create_hal_adaptor(hal::HW_TYPE_LINUX_FB));
    if (!sensor || !isp || !scl || !fb) { return 1; }
    hal::pipeline pipe;
    if (scl->set_output_size(176, 304) != 0 || fb->set_device("/dev/fb0") != 0 ||
        pipe.add_node("sensor", sensor) != 0 || pipe.add_node("isp", isp) != 0 ||
        pipe.add_node("scl", scl) != 0 || pipe.add_node("linux_fb", fb) != 0 || pipe.init() != 0 ||
        pipe.connect(sensor->get_outport(), isp->get_inport()) != 0 ||
        pipe.connect(isp->get_outport(), scl->get_inport()) != 0 ||
        pipe.connect(scl->get_outport(), fb->get_inport()) != 0) { return 1; }
    if (g_exit_requested) { return 0; } // Destructor cleans a partially prepared chain too.
    if (pipe.start() != 0) { return 1; }
    while (!g_exit_requested) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
    // Stop all producers, then disconnect from sink towards source, finally release.
    if (pipe.stop() != 0) { return 1; }
    int result = 0;
    if (pipe.disconnect(scl->get_outport(), fb->get_inport()) != 0) { result = 1; }
    if (pipe.disconnect(isp->get_outport(), scl->get_inport()) != 0) { result = 1; }
    if (pipe.disconnect(sensor->get_outport(), isp->get_inport()) != 0) { result = 1; }
    if (pipe.deinit() != 0) { result = 1; }
    return result;
}
