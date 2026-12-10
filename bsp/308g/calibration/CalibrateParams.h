// SX_MP_PORT_BEGIN: from base e7418c7ba1d3d757fd78030539a1e610beac1484, author liu <liulixiang@seevision.cn>, local snapshot of sv_stream_demo/camera/calibrateparams/CalibrateParams.h
#ifndef __CalibrateParams_H__
#define __CalibrateParams_H__

#include "CalibrateParamsConfig.h"
extern const uint8_t goldenLscPara[][OTP_LSC_SIZE];
extern const unsigned int goldenLscParaCount;

class CalibrateParams
{
public:
    CalibrateParams();

    ~CalibrateParams();

    int32_t afCalibrate(AfParameterOtp_t afParameter,MI_ISP_AF_MotorType_t* afMotorPara);

    int32_t lscParaConvert(MI_ISP_IQ_AlscType_t* alscPara, SensorModelType sensorType, uint8_t lscBaseIndex, CalibrateParamsConfig_t &calibraParConfig);

    int32_t lscCalibrate(SensorLscWinSizeInfo_t lscWinInfo, MI_ISP_IQ_AlscType_t* alscPara);

    int32_t lscCalibrateManualCrop(MI_SNR_Res_t stCurRes, MI_ISP_IQ_AlscType_t* alscPara, MI_SYS_WindowRect_t dstCropInfo);
private:
    MeshConvertBuffer_t  m_MeshConvertBuffer;
};
#endif/* __CalibrateParams_H__ */
// SX_MP_PORT_END: from base e7418c7ba1d3d757fd78030539a1e610beac1484
