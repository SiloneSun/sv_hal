#include "camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_linux_fb.h"
#include "utils/log.h"
#include "sensor_mode_selection.h"
#include "hal/hal_scl.h"
#include "hal/hal_bitstream_sink.h"
#include <cerrno>
#include <ctime>
#include <sys/stat.h>

namespace sx_app {

camera::camera(hal::node_factory& factory) : m_factory(factory) {}

camera::~camera()
{
    // 正常路径显式调用 deinit，以便调用方处理错误；析构只尽力回收。
    if (deinit() != 0) {
        LOGD("Camera destructor: cleanup failed");
    }
}

// init/start 保留原有预览入口；stop/deinit 处理相机全部已准备功能。
int camera::init() { return preparePreview(); }
int camera::start() { return startPreview(); }
int camera::stop()
{
    const int recording = stopRecording();
    const int preview = stopPreview();
    return recording != 0 ? recording : preview;
}
int camera::deinit()
{
    // 所有功能先停流，再逐个撤回资源；不因首个错误跳过另一功能停止。
    const int stopped = stop();
    if (stopped != 0) { return stopped; }
    const int recording = releaseRecording();
    const int preview = releasePreview();
    if (recording != 0 || preview != 0) { return recording != 0 ? recording : preview; }
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int result = m_pipeline->deinit();
    if (result == 0) { m_pipeline.reset(); }
    return result;
}

int camera::ensurePipeline()
{
    if (m_pipeline) { return hal::CONTROL_OK; }
    m_pipeline = std::make_unique<hal::pipeline>(m_factory.create_pipeline_backend());
    const int status = m_pipeline->init();
    if (status != 0) { m_pipeline.reset(); }
    return status;
}

int camera::preparePreview()
{
    if (m_preview_prepared) { return hal::CONTROL_OK; }
    const int initialized = ensurePipeline();
    if (initialized != 0) { return initialized; }
    const int status = m_pipeline->prepare_feature("preview",
        [this](hal::pipeline::resource_request& request) {
            return preparePreviewResources(request);
        });
    if (status != 0) {
        // prepare 内部已经撤回本次操作；只反馈仍待重试的清理错误，不整图清理。
        const int cleanup = m_pipeline->feature_cleanup_status("preview");
        LOGD("Camera preparation failed, status=%d, cleanup=%d", status, cleanup);
        return status;
    }
    m_preview_prepared = true;
    LOGD("Camera: Sensor -> ISP -> SCL -> fb prepared (not streaming)");
    return hal::CONTROL_OK;
}

std::int8_t camera::acquireCameraNode(hal::pipeline::resource_request& request,
                                     hal::HW_TYPE type, const char* name)
{
    // 回调只转发具名工厂接口；复用已有节点时不会再次创建。
    return request.acquire_node(name, [this, type] {
        return m_factory.create_hal_adaptor(type);
    });
}

std::shared_ptr<hal::node> camera::createCameraSensor(const hal::sensor_mode& target)
{
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_factory.create_hal_adaptor(hal::HW_TYPE_SENSOR));
    if (!sensor) { return nullptr; }
    std::vector<hal::sensor_mode> modes;
    auto status = sensor->get_supported_modes(modes);
    hal::sensor_mode selected;
    if (status == 0) { status = select_sensor_mode(modes, target, selected); }
    if (status == 0) { status = sensor->set_mode(selected); }
    if (status != 0) {
        LOGD("Camera: Sensor mode selection failed, status=%d", status);
        return nullptr;
    }
    LOGD("Camera: Sensor mode selected %ux%u, fps=%u/%u",
         selected.width, selected.height, selected.fps_num, selected.fps_den);
    return sensor;
}

std::int8_t camera::acquireCameraSensor(hal::pipeline::resource_request& request,
                                      const hal::sensor_mode& target)
{
    const auto status = request.acquire_node("sensor", [this, target] { return createCameraSensor(target); });
    if (status != 0) { return status; }
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node("sensor"));
    if (!sensor) { return hal::CONTROL_UNSUPPORTED; }
    hal::sensor_mode current;
    const auto query = sensor->get_mode(current);
    if (query != 0) { return static_cast<std::int8_t>(query); }
    // 复用时只检查，绝不修改其他功能已经使用的公共源。
    return sensor_mode_covers(current, target) ?
        hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
}

std::int8_t camera::preparePreviewResources(hal::pipeline::resource_request& request)
{
    // 先初始化 Sensor，再初始化 ISP；连接上游后，下游才能取得媒体信息。
    // 预览业务决定目标模式；创建及复用检查只执行调用方的要求。
    const hal::sensor_mode target{3840, 2160, 30, 1};
    auto status = acquireCameraSensor(request, target);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_ISP, "isp");
    if (status != 0) { return status; }
    status = request.connect("sensor", 0, "isp", 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_SCL, "scl");
    if (status != 0) { return status; }
    status = request.connect("isp", 0, "scl", 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_LINUX_FB, "fb");
    if (status != 0) { return status; }
    if (!std::dynamic_pointer_cast<hal::hal_linux_fb>(m_pipeline->get_node("fb"))) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return request.connect("scl", 0, "fb", 0);
}

