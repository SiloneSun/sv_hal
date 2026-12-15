// SX_MP_PORT_BEGIN: from base e7418c7ba1d3d757fd78030539a1e610beac1484, author liu <liulixiang@seevision.cn>, local snapshot of sv_stream_demo/camera/calibrateparams/CalibrateParams.cpp
#include "utils/logging.h"
#include "CalibrateParams.h"
#include <math.h>
#define CAL_DEBUG 1


/*! @brief Sensor bayer raw pixel order */
typedef enum {
    CUS_BAYER_RG = 0,       /**< bayer data start with R channel */
    CUS_BAYER_GR,             /**<  bayer data start with Gr channel */
    CUS_BAYER_BG,             /**<  bayer data start with B channel */
    CUS_BAYER_GB              /**<  bayer data start with Gb channel */
} CUS_SEN_BAYER;

CalibrateParams::CalibrateParams()
{
    memset(&m_MeshConvertBuffer, 0, sizeof(MeshConvertBuffer_t));
}

CalibrateParams::~CalibrateParams()
{
}

void head2TailExchange(uint16_t *src,uint32_t zise)
{
    int m;
    int x = zise - 1;
    uint16_t temp;

    for(m = 0; m < zise / 2; m++)
    {
        temp = src[m];
        src[m] = src[x];
        src[x] = temp;
        x--;
    }
    return;
}

void BicubicF(float fs, float* pFc0, float* pFc1, float* pFc2, float* pFc3)
{
    float fs3 = 0.0, fs2 = 0.0;

    fs2 = fs * fs;
    fs3 = fs * fs2;

    *pFc0 = 0.5f * (-fs3 + 2.0f * fs2 - fs);
    *pFc1 = 0.5f * (3.0f * fs3 - 5.0f * fs2 + 2.0f);
    *pFc2 = 0.5f * (-3 * fs3 + 4.0f * fs2 + fs);
    *pFc3 = 0.5f * (fs3 - fs2);
    return;
}

void InterpGridOptimization( uint32_t rawWidth, uint32_t rawHeight, uint32_t* pScaleCubic, uint32_t* pDeltaH, uint32_t* pDeltaV,
    uint32_t* pSubgridH, uint32_t* pSubgridV, uint32_t* pNH, uint32_t* pNV)
{
    uint32_t level, numGridH = LSC_MESH_H_V40, numGridV = LSC_MESH_V_V40, nWidth, nHeight;
    uint32_t blockWidth = 0, blockHeight = 0, sGwidth = 0, sGHeight = 0;
    uint32_t meshOverWidth = 0, meshOverHeight = 0;

    nWidth  = rawWidth >> 1;  // per-channel image width
    nHeight = rawHeight >> 1;  // per-channel image height

    level = 4; // Initial bicubic level level as 1 more than maximum 3

    do {
        if (level == 0){
            break;
        } else if (level > 0){
            level--;
        }

        sGwidth       = (nWidth + numGridH - 1) / numGridH;       // Ceil
        sGwidth       = (sGwidth + (1 << level) - 1) >> level;    // Ceil
        blockWidth    = sGwidth << level;                         // Bayer grid width
        meshOverWidth = blockWidth * numGridH - nWidth;           // two-side overhead
        sGHeight        = (nHeight + numGridV - 1) / numGridV;    // Ceil
        sGHeight        = (sGHeight + (1 << level) - 1) >> level; // Ceil
        blockHeight     = sGHeight << level;                      // Bayer grid height
        meshOverHeight  = blockHeight * numGridV - nHeight;       // two-side overhead

    } while (blockWidth < 18 || blockHeight < 9 || (sGwidth < 9) || (sGHeight < 9)
                || meshOverWidth >= blockWidth || meshOverHeight >= blockHeight
                || (blockWidth - (meshOverWidth + 1) / 2<18) || (sGwidth - (((meshOverWidth + 1) / 2) % sGwidth)<9));
    *pScaleCubic = 1 << level;
    *pDeltaH     = (meshOverWidth + 1) >> 1;
    *pDeltaV     = (meshOverHeight + 1) >> 1;
    *pSubgridH   = sGwidth;
    *pSubgridV   = sGHeight;
    *pNH         = numGridH;
    *pNV         = numGridV;
    return;
}

