// SX_MP_PORT_BEGIN: from base e7418c7ba1d3d757fd78030539a1e610beac1484, author liu <liulixiang@seevision.cn>, local snapshot of sv_stream_demo/camera/calibrateparams/sv_calibrate_service.h

//==================================================
//
// 对isp的校准.
// 这个类里,其实只要保存转换后的golden数组即可.
// 其他参数,是从sensor里的eeprom里取得.可以在对这个sensor校准时再读取.
//
// 而且校准只在程序开始时校准一次.后面不再需要校准.
// 所以,CalibrateParamsConfig_t这个结构体也是不用保存的.
//
// Justin
// 2025.01.06
//
//==================================================

#ifndef BSP_308G_CALIBRATE_SERVICE_H
#define BSP_308G_CALIBRATE_SERVICE_H

#include <mutex>

#include "sv_calibrate_iface.h"

#include "CalibrateParams.h"

namespace bsp_308g {

class calibrate_service : public sv::sv_calibrate_iface
{
    protected:
#define SENSOR_COUNT (8)
    public:
        static calibrate_service* get_instance();
        ~calibrate_service() = default;

        virtual int32_t afCalibrate(const uint32_t sensor_id, MI_ISP_AF_MotorType_t& afMotorPara) override;

        virtual int32_t lscCalibrate(const uint32_t sensor_id, MI_ISP_IQ_AlscType_t& alscPara) override;

        virtual int32_t lscParaIspCrop(const uint32_t sensor_id, const MI_SYS_WindowRect_t dstCropInfo, MI_ISP_IQ_AlscType_t& alscPara) override;

    protected:
        calibrate_service();
        int32_t read_otp(const uint32_t sensorId);

        CalibrateParams m_param;
        SensorModelType m_sensorType[SENSOR_COUNT] = {
            Sensor_Model_Type_LH_GC50D1,
            Sensor_Model_Type_TS_GC50D1,
            Sensor_Model_Type_LH_IR_GC50D1,
            Sensor_Model_Type_s5kjn5sp04,
            Sensor_Model_null,
            Sensor_Model_Type_Sc820cs_Sub,
            Sensor_Model_null,
            Sensor_Model_Type_Sc820cs_Sub,
        };

        CalibrateParamsConfig_t m_CalibrateParamsConfig[SENSOR_COUNT];

        std::mutex m_mutex_read_otp[SENSOR_COUNT];
};

} // namespace bsp_308g

#endif

// SX_MP_PORT_END: from base e7418c7ba1d3d757fd78030539a1e610beac1484