int camera::releasePreview()
{
    m_preview_prepared = false;
    return m_pipeline ? m_pipeline->release_feature("preview") : hal::CONTROL_OK;
}

int camera::startPreview()
{
    if (!m_preview_prepared || !m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_pipeline->start_feature("preview");
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

int camera::stopPreview()
{
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int status = m_pipeline->stop_feature("preview");
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

namespace {
bool sameEncoding(const hal::venc_config& a, const hal::venc_config& b)
{
    return a.codec == b.codec && a.width == b.width && a.height == b.height &&
        std::uint64_t(a.fps_num) * b.fps_den == std::uint64_t(b.fps_num) * a.fps_den &&
        a.rate_control == b.rate_control && a.bitrate_bps == b.bitrate_bps &&
        a.gop_frames == b.gop_frames;
}

bool validRecordingConfig(const hal::venc_config& config)
{
    const bool codec = config.codec == hal::video_codec::H264 ||
        config.codec == hal::video_codec::H265 || config.codec == hal::video_codec::MJPEG;
    // 公共源当前为 4K/30；更大规格须先扩展公共源协商，不自动修改已有预览。
    return codec && config.width && config.height && config.width <= 3840 && config.height <= 2160 &&
        config.fps_num && config.fps_den &&
        std::uint64_t(config.fps_num) <= std::uint64_t(30) * config.fps_den &&
        config.rate_control == hal::rate_control_mode::CBR && config.bitrate_bps &&
        (config.codec == hal::video_codec::MJPEG || config.gop_frames);
}
}

int camera::prepareRecording(const recording_config& config)
{
    if (!validRecordingConfig(config.encoder)) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_recording_failed) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_prepared) {
        return sameEncoding(config.encoder, m_recording_config.encoder) ?
            hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    const int initialized = ensurePipeline();
    if (initialized != 0) { return initialized; }
    m_recording_config = config;
    const int status = m_pipeline->prepare_feature("recording",
        [this](hal::pipeline::resource_request& request) { return prepareRecordingResources(request); });
    if (status != 0) {
        const int cleanup = m_pipeline->feature_cleanup_status("recording");
        LOGD("Camera recording prepare failed, status=%d, cleanup=%d", status, cleanup);
        return status;
    }
    m_recording_prepared = true;
    return hal::CONTROL_OK;
}

std::shared_ptr<hal::node> camera::createRecordingEncoder()
{
    auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(
        m_factory.create_hal_adaptor(hal::HW_TYPE_VENC));
    if (!encoder) { return nullptr; }
    // 先读默认配置，再明确写入本次业务选择，不依赖平台默认恰好一致。
    hal::venc_config config;
    auto status = encoder->get_config(config);
    if (status == 0) {
        config = m_recording_config.encoder;
        status = encoder->set_config(config);
    }
    if (status != 0) {
        LOGD("Camera: encoder configuration failed, status=%d", status);
        return nullptr;
    }
    return encoder;
}

int camera::configureRecordingOutput(hal::pipeline::resource_request& request)
{
    auto scl = std::dynamic_pointer_cast<hal::hal_scl>(m_pipeline->get_node("scl"));
    if (!scl || !scl->get_outport(1)) { return hal::CONTROL_UNSUPPORTED; }
    hal::scl_output_capabilities capabilities;
    int status = scl->get_output_capabilities(1, capabilities);
    if (status != 0) { return status; }
    const auto& encoder = m_recording_config.encoder;
    if (!capabilities.width_alignment || !capabilities.height_alignment ||
        encoder.width < capabilities.min_width || encoder.width > capabilities.max_width ||
        encoder.height < capabilities.min_height || encoder.height > capabilities.max_height ||
        encoder.width % capabilities.width_alignment || encoder.height % capabilities.height_alignment) {
        return hal::CONTROL_UNSUPPORTED;
    }
    hal::scl_output_config config;
    status = scl->get_output_config(1, config);
    if (status != 0) { return status; }
    if (!config.use_full_input || config.width != encoder.width || config.height != encoder.height) {
        const auto original = config;
        config.use_full_input = true;
        config.crop = {};
        config.width = encoder.width;
        config.height = encoder.height;
        // adaptor 须保护已有口 0 的配置，不能因共用裁切硬件而改变预览。
        return request.configure(
            [this, scl, config] { return applyRecordingOutput(scl, config); },
            [scl, original] { return restoreRecordingOutput(scl, original); });
    }
    return validateRecordingOutput(scl);
}

std::int8_t camera::restoreRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                          const hal::scl_output_config& config)
{
    const auto status = scl->set_output_config(1, config);
    if (status != 0) { LOGD("Camera: restore recording SCL output failed, status=%d", status); }
    return static_cast<std::int8_t>(status);
}

std::int8_t camera::applyRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                        const hal::scl_output_config& config)
{
    const auto status = scl->set_output_config(1, config);
    if (status != 0) { return static_cast<std::int8_t>(status); }
    return static_cast<std::int8_t>(validateRecordingOutput(scl));
}