void MeshExtend1block( const uint16_t* pMeshIn, float* pMeshOut, uint32_t nx, uint32_t ny)
{
    uint32_t hMeshNum =0, vMeshNum = 0;

    for (vMeshNum = 1; vMeshNum < ny + 1; vMeshNum++) {
        for (hMeshNum = 1; hMeshNum < nx + 1; hMeshNum++) {
            pMeshOut[vMeshNum*(nx + 2) + hMeshNum] = pMeshIn[(vMeshNum - 1)*nx + hMeshNum - 1];
        }
    }
    pMeshOut[0 * (nx + 2) + 0]           = pMeshOut[1 * (nx + 2) + 1] * 2   - pMeshOut[2 * (nx + 2) + 2];
    pMeshOut[(ny + 1)*(nx + 2) + 0]      = pMeshOut[(ny)*(nx + 2) + 1] * 2  - pMeshOut[(ny - 1)*(nx + 2) + 2];
    pMeshOut[(ny + 1)*(nx + 2) + nx + 1] = pMeshOut[(ny)*(nx + 2) + nx] * 2 - pMeshOut[(ny - 1)*(nx + 2) + nx - 1];
    pMeshOut[0 * (nx + 2) + nx + 1]      = pMeshOut[1 * (nx + 2) + nx] * 2  - pMeshOut[2 * (nx + 2) + nx - 1];

    for (vMeshNum = 1; vMeshNum<ny + 1; vMeshNum++) {
        pMeshOut[vMeshNum*(nx + 2) + 0]      = pMeshOut[vMeshNum*(nx + 2) + 1] * 2 - pMeshOut[vMeshNum*(nx + 2) + 2];
        pMeshOut[vMeshNum*(nx + 2) + nx + 1] = pMeshOut[vMeshNum*(nx + 2) + nx] * 2 - pMeshOut[vMeshNum*(nx + 2) + nx - 1];
    }
    for (hMeshNum = 1; hMeshNum<nx + 1; hMeshNum++) {
        pMeshOut[0 * (nx + 2) + hMeshNum]      = pMeshOut[1 * (nx + 2) + hMeshNum] * 2 - pMeshOut[2 * (nx + 2) + hMeshNum];
        pMeshOut[(ny + 1)*(nx + 2) + hMeshNum] = pMeshOut[(ny)*(nx + 2) + hMeshNum] * 2 - pMeshOut[(ny - 1)*(nx + 2) + hMeshNum];
    }
    return;
}

void MeshExtend1block( const float* pMeshIn, float* pMeshOut, uint32_t nx, uint32_t ny)
{
    uint32_t hMeshNum =0, vMeshNum = 0;

    for (vMeshNum = 1; vMeshNum < ny + 1; vMeshNum++) {
        for (hMeshNum = 1; hMeshNum < nx + 1; hMeshNum++) {
            pMeshOut[vMeshNum*(nx + 2) + hMeshNum] = pMeshIn[(vMeshNum - 1)*nx + hMeshNum - 1];
        }
    }
    pMeshOut[0 * (nx + 2) + 0]           = pMeshOut[1 * (nx + 2) + 1] * 2   - pMeshOut[2 * (nx + 2) + 2];
    pMeshOut[(ny + 1)*(nx + 2) + 0]      = pMeshOut[(ny)*(nx + 2) + 1] * 2  - pMeshOut[(ny - 1)*(nx + 2) + 2];
    pMeshOut[(ny + 1)*(nx + 2) + nx + 1] = pMeshOut[(ny)*(nx + 2) + nx] * 2 - pMeshOut[(ny - 1)*(nx + 2) + nx - 1];
    pMeshOut[0 * (nx + 2) + nx + 1]      = pMeshOut[1 * (nx + 2) + nx] * 2  - pMeshOut[2 * (nx + 2) + nx - 1];

    for (vMeshNum = 1; vMeshNum<ny + 1; vMeshNum++) {
        pMeshOut[vMeshNum*(nx + 2) + 0]      = pMeshOut[vMeshNum*(nx + 2) + 1] * 2 - pMeshOut[vMeshNum*(nx + 2) + 2];
        pMeshOut[vMeshNum*(nx + 2) + nx + 1] = pMeshOut[vMeshNum*(nx + 2) + nx] * 2 - pMeshOut[vMeshNum*(nx + 2) + nx - 1];
    }
    for (hMeshNum = 1; hMeshNum<nx + 1; hMeshNum++) {
        pMeshOut[0 * (nx + 2) + hMeshNum]      = pMeshOut[1 * (nx + 2) + hMeshNum] * 2 - pMeshOut[2 * (nx + 2) + hMeshNum];
        pMeshOut[(ny + 1)*(nx + 2) + hMeshNum] = pMeshOut[(ny)*(nx + 2) + hMeshNum] * 2 - pMeshOut[(ny - 1)*(nx + 2) + hMeshNum];
    }
    return;
}


