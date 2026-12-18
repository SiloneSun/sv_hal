#include "runtime.h"
#include "utils/logging.h"
#include <chrono>
#include <cstring>
#include <cmath>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
extern "C" {
#include "sdk/ss_uvc.h"
}
namespace bsp_308g {
namespace {
constexpr unsigned kBufferCount = 3;
constexpr unsigned kCameraTerminal = 1, kCustomerExtension = 2;
constexpr unsigned kAutoExposureSelector = 2, kExposureTimeSelector = 4, kVendorSelector = 2;
constexpr unsigned kVendorControlBytes = 64;
// 与HAL语义枚举一一对应；USB实体号只出现在本层。
constexpr unsigned kAutoExposureTarget = 0, kExposureTimeTarget = 1, kVendorTarget = 2;
// 生命周期及MMAP模式参考sv_stream_demo/pocket_manager.cpp的
// init_uvc_framework/start_uvc_capture；本实现独立封装，不包含参考应用源码。
struct callback_context {
    uvc_runtime* runtime;
    uvc_callbacks* callbacks;
    std::atomic<bool>* closing;
};
callback_context* context(void* device)
{ return static_cast<callback_context*>(static_cast<SS_UVC_Device_t*>(device)->private_data); }
int input_init(void*) { return 0; }
int input_deinit(void*) { return 0; }
int capture_start(void* device, Stream_Params_t format)
{
    auto* c = context(device);
    if (!c || c->closing->load() || !std::isfinite(format.frameRate) || format.frameRate <= 0 ||
        format.frameRate != std::floor(format.frameRate) || format.frameRate > 30 ||
        (format.fcc != V4L2_PIX_FMT_MJPEG && format.fcc != V4L2_PIX_FMT_H264)) { return -1; }
    try {
        return c->callbacks->start({format.fcc == V4L2_PIX_FMT_H264,
            format.width, format.height, static_cast<unsigned>(format.frameRate)});
    } catch (...) { return -1; }
}
int capture_stop(void* device)
{
    auto* c = context(device);
    if (!c) { return -1; }
    c->runtime->frames.stop();
    if (c->closing->load()) { return 0; }
    try { return c->callbacks->stop(); } catch (...) { return -1; }
}
void force_idr(void* device)
{
    auto* c = context(device);
    if (c && !c->closing->load()) {
        try { c->callbacks->idr(); } catch (...) {}
    }
    return;
}
// USB entity/selector mapping stays in BSP. HAL/App use semantic targets/queries.
int control_request(void* device, uint8_t entity, uint8_t selector, uint8_t request,
    uint8_t* data, uint32_t* length, int data_stage)
{
    auto* c = context(device);
    if (!c || c->closing->load() || !length || !c->callbacks->control) { return -1; }
    unsigned target;
    unsigned size;
    if (entity == kCameraTerminal && selector == kAutoExposureSelector) { target = kAutoExposureTarget; size = 1; }
    else if (entity == kCameraTerminal && selector == kExposureTimeSelector) { target = kExposureTimeTarget; size = 4; }
    else if (entity == kCustomerExtension && selector == kVendorSelector) { target = kVendorTarget; size = kVendorControlBytes; }
    else { return -1; }
    unsigned query;
    switch (request) {
    case UVC_GET_CUR: query = 0; break;
    case UVC_GET_MIN: query = 1; break;
    case UVC_GET_MAX: query = 2; break;
    case UVC_GET_RES: query = 3; break;
    case UVC_GET_DEF: query = 4; break;
    case UVC_GET_INFO: query = 5; break;
    case UVC_GET_LEN: query = 6; break;
    case UVC_SET_CUR: query = 7; break;
    default: return -1;
    }
    if (request == UVC_SET_CUR) {
        if (*length != size) { return -1; }
        if (!data_stage) { return 0; }
    } else {
        const unsigned expected = request == UVC_GET_LEN ? 2 : request == UVC_GET_INFO ? 1 : size;
        if (*length != expected) { return -1; }
    }
    std::size_t count = *length;
    try {
        const int status = c->callbacks->control(target, query, data, count);
        if (count > kVendorControlBytes) { return -1; }
        *length = count;
        return status;
    } catch (...) { return -1; }
}
void control_disconnect(void* device)
{
    auto* c = context(device);
    if (c && c->callbacks->disconnected) {
        try { c->callbacks->disconnected(); } catch (...) {}
    }
    return;
}
int fill_buffer(void* device, SS_UVC_BufInfo_t* buffer)
{
    if (!buffer || !buffer->b.buf) { return -1; }
    auto* c = context(device);
    auto* sdk = static_cast<SS_UVC_Device_t*>(device);
    if (!c || c->closing->load() || !sdk->mem) { return -1; }
    std::size_t capacity = 0;
    // 使用SDK实际映射长度，不能信任BufInfo.length（输入时为0）。
    for (unsigned i = 0; i < sdk->allocated_buffers; ++i) {
        if (sdk->mem[i].mmap == buffer->b.buf) { capacity = sdk->mem[i].length; break; }
    }
    std::size_t length = 0;
    bool keyframe = false;
    try {
        const bool copied = c->runtime->frames.copy_to(buffer->b.buf, capacity, length, keyframe);
        if (c->runtime->frames.take_idr_request()) { c->callbacks->idr(); }
        if (!copied) { return -1; }
    } catch (...) { return -1; }
    buffer->length = length; buffer->is_tail = true; buffer->is_keyframe = keyframe;
    return 0;
}
std::string find_device(const std::string& configured)
{
    const unsigned count = configured.empty() ? 32 : 1;
    for (unsigned i = 0; i < count; ++i) {
        const auto name = configured.empty() ? "/dev/video" + std::to_string(i) : configured;
        if (name.size() >= sizeof(SS_UVC_Device_t::name)) { continue; }
        const int fd = ::open(name.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) { continue; }
        v4l2_capability cap{};
        const bool queried = ::ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0;
        ::close(fd);
        const auto flags = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
        if (queried && (flags & V4L2_CAP_VIDEO_OUTPUT) &&
            std::strstr(reinterpret_cast<const char*>(cap.driver), "uvc")) { return name; }
    }
    return {};
}
}
uvc_runtime::~uvc_runtime() { request_stop(); join(); }
int uvc_runtime::start(uvc_callbacks handlers, const std::string& configured)
{
    if (worker.joinable() || !handlers.start || !handlers.stop || !handlers.idr) { return -4; }
    callbacks = std::move(handlers); path = configured; closing = false; result = 0; preparation_result = -5;
    try { worker = std::thread(&uvc_runtime::run, this); } catch (...) { preparation_result = -7; return -7; }
    return 0;
}
void uvc_runtime::request_stop()
{
    closing = true; opened = false; preparation_result = -4; changed.notify_all();
    return;
}
int uvc_runtime::join()
{
    if (worker.joinable()) { worker.join(); }
    return result;
}
void uvc_runtime::run()
{
    std::string device;
    while (!closing && device.empty()) {
        device = find_device(path);
        if (!device.empty()) { break; }
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(1), [this] { return closing.load(); });
    }
    if (closing) { return; }
    SS_UVC_Handle_h handle = nullptr;
    callback_context ctx{this, &callbacks, &closing};
    SS_UVC_ChnAttr_t attr{};
    attr.setting.nbuf = kBufferCount; attr.setting.maxpacket = 1024;
    attr.setting.mult = 2; attr.setting.burst = 13;
    attr.setting.c_intf = 0; attr.setting.s_intf = 1;
    attr.setting.io_mode = UVC_MEMORY_MMAP;
    attr.setting.mode = USB_ISOC_MODE;
    // 零初始化选择常规color设备，使用SDK的MJPEG/H264表。
    attr.fops.UVC_Inputdev_Init = input_init; attr.fops.UVC_Inputdev_Deinit = input_deinit;
    attr.fops.m.UVC_DevFillBuffer = fill_buffer;
    attr.fops.UVC_StartCapture = capture_start; attr.fops.UVC_StopCapture = capture_stop;
    attr.fops.UVC_ForceIdr = force_idr;
    attr.fops.UVC_Control = control_request;
    attr.fops.UVC_ControlDisconnect = control_disconnect;
    bool created = false, start_attempted = false;
    result = SS_UVC_Init(device.c_str(), &ctx, &handle);
    if (result == 0) { result = SS_UVC_CreateDev(handle, &attr); created = result == 0; }
    if (result == 0) {
        // StartDev后主机可立即回调；先开放已创建上下文供相机sink准备。
        opened = true;
        start_attempted = true;
        result = SS_UVC_StartDev(handle);
    }
    if (result == 0) {
        preparation_result = 0;
        SV_LOG_INFO("uvc", "UVC service ready: device=%s MJPEG/H264", device.c_str());
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [this] { return closing.load(); });
    } else { preparation_result = result; SV_LOG_ERROR("uvc", "UVC initialization failed: device=%s status=%d", device.c_str(), result); }
    opened = false;
    closing = true;
    // App先关闭接收并解除其回调等待，再到此join SDK线程。
    if (start_attempted && SS_UVC_StopDev(handle) != 0) { result = -9; }
    if (created && SS_UVC_DestroyDev(handle) != 0) { result = -9; }
    if (handle && SS_UVC_Uninit(handle) != 0) { result = -9; }
    frames.stop();
    return;
}
}