int camera::validateRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl) const
{
    const auto& encoder = m_recording_config.encoder;
    hal::media_info info;
    const auto status = scl->get_outport(1)->get_media_info(info);
    if (status != 0) { return status; }
    if (info.width != encoder.width || info.height != encoder.height || !info.fps_num || !info.fps_den ||
        std::uint64_t(info.fps_num) * encoder.fps_den < std::uint64_t(encoder.fps_num) * info.fps_den) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return hal::CONTROL_OK;
}

std::int8_t camera::prepareRecordingResources(hal::pipeline::resource_request& request)
{
    const auto& config = m_recording_config.encoder;
    const hal::sensor_mode target{config.width, config.height, config.fps_num, config.fps_den};
    auto status = acquireCameraSensor(request, target);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_ISP, "isp");
    if (status != 0) { return status; }
    status = request.connect("sensor", 0, "isp", 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_SCL, "scl");
    if (status != 0) { return status; }
    status = request.connect("isp", 0, "scl", 0);
    if (status != 0) { return status; }
    const int configured = configureRecordingOutput(request);
    if (configured != 0) { return static_cast<std::int8_t>(configured); }
    status = request.acquire_node("recording_venc", [this] { return createRecordingEncoder(); });
    if (status != 0) { return status; }
    auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(m_pipeline->get_node("recording_venc"));
    if (!encoder) { return hal::CONTROL_UNSUPPORTED; }
    hal::venc_config current;
    const auto queried = encoder->get_config(current);
    if (queried != 0) { return static_cast<std::int8_t>(queried); }
    if (!sameEncoding(current, m_recording_config.encoder)) { return hal::CONTROL_INVALID_STATE; }
    status = request.connect("scl", 1, "recording_venc", 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_BITSTREAM_SINK, "recording_file");
    if (status != 0) { return status; }
    if (!std::dynamic_pointer_cast<hal::hal_bitstream_sink>(m_pipeline->get_node("recording_file"))) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return request.connect("recording_venc", 0, "recording_file", 0);
}

int camera::buildRecordingPath(std::string& path) const
{
    const char* directory = "/tmp";
    struct stat metadata{};
    if (::stat("/sdcard", &metadata) == 0) {
        if (S_ISDIR(metadata.st_mode)) { directory = "/sdcard"; }
    } else if (errno != ENOENT) {
        return hal::CONTROL_INVALID_STATE;
    }
    const auto now = std::time(nullptr);
    std::tm local{};
    char timestamp[32];
    if (now == std::time_t(-1) || !localtime_r(&now, &local) ||
        std::strftime(timestamp, sizeof(timestamp), "%Y%m%d_%H%M%S", &local) == 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    const char* extension = nullptr;
    switch (m_recording_config.encoder.codec) {
    case hal::video_codec::H264: extension = ".h264"; break;
    case hal::video_codec::H265: extension = ".h265"; break;
    case hal::video_codec::MJPEG: extension = ".mjpg"; break;
    default: return hal::CONTROL_UNSUPPORTED;
    }
    const std::string candidate = std::string(directory) + "/record_" + timestamp + extension;
    // 防止同一秒重复录制覆盖旧文件；实际原子防重名由 sink 创建文件时保证。
    if (::lstat(candidate.c_str(), &metadata) == 0 || errno != ENOENT) {
        return hal::CONTROL_INVALID_STATE;
    }
    path = candidate;
    return hal::CONTROL_OK;
}

int camera::startRecording()
{
    if (!m_pipeline || !m_recording_prepared || m_recording_failed) {
        return hal::CONTROL_INVALID_STATE;
    }
    if (m_recording_running) { return hal::CONTROL_OK; }
    auto sink = std::dynamic_pointer_cast<hal::hal_bitstream_sink>(m_pipeline->get_node("recording_file"));
    if (!sink) { return hal::CONTROL_UNSUPPORTED; }
    std::string path;
    int status = buildRecordingPath(path);
    if (status == 0) { status = sink->set_path(path); }
    if (status != 0) { return status; }
    status = m_pipeline->start_feature("recording");
    if (status != 0) {
        if (status != hal::CONTROL_WOULD_BLOCK) { m_recording_failed = true; }
        return status;
    }
    m_recording_running = true;
    LOGD("Camera recording started: %s", path.c_str());
    return hal::CONTROL_OK;
}

int camera::stopRecording()
{
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int status = m_pipeline->stop_feature("recording");
    if (status == 0) { m_recording_running = false; }
    else if (status != hal::CONTROL_WOULD_BLOCK) { m_recording_failed = true; }
    return status;
}

int camera::releaseRecording()
{
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int stopped = stopRecording();
    if (stopped != 0) { return stopped; }
    const int status = m_pipeline->release_feature("recording");
    if (status == 0) {
        m_recording_prepared = false;
        m_recording_failed = false;
    }
    return status;
}

}