void ScaleTables(uint16_t* pMeshIn, uint16_t* pMeshOut, uint32_t fullWidth, uint32_t fullHeight, uint32_t outputWidth, uint32_t outputHeight,
    uint32_t offsetX, uint32_t offsetY, uint32_t scaleX, uint32_t scaleY)
{
    float cxm,cx0,cx1,cx2,cym,cy0,cy1,cy2,am,a0,a1,a2,bm,b0,b1,b2,tx,ty;
    uint32_t  vMeshNum,hMeshNum,scale,channelWidth,channelHeight,sgh,sgv,ix,iy;
    uint32_t   gh,gv,dh,dv,gh_up,gv_up,dh_up,dv_up,meshHMax,meshVMax,pMeshH = 1,pMeshV = 1;
    float gh_full, gv_full;
    float extendMesh[(LSC_MESH_H_V40 + 3) * (LSC_MESH_V_V40 + 3)];

    InterpGridOptimization(outputWidth, outputHeight, &scale, &dh, &dv, &sgh, &sgv, &pMeshH, &pMeshV);
    gh = sgh * scale;
    gv = sgv * scale;

    //  Upsampling the output roll-off mesh grid by scale factor
    gh_up = gh * scaleX;
    gv_up = gv * scaleY;
    dh_up = dh * scaleX;
    dv_up = dv * scaleY;

    // Calculate the rolloff grid at the full resolution
    meshHMax = LSC_MESH_H_V40;
    meshVMax = LSC_MESH_V_V40;
    channelWidth  = fullWidth >> 1;  // per-channel image width
    channelHeight = fullHeight >> 1;  // per-channel image height

    gh_full = (channelWidth - 1) / static_cast<float>(meshHMax);
    gv_full = (channelHeight - 1) / static_cast<float>(meshVMax);

    // outer extend the mesh data 1 block by keeping the same slope
    MeshExtend1block(pMeshIn, extendMesh, meshHMax + 1, meshVMax + 1);

    //  resample Extended Mesh data onto the roll-off mesh grid
    for (vMeshNum = 0; vMeshNum < (pMeshV + 1); vMeshNum++) {
        for (hMeshNum = 0; hMeshNum < (pMeshH + 1); hMeshNum++) {
            tx = static_cast<float>(gh_full + hMeshNum * gh_up - dh_up + offsetX / 2) / gh_full;
            ix = static_cast<uint32_t>(floor(tx));
            tx = tx - static_cast<float>(ix);

            ty = static_cast<float>(gv_full + vMeshNum * gv_up - dv_up + offsetY / 2) / gv_full;
            iy = static_cast<uint32_t>(floor(ty));
            ty = ty - static_cast<float>(iy);

            if ((vMeshNum == 0) || (hMeshNum == 0) || (vMeshNum == pMeshV) || (hMeshNum == pMeshH)) {
                // for boundary points, use bilinear interpolation
                b1 = (1 - tx)* extendMesh[iy * (meshHMax + 3) + ix] +
                     tx      * extendMesh[iy * (meshHMax + 3) + ix + 1];
                b2 = (1 - tx)* extendMesh[(iy + 1)*(meshHMax + 3) + ix] +
                     tx      * extendMesh[(iy + 1)*(meshHMax + 3) + ix + 1];
                pMeshOut[(vMeshNum * (pMeshH + 1)) + hMeshNum] = (((1.0f - ty)*b1 + ty*b2) + 0.5);

            } else {
                // for nonboundary points, use bicubic interpolation
                // get x direction coeff and y direction coeff
                BicubicF(tx, &cxm, &cx0, &cx1, &cx2);
                BicubicF(ty, &cym, &cy0, &cy1, &cy2);

                am = extendMesh[(iy - 1) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy - 1) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy - 1) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy - 1) * (meshHMax + 3) + (ix + 2)];
                bm = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                am = extendMesh[(iy) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy) * (meshHMax + 3) + (ix + 2)];
                b0 = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                am = extendMesh[(iy + 1) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy + 1) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy + 1) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy + 1) * (meshHMax + 3) + (ix + 2)];
                b1 = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                am = extendMesh[(iy + 2) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy + 2) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy + 2) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy + 2) * (meshHMax + 3) + (ix + 2)];
                b2 = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                pMeshOut[(vMeshNum * (pMeshH + 1)) + hMeshNum] =
                (((cym * bm) + (cy0 * b0) + (cy1 * b1) + (cy2 * b2)) + 0.5);
            }
        }
    }
    return;
}


