#include "sigma_308_factory.h"
#include "sigma_308_sensor.h"
#include "sigma_308_isp.h"
#include "sigma_308_scl.h"
#include "sigma_308_frame_sink.h"
#include "sigma_308_linux_fb.h"
#include "sigma_308_venc.h"
#include "sigma_308_pipeline_backend.h"

namespace hal_adaptor {

std::unique_ptr<hal::pipeline_backend> sigma_308_factory::create_pipeline_backend()
{
    return std::make_unique<sigma_308_pipeline_backend>();
}

sigma_308_factory::sigma_308_factory() = default;
sigma_308_factory::~sigma_308_factory() = default;

std::shared_ptr<hal::node>
sigma_308_factory::create_hal_adaptor(hal::HW_TYPE hw_type)
{
    switch (hw_type) {
    case hal::HW_TYPE_SENSOR:
        return std::make_shared<sigma_308_sensor>();
    case hal::HW_TYPE_ISP:
        return std::make_shared<sigma_308_isp>();
    case hal::HW_TYPE_SCL:
        return std::make_shared<sigma_308_scl>(170, 304);
    case hal::HW_TYPE_FRAME_SINK:
        return std::make_shared<sigma_308_frame_sink>();
    case hal::HW_TYPE_LINUX_FB:
        return std::make_shared<sigma_308_linux_fb>();
    case hal::HW_TYPE_VENC:
        return std::make_shared<sigma_308_venc>();
    default:
        return nullptr;
    }
}

}
