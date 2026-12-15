// SX_MP_PORT_BEGIN: from base e7418c7ba1d3d757fd78030539a1e610beac1484, author liu <liulixiang@seevision.cn>, local snapshot of sv_stream_demo/camera/calibrateparams/sv_calibrate_service.cpp

#include "utils/logging.h"
#include  "calibrate_service.h"
//#include "sv_element_dbg.h"

#include "mi_sensor.h"

#include "mi_sys_datatype.h"
#include <mutex>


namespace bsp_308g {

calibrate_service* calibrate_service::get_instance()
{SV_LOG_TRACE("bsp.calibration", "trace");
    static calibrate_service obj;

    return &obj;
}

calibrate_service::calibrate_service()
{SV_LOG_TRACE("bsp.calibration", "trace");
}

int32_t calibrate_service::afCalibrate(const uint32_t sensor_id, MI_ISP_AF_MotorType_t& afMotorPara)
{SV_LOG_TRACE("bsp.calibration", "trace");
    AfParameterOtp_t af_param = {};
    if (0 != MI_SNR_CustFunction(sensor_id, CMDID_READ_OTP_AF, sizeof(AfParameterOtp_t),(void *)&af_param, E_MI_SNR_CUSTDATA_TO_USER))
    {
        SV_LOG_ERROR("bsp.calibration", "CustFunction CMDID_READ_OTP_AF error \n");
        return -1;
    }
    int32_t afInf = 0, afMid = 0, afMacro = 0;
    afInf = af_param.afInf;
    afMid = af_param.afMid;
    afMacro = af_param.afMacro;
    // 打印原始烧录值，便于后续计算
    SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] Raw OTP:afInf=%d afMid=%d afMarco=%d\n",afInf,afMid,afMacro);

    // 当前计算无法覆盖近焦
    // afMacro = (int32_t)((81 * afMid - 5 * afMacro ) / 76 + 0.5);
    // afInf -=10;

    // 远焦端计算不变
    afInf -= 10;
    // 近焦修改如下：
    afMacro = (int32_t)(afMid + 0.85 * (afMacro - afMid) + 0.5);

    SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] afCalibrate after convert afInf = %d afMid = %d afMacro = %d, use isp motor step min = %u max = %u \n",
        afInf, afMid, afMacro, afMotorPara.u16MinMotorStep, afMotorPara.u16MaxMotorStep);
    afMotorPara.u16MinMotorPos = afInf;
    afMotorPara.u16MaxMotorPos = afMacro;

    return 0;
}