void ScaleTables(float* pMeshIn, uint16_t* pMeshOut, uint32_t fullWidth, uint32_t fullHeight, uint32_t outputWidth, uint32_t outputHeight,
    uint32_t offsetX, uint32_t offsetY, uint32_t scaleX, uint32_t scaleY)
{
    float cxm,cx0,cx1,cx2,cym,cy0,cy1,cy2,am,a0,a1,a2,bm,b0,b1,b2,tx,ty;
    uint32_t  vMeshNum,hMeshNum,scale,channelWidth,channelHeight,sgh,sgv,ix,iy;
    uint32_t   gh,gv,dh,dv,gh_up,gv_up,dh_up,dv_up,meshHMax,meshVMax,pMeshH = 1,pMeshV = 1;
    float gh_full, gv_full;
    float extendMesh[(LSC_MESH_H_V40 + 3) * (LSC_MESH_V_V40 + 3)];

    InterpGridOptimization(outputWidth, outputHeight, &scale, &dh, &dv, &sgh, &sgv, &pMeshH, &pMeshV);
    gh = sgh * scale;
    gv = sgv * scale;

    //  Upsampling the output roll-off mesh grid by scale factor
    gh_up = gh * scaleX;
    gv_up = gv * scaleY;
    dh_up = dh * scaleX;
    dv_up = dv * scaleY;

    // Calculate the rolloff grid at the full resolution
    meshHMax = LSC_MESH_H_V40;
    meshVMax = LSC_MESH_V_V40;
    channelWidth  = fullWidth >> 1;  // per-channel image width
    channelHeight = fullHeight >> 1;  // per-channel image height

    gh_full = (channelWidth - 1) / static_cast<float>(meshHMax);
    gv_full = (channelHeight - 1) / static_cast<float>(meshVMax);

    // outer extend the mesh data 1 block by keeping the same slope
    MeshExtend1block(pMeshIn, extendMesh, meshHMax + 1, meshVMax + 1);

    //  resample Extended Mesh data onto the roll-off mesh grid
    for (vMeshNum = 0; vMeshNum < (pMeshV + 1); vMeshNum++) {
        for (hMeshNum = 0; hMeshNum < (pMeshH + 1); hMeshNum++) {
            tx = static_cast<float>(gh_full + hMeshNum * gh_up - dh_up + offsetX / 2) / gh_full;
            ix = static_cast<uint32_t>(floor(tx));
            tx = tx - static_cast<float>(ix);

            ty = static_cast<float>(gv_full + vMeshNum * gv_up - dv_up + offsetY / 2) / gv_full;
            iy = static_cast<uint32_t>(floor(ty));
            ty = ty - static_cast<float>(iy);

            if ((vMeshNum == 0) || (hMeshNum == 0) || (vMeshNum == pMeshV) || (hMeshNum == pMeshH)) {
                // for boundary points, use bilinear interpolation
                b1 = (1 - tx)* extendMesh[iy * (meshHMax + 3) + ix] +
                     tx      * extendMesh[iy * (meshHMax + 3) + ix + 1];
                b2 = (1 - tx)* extendMesh[(iy + 1)*(meshHMax + 3) + ix] +
                     tx      * extendMesh[(iy + 1)*(meshHMax + 3) + ix + 1];
                pMeshOut[(vMeshNum * (pMeshH + 1)) + hMeshNum] = (uint16_t)(((1.0f - ty)*b1 + ty*b2) + 0.5);

            } else {
                // for nonboundary points, use bicubic interpolation
                // get x direction coeff and y direction coeff
                BicubicF(tx, &cxm, &cx0, &cx1, &cx2);
                BicubicF(ty, &cym, &cy0, &cy1, &cy2);

                am = extendMesh[(iy - 1) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy - 1) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy - 1) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy - 1) * (meshHMax + 3) + (ix + 2)];
                bm = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                am = extendMesh[(iy) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy) * (meshHMax + 3) + (ix + 2)];
                b0 = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                am = extendMesh[(iy + 1) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy + 1) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy + 1) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy + 1) * (meshHMax + 3) + (ix + 2)];
                b1 = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                am = extendMesh[(iy + 2) * (meshHMax + 3) + (ix - 1)];
                a0 = extendMesh[(iy + 2) * (meshHMax + 3) + (ix)];
                a1 = extendMesh[(iy + 2) * (meshHMax + 3) + (ix + 1)];
                a2 = extendMesh[(iy + 2) * (meshHMax + 3) + (ix + 2)];
                b2 = ((cxm * am) + (cx0 * a0) + (cx1 * a1) + (cx2 * a2));

                pMeshOut[(vMeshNum * (pMeshH + 1)) + hMeshNum] =
                (uint16_t)(((cym * bm) + (cy0 * b0) + (cy1 * b1) + (cy2 * b2)) + 0.5);
            }
        }
    }
    return;
}

int32_t CalibrateParams::afCalibrate(AfParameterOtp_t afParameter,MI_ISP_AF_MotorType_t* afMotorPara)
{
    int32_t afInf = 0, afMid = 0, afMacro = 0;
    uint32_t checkSumAF = 0;
    uint32_t checkSumAFOri = 0;
    uint8_t result = 0;
    afInf = afParameter.afInf;
    afMid = afParameter.afMid;
    afMacro = afParameter.afMacro;
    if (NULL == afMotorPara) {
        SV_LOG_ERROR("bsp.calibration", "[CalibrateParams] afCalibrate afMotorPara == NULL \n");
        result = -2;
        return result;
    }
    //sktc0405 mid not burn, use eeprom afmacro
    afMacro = (int32_t)(( 42 * afMid - 7 * afMacro) / 35 + 0.5);
    afInf -=5;

    SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] afCalibrate after convert afInf = %d afMid = %d afMacro = %d", afInf, afMid, afMacro);
    // MI_ISP_AF_MotorType_t m_afMotorPara; //mstar af parameter
    // if (0 != MI_ISP_AF_GetMotor(0, 0, &m_afMotorPara)) {
    //     SV_LOG_ERROR("bsp.calibration", "[CalibrateParams] afCalibrate MI_ISP_AF_GetMotor error\n");
    //     result = -3;
    //     return result;
    // }
    // afMotorPara->u16MinMotorStep = m_afMotorPara.u16MinMotorStep;
    // afMotorPara->u16MaxMotorStep = m_afMotorPara.u16MaxMotorStep;

    afMotorPara->u16MinMotorPos = afInf;
    afMotorPara->u16MaxMotorPos = afMacro;
    return result;
}

