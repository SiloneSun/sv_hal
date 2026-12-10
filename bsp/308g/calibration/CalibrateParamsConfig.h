// SX_MP_PORT_BEGIN: from base e7418c7ba1d3d757fd78030539a1e610beac1484, author liu <liulixiang@seevision.cn>, local snapshot of sv_stream_demo/camera/calibrateparams/CalibrateParamsConfig.h
#ifndef __CALIBRATE_PARAMS_CONFIG_H__
#define __CALIBRATE_PARAMS_CONFIG_H__

//#include "Mutex.h"
#include "mi_isp.h"
#include "mi_sensor.h"
#include "mi_isp_iq.h"
#include "mi_isp_af.h"
//#include "sv_log.h"
#include "ImageUtils.h"
#include "MathUtils.h"
#include <math.h>
#include <cstdio>

#define CMDID_I2C_READ_SENSOR        (0x01)
#define CMDID_I2C_WRITE_SENSOR       (0x02)
#define CMDID_READ_OTP               (0x03)
#define CMDID_READ_LSC_WINSIZE       (0x04)
#define CMDID_EEPROM_READ            (0x05)
#define CMDID_EEPROM_WRITE           (0x06)
#define CMDID_READ_OTP_AF            (0x07)
#define CMDID_READ_OTP_LSC           (0x08)
#define CMDID_GET_SENSOR_FIRST_PIXEL (0x09)
#define CMDID_GET_MIRROR_FLIP_DIFF   (0x0A)
#define CMDID_GET_LSC_BASE           (0x0B)

#define OTP_LSC_SIZE           1768

#define OTP_LSC_UNIT_SIZE      OTP_LSC_SIZE / 4

#define OTP_LSC_TABLE_X        27

#define OTP_LSC_TABLE_Y        17

#define OTP_LSC_TABLE_ORIG_X    17

#define OTP_LSC_TABLE_ORIG_Y    13

#define LSC_MESH_H_V40          26

#define LSC_MESH_V_V40          16

#define SENSOR_LSC_WINSIZE      7

enum SensorModelType
{
    Sensor_Model_Type_LH_GC50D1,
    Sensor_Model_Type_TS_GC50D1,
    Sensor_Model_Type_LH_IR_GC50D1, // goldenLscPara[2]
    Sensor_Model_Type_Sc820cs_Sub,
    Sensor_Model_Type_s5kjn5sp04,
    Sensor_Model_null,
};

typedef struct {
    uint16_t FullSizeWith;
    uint16_t FullSizeHeight;
    uint16_t LscFullSizeWith;
    uint16_t LscFullSizeHeight;
    uint16_t Xoffset;
    uint16_t Yoffset;
    uint16_t SensorOutWith;
    uint16_t SensorOutHeight;
    uint16_t VpeInputWith;
    uint16_t VpeInputHeight;
} SensorLscWinSizeInfo_t;


typedef struct {
    float meshInTableG[3][OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y];
    float meshInTableR[3][OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y];
    float meshInTableB[3][OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y];
} MeshConvertBuffer_t;

typedef struct {
    int32_t afMid;
    int32_t afInf;
    int32_t afMacro;
} AfParameterOtp_t;

typedef struct {
    MI_BOOL bAfEnable;
    AfParameterOtp_t stAfParameterOtp;
    MI_ISP_AF_MotorType_t stAfMotorPara; //mstar af parameter
} AfParameter_t;

typedef struct
{
    __uint32_t u32FisrtPixel;

    __uint32_t u32SensorDiffLscOtp;

    __uint32_t u32LscBase;

    uint8_t u8LscTalbe[OTP_LSC_SIZE];

    AfParameter_t stAfParameter;

    MI_ISP_IQ_AlscType_t stAlscPara[SENSOR_LSC_WINSIZE]; //mstar alsc parameter

    SensorLscWinSizeInfo_t stSensorLscWinSizeInfo[SENSOR_LSC_WINSIZE];

} CalibrateParamsConfig_t;


#endif /* __CALIBRATE_PARAMS_CONFIG_H__ */
// SX_MP_PORT_END: from base e7418c7ba1d3d757fd78030539a1e610beac1484