//ISP输入裁剪时，使用该接口进行alsc参数的裁剪适配。
int32_t calibrate_service::lscParaIspCrop(const uint32_t sensor_id, const MI_SYS_WindowRect_t dstCropInfo, MI_ISP_IQ_AlscType_t& alscPara)
{
    int32_t res_idx = 0, ret = 0;
    MI_SNR_Res_t  pstCurRes;
    {
        MI_U8 pu8CurResIdx;
        ret = MI_SNR_GetCurRes(sensor_id, &pu8CurResIdx, &pstCurRes);
        res_idx = pu8CurResIdx;
    }

    if (0 == m_CalibrateParamsConfig[sensor_id].stAlscPara[res_idx].u16TableB[0][0])
    {

        SV_LOG_DEBUG("bsp.calibration", "lscParaIspCrop m_CalibrateParamsConfig[sensor_id].stAlscParaull \n");
        ret = -1;
        return ret;
    }

    if (m_param.lscCalibrateManualCrop(pstCurRes, &alscPara, dstCropInfo) != 0)
    {
        SV_LOG_ERROR("bsp.calibration", "lscParaIspCrop lscCalibrateManualCrop error \n");
        ret = -1;
        return ret;
    }
    return ret;
}
int32_t calibrate_service::lscCalibrate(const uint32_t sensor_id, MI_ISP_IQ_AlscType_t& alscPara)
{
    int32_t result = 0;
    uint8_t lscBaseIndex = m_CalibrateParamsConfig[sensor_id].u32LscBase;
    int res_idx = 0;

    {
        MI_U8 pu8CurResIdx;
        MI_SNR_Res_t  pstCurRes;
        result = MI_SNR_GetCurRes(sensor_id, &pu8CurResIdx, &pstCurRes);

        res_idx = pu8CurResIdx;
    }
    // 联合:LH_GC50D1_MIPI，天实:TS_GC50D1_MIPI，联合 IR:LH_IR_GC50D1_MIPI
    int sensor_type = 0;
    MI_SNR_PlaneInfo_t planeInfo;
    memset(&planeInfo, 0x0, sizeof(MI_SNR_PlaneInfo_t));
    result = MI_SNR_GetPlaneInfo(sensor_id, 0, &planeInfo);
    if (result != 0)
    {
        SV_LOG_ERROR("bsp.calibration", "MI_SNR_GetPlaneInfo exec failed:%02x!", result);
        return result;
    }

    if (strcmp((const char *)planeInfo.s8SensorName, "TS_GC50D1_MIPI") == 0)
    {
        sensor_type = 1;
    }
    else if (strcmp((const char *)planeInfo.s8SensorName, "LH_IR_GC50D1_MIPI") == 0)
    {
        sensor_type = 2;
    }
    SV_LOG_DEBUG("bsp.calibration", "sensor name:%s., sensor_type_index:%d.", planeInfo.s8SensorName, sensor_type);

    result = read_otp(sensor_id);
    if(result != 0)
    {
        SV_LOG_ERROR("bsp.calibration", "read_otp return %d\n",result);
        return result;
    }

    if (0 == m_CalibrateParamsConfig[sensor_id].stAlscPara[res_idx].u16TableB[0][0]) {SV_LOG_TRACE("bsp.calibration", "trace");
        if (0 != m_param.lscParaConvert(&alscPara, m_sensorType[sensor_type], lscBaseIndex, m_CalibrateParamsConfig[sensor_id])) {SV_LOG_TRACE("bsp.calibration", "trace");
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams lscParaConvert error");
            result = -3;
            return result;
        }
        if (0 != m_param.lscCalibrate(m_CalibrateParamsConfig[sensor_id].stSensorLscWinSizeInfo[0], &m_CalibrateParamsConfig[sensor_id].stAlscPara[0])) {SV_LOG_TRACE("bsp.calibration", "trace");
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams lscCalibrate error");
            result = -4;
            return result;
        }

        for (int32_t i = 1; i < SENSOR_LSC_WINSIZE; i++) {
            memcpy(&m_CalibrateParamsConfig[sensor_id].stAlscPara[i], &m_CalibrateParamsConfig[sensor_id].stAlscPara[0],sizeof(MI_ISP_IQ_AlscType_t));
            if (0 != m_param.lscCalibrate(m_CalibrateParamsConfig[sensor_id].stSensorLscWinSizeInfo[i], &m_CalibrateParamsConfig[sensor_id].stAlscPara[i])) {
                SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams lscCalibrate error");
                result = -5;
                return result;
            }
        }
        alscPara = m_CalibrateParamsConfig[sensor_id].stAlscPara[res_idx];
        auto dumpDataToFile = [&](int sensorId){
            SV_LOG_DEBUG("bsp.calibration", "-----------------------dumpDataToFile in------------------------------\n");
            char fileName[50] = {0};
            memset(fileName, 0, sizeof(fileName)*sizeof(char));
            sprintf(fileName, "/tmp/calibrate_snr%d_shadingOTP.txt", sensorId);
            FILE *file = fopen(fileName, "w");  // 打开文件以便写入，如果文件不存在则创建新文件

            int i = 0;
            if (file != NULL) {
                fprintf(file, "\n\n\n\nstart dump\n");
                for (int f = 0; f < OTP_LSC_SIZE; f++) {
                    if (m_CalibrateParamsConfig[sensorId].u8LscTalbe[f] < 16) {
                        fprintf(file, "0x%x,  ", m_CalibrateParamsConfig[sensorId].u8LscTalbe[f]);
                    } else {
                        fprintf(file, "0x%x, ", m_CalibrateParamsConfig[sensorId].u8LscTalbe[f]);
                    }
                    i++;
                    if (i % 16 == 0) {
                        fprintf(file, "\n");
                    }
                }
                fprintf(file, "\n\n\n\ndown end\n");

                fclose(file);  // 关闭文件
            } else {
                // 处理文件无法打开的情况
                SV_LOG_ERROR("bsp.calibration", "Error: Unable to open file for writing\n");
            }
            SV_LOG_DEBUG("bsp.calibration", "-----------------------dumpDataToFile out------------------------------\n");

            memset(fileName, 0, sizeof(fileName)*sizeof(char));
            sprintf(fileName, "/tmp/calibrate_snr%d_AfterCalibrations.txt", sensorId);
            file = fopen(fileName, "w");  // 打开文件以便写入，如果文件不存在则创建新文件

            if (file != NULL) {
                fprintf(file, "\nR:\n");
                i = 0;
                for (int f = 0; f < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y; f++) {
                    fprintf(file, "%d, ", m_CalibrateParamsConfig[sensorId].stAlscPara[res_idx].u16TableR[0][f]);
                    i++;
                    if (i % 27 == 0) {
                        fprintf(file, "\n");
                    }
                }
                fprintf(file, "\n");
                fprintf(file, "G:\n");
                i = 0;
                for (int f = 0; f < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y; f++) {
                    fprintf(file, "%d, ", m_CalibrateParamsConfig[sensorId].stAlscPara[res_idx].u16TableG[0][f]);
                    i++;
                    if (i % 27 == 0) {
                        fprintf(file, "\n");
                    }
                }
                fprintf(file, "\n");

                fprintf(file, "B:\n");
                i = 0;
                for (int f = 0; f < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y; f++) {
                    fprintf(file, "%d, ", m_CalibrateParamsConfig[sensorId].stAlscPara[res_idx].u16TableB[0][f]);
                    i++;
                    if (i % 27 == 0) {
                        fprintf(file, "\n");
                    }
                }
                fprintf(file, "\n");

                fclose(file);  // 关闭文件
            } else {
                // 处理文件无法打开的情况
                SV_LOG_ERROR("bsp.calibration", "Error: Unable to open file for writing\n");
            }
            SV_LOG_DEBUG("bsp.calibration", "-----------------------dumpDataToFile out------------------------------\n");


        };
        dumpDataToFile(sensor_id);
    }
    else
    {SV_LOG_TRACE("bsp.calibration", "trace");
        alscPara = m_CalibrateParamsConfig[sensor_id].stAlscPara[res_idx];
    }

    return result;
}