int32_t CalibrateParams::lscParaConvert(MI_ISP_IQ_AlscType_t* alscPara, SensorModelType sensorType, uint8_t lscBaseIndex, CalibrateParamsConfig_t &calibraParConfig)
{SV_LOG_TRACE("bsp.calibration", "trace");
    if (static_cast<unsigned int>(sensorType) >= goldenLscParaCount)
    {
        SV_LOG_ERROR("bsp.calibration", "[CalibrateParams] missing golden LSC data: sensorType=%d, golden_count=%u\n",
               static_cast<int>(sensorType), goldenLscParaCount);
        return -1;
    }
    uint8_t result = 0;
    // uint32_t checkSumLsc = 0;
    // uint32_t checkSumLscOri = 0;
    uint8_t fisrtPixel = calibraParConfig.u32FisrtPixel;
    bool sensorDiffLscOtp= calibraParConfig.u32SensorDiffLscOtp;
    SensorLscWinSizeInfo_t lscWinInfo = calibraParConfig.stSensorLscWinSizeInfo[lscBaseIndex];
    calibraParConfig.stAlscPara[0] = *alscPara;
    // uint16_t *tempGr = NULL, *tempR = NULL, *tempB = NULL, *tempGrGolden = NULL, *tempRGolden = NULL, *tempBGolden = NULL;
    uint16_t *gridR = (uint16_t*)malloc(OTP_LSC_TABLE_ORIG_X * OTP_LSC_TABLE_ORIG_Y * sizeof(uint16_t));
    uint16_t *gridB = (uint16_t*)malloc(OTP_LSC_TABLE_ORIG_X * OTP_LSC_TABLE_ORIG_Y * sizeof(uint16_t));
    uint16_t *gridGr = (uint16_t*)malloc(OTP_LSC_TABLE_ORIG_X * OTP_LSC_TABLE_ORIG_Y * sizeof(uint16_t));
    uint16_t *gridGb = (uint16_t*)malloc(OTP_LSC_TABLE_ORIG_X * OTP_LSC_TABLE_ORIG_Y * sizeof(uint16_t));

    uint16_t *dstGridR = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));
    uint16_t *dstGridB = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));;
    uint16_t *dstGridGr = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));;
    uint16_t *dstGridGb = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));;

    uint16_t *goldenDstGridR = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));
    uint16_t *goldenDstGridB = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));
    uint16_t *goldenDstGridGr = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));
    uint16_t *goldenDstGridGb = (uint16_t*)malloc(OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y * sizeof(uint16_t));

    uint8_t mLscPara[OTP_LSC_SIZE] = { 0 }; //lsc data

    memcpy(mLscPara, &calibraParConfig.u8LscTalbe[0], OTP_LSC_SIZE);
    // golden
    for (uint32_t i = 0; i < OTP_LSC_UNIT_SIZE ; i = i + 2) {
        gridR[i / 2 ] = ((goldenLscPara[sensorType][i]) << 8 | goldenLscPara[sensorType][i + 1]);
        gridGr[i / 2] = ((goldenLscPara[sensorType][i + OTP_LSC_UNIT_SIZE]) << 8 | goldenLscPara[sensorType][i + OTP_LSC_UNIT_SIZE + 1]);
        gridGb[i / 2] = ((goldenLscPara[sensorType][i + OTP_LSC_UNIT_SIZE * 2]) << 8 | goldenLscPara[sensorType][i + OTP_LSC_UNIT_SIZE * 2+ 1]);
        gridB[i / 2] = ((goldenLscPara[sensorType][i + OTP_LSC_UNIT_SIZE * 3]) << 8 | goldenLscPara[sensorType][i + OTP_LSC_UNIT_SIZE * 3+ 1]);
    }
SV_LOG_TRACE("bsp.calibration", "trace");
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :golden top-lef %d %d %d %d",gridGr[0],gridR[0],gridB[0],gridGb[0]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :golden top-lef %d %d %d %d",gridGr[0],gridR[0],gridB[0],gridGb[0]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :golden top-right %d %d %d %d",gridGr[14],gridR[14],gridB[14],gridGb[14]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :golden bottom-lef %d %d %d %d",gridGr[210],gridR[210],gridB[210],gridGb[210]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :golden bottom-right %d %d %d %d",gridGr[224],gridR[224],gridB[224],gridGb[224]);
    image_resize_16(gridGr,goldenDstGridGr, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    image_resize_16(gridR,goldenDstGridR, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    image_resize_16(gridB,goldenDstGridB, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    image_resize_16(gridGb,goldenDstGridGb, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    // golden traslater end

    // unit
    for (uint32_t i = 0; i < OTP_LSC_UNIT_SIZE; i = i + 2) {
        gridR[i / 2] = ((mLscPara[i] << 8) | mLscPara[i + 1]);
        gridGr[i / 2] = ((mLscPara[i + OTP_LSC_UNIT_SIZE] << 8) | mLscPara[i + OTP_LSC_UNIT_SIZE + 1]);
        gridGb[i / 2] = ((mLscPara[i + OTP_LSC_UNIT_SIZE * 2] << 8) | mLscPara[i + OTP_LSC_UNIT_SIZE * 2 + 1]);
        gridB[i / 2] = ((mLscPara[i + OTP_LSC_UNIT_SIZE * 3] << 8) | mLscPara[i + OTP_LSC_UNIT_SIZE * 3 + 1]);
    }
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :unit top-lef %d %d %d %d",gridGr[0],gridR[0],gridB[0],gridGb[0]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :unit top-right %d %d %d %d",gridGr[14],gridR[14],gridB[14],gridGb[14]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :unit bottom-lef %d %d %d %d",gridGr[210],gridR[210],gridB[210],gridGb[210]);
    // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :unit bottom-right %d %d %d %d",gridGr[224],gridR[224],gridB[224],gridGb[224]);

    image_resize_16(gridGr,dstGridGr, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    image_resize_16(gridR,dstGridR, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    image_resize_16(gridB,dstGridB, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);
    image_resize_16(gridGb,dstGridGb, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_ORIG_Y, OTP_LSC_TABLE_ORIG_X, OTP_LSC_TABLE_X, OTP_LSC_TABLE_Y, OTP_LSC_TABLE_X);

    // switch (fisrtPixel) {SV_LOG_TRACE("bsp.calibration", "trace");
    //     case CUS_BAYER_RG:
    //         SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert CUS_BAYER_RG");
    //         tempGr = dstGridGr;
    //         tempGrGolden = goldenDstGridGr;
    //         dstGridGr = dstGridB;
    //         goldenDstGridGr = goldenDstGridB;
    //         dstGridB = tempGr;
    //         goldenDstGridB = tempGrGolden;

    //         tempR = dstGridR;
    //         tempRGolden = goldenDstGridR;
    //         dstGridR = dstGridGb;
    //         goldenDstGridR = goldenDstGridGb;
    //         dstGridGb = tempR;
    //         goldenDstGridGb = tempRGolden;
    //         break;
    //     case CUS_BAYER_BG:
    //         SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert CUS_BAYER_BG");
    //         tempGr = dstGridGr;
    //         tempGrGolden = goldenDstGridGr;
    //         dstGridGr = dstGridR;
    //         goldenDstGridGr = goldenDstGridR;
    //         dstGridR = tempGr;
    //         goldenDstGridR = tempGrGolden;

    //         tempB = dstGridB;
    //         tempBGolden = goldenDstGridB;
    //         dstGridB = dstGridGb;
    //         goldenDstGridB = goldenDstGridGb;
    //         dstGridGb = tempB;
    //         goldenDstGridGb = tempBGolden;
    //         break;
    //     case CUS_BAYER_GR:
    //         SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert CUS_BAYER_GR");
    //         tempGr = dstGridGr;
    //         tempGrGolden = goldenDstGridGr;
    //         dstGridGr = dstGridGb;
    //         goldenDstGridGr = goldenDstGridGb;
    //         dstGridGb = tempGr;
    //         goldenDstGridGb = tempGrGolden;

    //         tempB = dstGridB;
    //         tempBGolden = goldenDstGridB;
    //         dstGridB = dstGridR;
    //         goldenDstGridB = goldenDstGridR;
    //         dstGridR = tempB;
    //         goldenDstGridR = tempBGolden;
    //         break;
    // }
    if (lscWinInfo.FullSizeHeight != lscWinInfo.LscFullSizeHeight || lscWinInfo.FullSizeWith != lscWinInfo.LscFullSizeWith) {SV_LOG_TRACE("bsp.calibration", "trace");
        ScaleTables(&dstGridGr[0], &dstGridGr[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);

        ScaleTables(&dstGridR[0], &dstGridR[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);

        ScaleTables(&dstGridB[0], &dstGridB[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);

        ScaleTables(&dstGridGb[0], &dstGridGb[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);


        ScaleTables(&goldenDstGridR[0], &goldenDstGridR[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);

        ScaleTables(&goldenDstGridB[0], &goldenDstGridB[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);

        ScaleTables(&goldenDstGridGb[0], &goldenDstGridGb[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);

        ScaleTables(&goldenDstGridGr[0], &goldenDstGridGr[0], lscWinInfo.FullSizeWith, lscWinInfo.FullSizeHeight,
        lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset , 1, 1);
    }
    SV_LOG_DEBUG("bsp.calibration", "\n[CalibrateParams] lscParaConvert \
    lscWinInfo.FullSizeHeight%d lscWinInfo.LscFullSizeHeight%d lscWinInfo.FullSizeWith%d lscWinInfo.LscFullSizeWith%d fisrtPixel %d\n",
    lscWinInfo.FullSizeHeight, lscWinInfo.LscFullSizeHeight, lscWinInfo.FullSizeWith, lscWinInfo.LscFullSizeWith);
    if (sensorDiffLscOtp) {SV_LOG_TRACE("bsp.calibration", "trace");
        head2TailExchange(&dstGridGr[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
        head2TailExchange(&dstGridR[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
        head2TailExchange(&dstGridB[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
        head2TailExchange(&dstGridGb[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);

        head2TailExchange(&goldenDstGridR[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
        head2TailExchange(&goldenDstGridB[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
        head2TailExchange(&goldenDstGridGb[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
        head2TailExchange(&goldenDstGridGr[0], OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y);
    }

    for (int y = 0; y < 3; y++) {
        for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y; i++) {
            m_MeshConvertBuffer.meshInTableG[y][i] = (((float) (goldenDstGridGb[i] + goldenDstGridGr[i]) / (dstGridGb[i] + dstGridGr[i])) * alscPara->u16TableG[y][i]);
            m_MeshConvertBuffer.meshInTableR[y][i] = (((float) goldenDstGridR[i] / dstGridR[i]) * alscPara->u16TableR[y][i]);
            m_MeshConvertBuffer.meshInTableB[y][i] = (((float)  goldenDstGridB[i] / dstGridB[i]) * alscPara->u16TableB[y][i]);
        }
        // SV_LOG_DEBUG("bsp.calibration", "");
        // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :Convert top-lef %f %f %f", m_MeshConvertBuffer.meshInTableG[y][0], m_MeshConvertBuffer.meshInTableR[y][0], m_MeshConvertBuffer.meshInTableB[y][0]);
        // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :Convert top-right %f %f %f", m_MeshConvertBuffer.meshInTableG[y][26], m_MeshConvertBuffer.meshInTableR[y][26], m_MeshConvertBuffer.meshInTableB[y][26]);
        // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :Convert bottom-lef %f %f %f", m_MeshConvertBuffer.meshInTableG[y][432], m_MeshConvertBuffer.meshInTableR[y][432], m_MeshConvertBuffer.meshInTableB[y][432]);
        // SV_LOG_DEBUG("bsp.calibration", "[CalibrateParams] lscParaConvert :Convert bottom-right %f %f %f", m_MeshConvertBuffer.meshInTableG[y][458], m_MeshConvertBuffer.meshInTableR[y][458], m_MeshConvertBuffer.meshInTableB[y][458]);
    }

    return result;
}

int32_t CalibrateParams::lscCalibrate(SensorLscWinSizeInfo_t lscWinInfo, MI_ISP_IQ_AlscType_t* alscPara)
{SV_LOG_TRACE("bsp.calibration", "trace");
    uint8_t result = 0;
    float min = 1024;
    float ratio = 0;
    if (NULL == alscPara) {SV_LOG_TRACE("bsp.calibration", "trace");
        SV_LOG_ERROR("bsp.calibration", "[CalibrateParams] lscCalibrate alscPara == NULL ");
        result = -1;
        return result;
    }
    if ((((lscWinInfo.SensorOutWith == lscWinInfo.VpeInputWith) && (lscWinInfo.SensorOutHeight == lscWinInfo.VpeInputHeight))
            && ((lscWinInfo.SensorOutWith == lscWinInfo.FullSizeWith) && (lscWinInfo.SensorOutHeight == lscWinInfo.FullSizeHeight)))
            || (((lscWinInfo.SensorOutWith == lscWinInfo.VpeInputWith) && (lscWinInfo.SensorOutHeight == lscWinInfo.VpeInputHeight))
            && ((lscWinInfo.SensorOutWith == lscWinInfo.LscFullSizeWith) && (lscWinInfo.SensorOutHeight == lscWinInfo.LscFullSizeHeight)))) {
        SV_LOG_DEBUG("bsp.calibration", "\n [CalibrateParams] lscCalibrate full size and binning skip Scale \n");
        for (int y = 0; y < 3; y++) {
            for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y ;i++) {
                alscPara->u16TableG[y][i] =  (uint16_t)(m_MeshConvertBuffer.meshInTableG[y][i] + 0.5);
                if(alscPara->u16TableG[y][i] < min) {
                    min = alscPara->u16TableG[y][i];
                }
                alscPara->u16TableR[y][i] = (uint16_t)(m_MeshConvertBuffer.meshInTableR[y][i] + 0.5);
                if(alscPara->u16TableR[y][i] < min) {
                    min = alscPara->u16TableR[y][i];
                }
                alscPara->u16TableB[y][i] = (uint16_t)(m_MeshConvertBuffer.meshInTableB[y][i] + 0.5);
                if(alscPara->u16TableB[y][i] < min) {
                    min = alscPara->u16TableB[y][i];
                }
            }
        }
        if(min < 1024) {
            ratio = 1024 / min;
            for (int y = 0; y < 3; y++) {
                for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y ;i++) {
                    alscPara->u16TableG[y][i] = (uint16_t)(alscPara->u16TableG[y][i] * ratio + 0.5);
                    alscPara->u16TableR[y][i] = (uint16_t)(alscPara->u16TableR[y][i] * ratio + 0.5);
                    alscPara->u16TableB[y][i] = (uint16_t)(alscPara->u16TableB[y][i] * ratio + 0.5);
                }
            }
        }
    } else {
        SV_LOG_DEBUG("bsp.calibration", "\n [CalibrateParams] lscCalibrate lsc scale convert \n");
        for (int y = 0; y < 3; y++) {
            ScaleTables(&m_MeshConvertBuffer.meshInTableG[y][0], &alscPara->u16TableG[y][0], lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight,
                lscWinInfo.VpeInputWith, lscWinInfo.VpeInputHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset, 1, 1);

            ScaleTables(&m_MeshConvertBuffer.meshInTableR[y][0], &alscPara->u16TableR[y][0], lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight,
                lscWinInfo.VpeInputWith, lscWinInfo.VpeInputHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset, 1, 1);

            ScaleTables(&m_MeshConvertBuffer.meshInTableB[y][0], &alscPara->u16TableB[y][0], lscWinInfo.LscFullSizeWith, lscWinInfo.LscFullSizeHeight,
                lscWinInfo.VpeInputWith, lscWinInfo.VpeInputHeight, lscWinInfo.Xoffset, lscWinInfo.Yoffset, 1, 1);
        }
        for (int y = 0; y < 3; y++) {
            for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y ;i++) {
                if(alscPara->u16TableG[y][i] < min) {
                    min = alscPara->u16TableG[y][i];
                }
                if(alscPara->u16TableR[y][i] < min) {
                    min = alscPara->u16TableR[y][i];
                }
                if(alscPara->u16TableB[y][i] < min) {
                    min = alscPara->u16TableB[y][i];
                }
            }
        }
       if(min < 1024) {
            ratio = 1024 / min;
            for (int y = 0; y < 3; y++) {
                for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y ;i++) {
                    alscPara->u16TableG[y][i] = (uint16_t)(alscPara->u16TableG[y][i] * ratio + 0.5);
                    alscPara->u16TableR[y][i] = (uint16_t)(alscPara->u16TableR[y][i] * ratio + 0.5);
                    alscPara->u16TableB[y][i] = (uint16_t)(alscPara->u16TableB[y][i] * ratio + 0.5);
                }
            }
        }
    }
    return result;
}
//ISP输入裁剪时，使用该接口进行alsc参数的裁剪适配。
//参数说明：
//stCurRes： 使用 MI_SNR_GetCurRes(sensor_id, &pu8CurResIdx, &pstCurRes);  获取当前vif输出尺寸
//alscPara： 从ISP中获取到的效果参数
//dstCropInfo :MI_ISP_GetInputPortCrop( get_isp_devid(), get_isp_chnid(), &stCropInfo); 当前isp处理的尺寸
int32_t CalibrateParams::lscCalibrateManualCrop(MI_SNR_Res_t stCurRes, MI_ISP_IQ_AlscType_t* alscPara, MI_SYS_WindowRect_t dstCropInfo)
{SV_LOG_TRACE("bsp.calibration", "trace");
    uint8_t result = 0;
    float min = 1024;
    float ratio = 0;
    MI_ISP_IQ_AlscType_t  tempAlscPara;
    memset(&tempAlscPara, 0, sizeof(MI_ISP_IQ_AlscType_t));

    if((stCurRes.stCropRect.u16Width == dstCropInfo.u16Width) && (stCurRes.stCropRect.u16Height == dstCropInfo.u16Height))
    {
        SV_LOG_DEBUG("bsp.calibration", "\n[CalibrateParams] lscCalibrateManualCrop input = output not need crop \n");
        return result;
    }
    if (NULL == alscPara) {
        SV_LOG_ERROR("bsp.calibration", "\n[CalibrateParams] lscCalibrateManualCrop alscPara == NULL \n");
        result = -1;
        return result;
    }

    SV_LOG_DEBUG("bsp.calibration", "\n [lscCalibrateManualCrop]  before %d %d %d \n",alscPara->u16TableG[0][0],alscPara->u16TableG[1][0],alscPara->u16TableG[2][0]);
    for (int y = 0; y < 3; y++) {
        ScaleTables(&alscPara->u16TableG[y][0], &tempAlscPara.u16TableG[y][0], stCurRes.stCropRect.u16Width, stCurRes.stCropRect.u16Height,
            dstCropInfo.u16Width, dstCropInfo.u16Height, dstCropInfo.u16X, dstCropInfo.u16Y, 1, 1);

        ScaleTables(&alscPara->u16TableR[y][0], &tempAlscPara.u16TableR[y][0], stCurRes.stCropRect.u16Width, stCurRes.stCropRect.u16Height,
            dstCropInfo.u16Width, dstCropInfo.u16Height, dstCropInfo.u16X, dstCropInfo.u16Y, 1, 1);

        ScaleTables(&alscPara->u16TableB[y][0], &tempAlscPara.u16TableB[y][0], stCurRes.stCropRect.u16Width, stCurRes.stCropRect.u16Height,
            dstCropInfo.u16Width, dstCropInfo.u16Height, dstCropInfo.u16X, dstCropInfo.u16Y, 1, 1);
    }
    for (int y = 0; y < 3; y++) {
        for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y ;i++) {
            if(tempAlscPara.u16TableG[y][i] < min) {
                min = tempAlscPara.u16TableG[y][i];
            }
            if(tempAlscPara.u16TableR[y][i] < min) {
                min = tempAlscPara.u16TableR[y][i];
            }
            if(tempAlscPara.u16TableB[y][i] < min) {
                min = tempAlscPara.u16TableB[y][i];
            }
        }
    }
    if(min < 1024) {
        ratio = 1024 / min;
        for (int y = 0; y < 3; y++) {
            for (uint32_t i = 0 ;i < OTP_LSC_TABLE_X * OTP_LSC_TABLE_Y ;i++) {
                tempAlscPara.u16TableG[y][i] = (uint16_t)(tempAlscPara.u16TableG[y][i] * ratio + 0.5);
                tempAlscPara.u16TableR[y][i] = (uint16_t)(tempAlscPara.u16TableR[y][i] * ratio + 0.5);
                tempAlscPara.u16TableB[y][i] = (uint16_t)(tempAlscPara.u16TableB[y][i] * ratio + 0.5);
            }
        }
    }
    alscPara = &tempAlscPara;
    SV_LOG_DEBUG("bsp.calibration", "\n [lscCalibrateManualCrop]  after %d %d %d\n",alscPara->u16TableG[0][0],alscPara->u16TableG[1][0],alscPara->u16TableG[2][0]);
    return result;
}
// SX_MP_PORT_END: from base e7418c7ba1d3d757fd78030539a1e610beac1484