int32_t calibrate_service::read_otp(const uint32_t sensor_id)
{
    std::lock_guard<std::mutex> lock(m_mutex_read_otp[sensor_id]);

    int32_t result = 0;
    if (0 == m_CalibrateParamsConfig[sensor_id].u8LscTalbe[0]) {
        if (0 != MI_SNR_CustFunction(sensor_id, CMDID_READ_OTP_LSC, OTP_LSC_SIZE, (void *)&m_CalibrateParamsConfig[sensor_id].u8LscTalbe[0], E_MI_SNR_CUSTDATA_TO_USER)) {
            SV_LOG_ERROR("bsp.calibration", "[App] sensor_id %d calibrateParams CustFunction CMDID_READ_OTP_LSC error\n",sensor_id);
            result = -1;
            return result;
        }
        if (0 != MI_SNR_CustFunction(sensor_id, CMDID_READ_LSC_WINSIZE, sizeof(SensorLscWinSizeInfo_t) * (SENSOR_LSC_WINSIZE),
                (void *)&m_CalibrateParamsConfig[sensor_id].stSensorLscWinSizeInfo, E_MI_SNR_CUSTDATA_TO_USER)) {
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams CustFunction CMDID_READ_LSC_WIN error\n");
            result = -2;
            return result;
        }

        if (0 != MI_SNR_CustFunction(sensor_id, CMDID_GET_SENSOR_FIRST_PIXEL, sizeof(__uint32_t) ,
                (void *)&m_CalibrateParamsConfig[sensor_id].u32FisrtPixel, E_MI_SNR_CUSTDATA_TO_USER)) {
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams CustFunction CMDID_GET_SENSOR_FIRST_PIXEL error\n");
            result = -2;
            return result;
        }
        if (0 != MI_SNR_CustFunction(sensor_id, CMDID_GET_MIRROR_FLIP_DIFF, sizeof(__uint32_t) ,
                (void *)&m_CalibrateParamsConfig[sensor_id].u32SensorDiffLscOtp, E_MI_SNR_CUSTDATA_TO_USER)) {
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams CustFunction CMDID_GET_MIRROR_FLIP_DIFF error\n");
            result = -2;
            return result;
        }
        if (0 != MI_SNR_CustFunction(sensor_id, CMDID_GET_LSC_BASE, sizeof(__uint32_t) ,
                (void *)&m_CalibrateParamsConfig[sensor_id].u32LscBase, E_MI_SNR_CUSTDATA_TO_USER)) {
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams CustFunction CMDID_GET_LSC_BASE error\n");
            result = -2;
            return result;
        }
        #if 0
        if (0 != MI_SNR_CustFunction(sensor_id, CMDID_READ_OTP_AF, sizeof(AfParameterOtp_t),
                (void *)&m_CalibrateParamsConfig[sensor_id].stAfParameter.stAfParameterOtp, E_MI_SNR_CUSTDATA_TO_USER)) {
            SV_LOG_ERROR("bsp.calibration", "[App] calibrateParams CustFunction CMDID_READ_OTP_AF error\n");
        }
        #endif
        return result;
    }

    return result;
}

} // namespace bsp_308g
// SX_MP_PORT_END: from base e7418c7ba1d3d757fd78030539a1e610beac1484
