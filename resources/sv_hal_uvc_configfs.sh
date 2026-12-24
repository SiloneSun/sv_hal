#!/bin/sh
# 来源：SDK source/iford/uvc/uvc_device_demo/resource/gadget-uvc-configfs.sh。
# 本项目独立副本；先停止旧应用，配置后启动prog_hal_demo2。
# 无参数保持纯UVC；uvc-uac启用视频+MIC；uac只启用MIC。会断开旧USB网络。
SV_HAL_UAC_CHANNELS=${SV_HAL_UAC_CHANNELS:-2}
case "$SV_HAL_UAC_CHANNELS" in
    1) UAC_CHANNEL_MASK=0x01 ;;
    2) UAC_CHANNEL_MASK=0x03 ;;
    *) echo "SV_HAL_UAC_CHANNELS must be 1 or 2" >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then echo "Usage: sh sv_hal_uvc_configfs.sh [uvc|uvc-uac|uac]" >&2; exit 2; fi
case "${1:-uvc}" in
    uvc) set -- -a1 -d0 -e0 -c0 -p0 ;;
    uvc-uac) set -- -a1 -d1 -e0 -c0 -p0 ;;
    uac) set -- -a0 -d1 -e0 -c0 -p0 ;;
    *) echo "Usage: sh sv_hal_uvc_configfs.sh [uvc|uvc-uac|uac]" >&2; exit 2 ;;
esac

# 关键命令失败即停止；配置函数必须直接调用，避免if/||抑制函数内的失败退出。
set -e

fail()
{
    echo "USB configuration failed: $*" >&2
    exit 1
}

USB_DEVICE_DIR=/sys/kernel/config/usb_gadget/s-star
USB_CONFIGS_DIR=/sys/kernel/config/usb_gadget/s-star/configs/default.1
USB_FUNCTIONS_DIR=/sys/kernel/config/usb_gadget/s-star/functions

FUNCTION_ENALBE=0
PREVIEW_ENALBE=0
# stream number
UVC_FUNCTION_ENABLE=0
UAC_FUNCTION_ENABLE=0
RNDIS_FUNCTION_ENABLE=0
HID_FUNCTION_ENABLE=0
USB_FFS_FUNCTION_ENABLE=0
ACM_FUNCTION_ENABLE=0
FFS_NAME=bulk

#uvc
UVC_STREAM_INDEX=0
UVC_STREAMING_MAX_PACKET_ARRAY="3072,1024,1024"
UVC_STREAMING_MAX_BURST_ARRAY="13,13,13"
UVC_STREAMING_INTERVAL_ARRAY="1,1,1,1,1,1"
UVC_STREAMING_NAME_ARRAY="Gimbal Camera,UVC Camera 1,UVC Camera 2"
UVC_STREAMING_FORMAT_YUV_ENABLE=0
UVC_STREAMING_FORMAT_NV12_ENABLE=0
UVC_STREAMING_FORMAT_MJPEG_ENABLE=1
UVC_STREAMING_FORMAT_H264_ENABLE=1
UVC_STREAMING_FORMAT_H265_ENABLE=0
UVC_STREAMING_FORMAT_AV1_ENABLE=0
UVC_VERSION=0x0110  #uvc1.5: 0x0150  uvc1.1:0x0110
UVC_MODE=0x0        #0x0 :isoc mode  o0x1:bulk mode

#massstorage
MASS_STORAGE_ENABLE=0
MASS_STORAGE_BACKING_FILE=/dev/mmcblk1p1
MASS_STORAGE_RO=0
MASS_STORAGE_REMOVABLE=1
MASS_STORAGE_CDROM=0
MASS_STORAGE_NOFUA=1

#remote_wake_up_des
REMOTE_WAKE_UP_ENABLE=0

USB_DEVICE_PID=0x0102
USB_DEVICE_VID=0x1d6b
MANUFACTURER="Linux Foundation"
PRODUCT="SEEVISION USB GADGET"
SERIAL_NUM="0123"
CONFIGURATION="composite device"
INQUIRY_STR="GimCam"

###########################################UVC CONFIG######################################################
# bBitsPerPixel(uncompressed/framebase)/bDefaultFrameIndex/bmaControls/guidFormat(uncompressed/framebase)
config_uvc_format_yuyv()
{
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv
    echo 0x10 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/bBitsPerPixel
    echo 0x01 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/bDefaultFrameIndex
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/bmaControls
    echo -ne \\x59\\x55\\x59\\x32\\x00\\x00\\x10\\x00\\x80\\x00\\x00\\xaa\\x00\\x38\\x9b\\x71 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/guidFormat
}

config_mass_storage()
{
    mkdir ${USB_FUNCTIONS_DIR}/mass_storage.instance0

    echo 1 > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/stall

    echo $MASS_STORAGE_RO > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/lun.0/ro
    echo $MASS_STORAGE_REMOVABLE > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/lun.0/removable
    echo $MASS_STORAGE_CDROM > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/lun.0/cdrom
    echo $MASS_STORAGE_NOFUA > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/lun.0/nofua

    echo $MASS_STORAGE_BACKING_FILE > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/lun.0/file
    echo "${INQUIRY_STR}" > ${USB_FUNCTIONS_DIR}/mass_storage.instance0/lun.0/inquiry_string
}

config_uvc_format_nv12()
{
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12
    echo 0x0C > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/bBitsPerPixel
    echo 0x01 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/bDefaultFrameIndex
    echo 0x04 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/bmaControls
    echo -ne \\x4e\\x56\\x31\\x32\\x00\\x00\\x10\\x00\\x80\\x00\\x00\\xaa\\x00\\x38\\x9b\\x71 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/guidFormat
}

config_uvc_format_mjpeg()
{
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default
    echo 0x01 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/bDefaultFrameIndex
    echo 0x04 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/bmaControls
}

config_uvc_format_h264()
{
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264
    echo 0x10 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/bBitsPerPixel
    echo 0x01 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/bDefaultFrameIndex
    echo 0x04 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/bmaControls
    echo -ne \\x48\\x32\\x36\\x34\\x00\\x00\\x10\\x00\\x80\\x00\\x00\\xaa\\x00\\x38\\x9b\\x71 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/guidFormat
}

config_uvc_format_h265()
{
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265
    echo 0x10 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/bBitsPerPixel
    echo 0x01 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/bDefaultFrameIndex
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/bmaControls
    echo -ne \\x48\\x32\\x36\\x35\\x00\\x00\\x10\\x00\\x80\\x00\\x00\\xaa\\x00\\x38\\x9b\\x71 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/guidFormat
}

config_uvc_format_av1()
{
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1
    echo 0x10 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/bBitsPerPixel
    echo 0x01 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/bDefaultFrameIndex
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/bmaControls
    echo -ne \\x41\\x56\\x30\\x31\\x00\\x00\\x10\\x00\\x80\\x00\\x00\\xaa\\x00\\x38\\x9b\\x71 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/guidFormat
}

# bmCapabilities/dwDefaultFrameInterval/dwFrameInterval/dwMaxBitRate/dwMaxVideoFrameBufferSize(uncompressed/mjpeg)/dwMinBitRate/wHeight/wWidth
config_uvc_frame_yuyv()
{
    UVC_FRAME_WIDTH=$1
    UVC_FRAME_HEIGHT=$2
    UVC_FRAME_INTERVAL=$3

    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/bmCapabilities
    echo $UVC_FRAME_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/dwDefaultFrameInterval
    echo "333333" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/dwFrameInterval
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*30)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/dwMaxBitRate
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*2)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/dwMaxVideoFrameBufferSize
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*10)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/dwMinBitRate
    echo $UVC_FRAME_HEIGHT > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/wHeight
    echo $UVC_FRAME_WIDTH > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv/${UVC_FRAME_HEIGHT}p/wWidth
}

config_uvc_frame_nv12()
{
    UVC_FRAME_WIDTH=$1
    UVC_FRAME_HEIGHT=$2
    UVC_FRAME_INTERVAL=$3

    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/bmCapabilities
    echo $UVC_FRAME_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/dwDefaultFrameInterval
    echo "333333" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/dwFrameInterval
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*12*30)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/dwMaxBitRate
    echo | awk "{print $UVC_FRAME_WIDTH*$UVC_FRAME_HEIGHT*3/2}" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/dwMaxVideoFrameBufferSize
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*12*10)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/dwMinBitRate
    echo $UVC_FRAME_HEIGHT > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/wHeight
    echo $UVC_FRAME_WIDTH > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12/${UVC_FRAME_HEIGHT}p/wWidth
}

config_uvc_frame_mjpeg()
{
    UVC_FRAME_WIDTH=$1
    UVC_FRAME_HEIGHT=$2
    UVC_FRAME_INTERVAL=$3

    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/bmCapabilities
    echo $UVC_FRAME_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/dwDefaultFrameInterval
    echo "333333" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/dwFrameInterval
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*30)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/dwMaxBitRate
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*2)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/dwMaxVideoFrameBufferSize
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*10)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/dwMinBitRate
    echo $UVC_FRAME_HEIGHT > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/wHeight
    echo $UVC_FRAME_WIDTH > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default/${UVC_FRAME_HEIGHT}p/wWidth
}

config_uvc_frame_h264()
{
    UVC_FRAME_WIDTH=$1
    UVC_FRAME_HEIGHT=$2
    UVC_FRAME_INTERVAL=$3

    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/bmCapabilities
    echo $UVC_FRAME_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/dwDefaultFrameInterval
    echo "333333" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/dwFrameInterval
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*30)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/dwMaxBitRate
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*10)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/dwMinBitRate
    echo $UVC_FRAME_HEIGHT > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/wHeight
    echo $UVC_FRAME_WIDTH > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264/${UVC_FRAME_HEIGHT}p/wWidth
}

config_uvc_frame_h265()
{
    UVC_FRAME_WIDTH=$1
    UVC_FRAME_HEIGHT=$2
    UVC_FRAME_INTERVAL=$3

    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/bmCapabilities
    echo $UVC_FRAME_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/dwDefaultFrameInterval
    echo "333333" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/dwFrameInterval
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*30)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/dwMaxBitRate
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*10)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/dwMinBitRate
    echo $UVC_FRAME_HEIGHT > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/wHeight
    echo $UVC_FRAME_WIDTH > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265/${UVC_FRAME_HEIGHT}p/wWidth
}

config_uvc_frame_av1()
{
    UVC_FRAME_WIDTH=$1
    UVC_FRAME_HEIGHT=$2
    UVC_FRAME_INTERVAL=$3

    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p
    echo 0x00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/bmCapabilities
    echo $UVC_FRAME_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/dwDefaultFrameInterval
    echo "333333" > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/dwFrameInterval
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*30)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/dwMaxBitRate
    echo $((UVC_FRAME_WIDTH*UVC_FRAME_HEIGHT*16*10)) > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/dwMinBitRate
    echo $UVC_FRAME_HEIGHT > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/wHeight
    echo $UVC_FRAME_WIDTH > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1/${UVC_FRAME_HEIGHT}p/wWidth
}

config_uvc_yuv()
{
    config_uvc_format_yuyv
    if [ $PREVIEW_ENALBE -eq 0 ] ; then
        config_uvc_frame_yuyv 320 240 333333
        config_uvc_frame_yuyv 640 480 333333
        config_uvc_frame_yuyv 1280 720 333333
        config_uvc_frame_yuyv 1920 1080 333333
        config_uvc_frame_yuyv 2560 1440 333333
        config_uvc_frame_yuyv 2592 1944 333333
        config_uvc_frame_yuyv 3840 2160 666666
    else
        if [ $UVC_STREAM_INDEX -eq 0 ] ; then
            config_uvc_frame_yuyv 320 240 333333
            config_uvc_frame_yuyv 640 480 333333
            config_uvc_frame_yuyv 1280 720 333333
            config_uvc_frame_yuyv 1920 1080 333333
            config_uvc_frame_yuyv 2560 1440 333333
            config_uvc_frame_yuyv 2592 1944 333333
            config_uvc_frame_yuyv 3840 2160 666666
        else
            config_uvc_frame_yuyv 320 240 333333
        fi
    fi

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/yuyv ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default/yuyv
}

config_uvc_nv12()
{
    config_uvc_format_nv12

    if [ $PREVIEW_ENALBE -eq 0 ] ; then
        config_uvc_frame_nv12 320 240 333333
        config_uvc_frame_nv12 640 480 333333
        config_uvc_frame_nv12 1280 720 333333
        config_uvc_frame_nv12 1920 1080 333333
        config_uvc_frame_nv12 2560 1440 333333
        config_uvc_frame_nv12 2592 1944 333333
        config_uvc_frame_nv12 3840 2160 666666
    else
        if [ $UVC_STREAM_INDEX -eq 0 ] ; then
            config_uvc_frame_nv12 320 240 333333
            config_uvc_frame_nv12 640 480 333333
            config_uvc_frame_nv12 1280 720 333333
            config_uvc_frame_nv12 1920 1080 333333
            config_uvc_frame_nv12 2560 1440 333333
            config_uvc_frame_nv12 2592 1944 333333
            config_uvc_frame_nv12 3840 2160 666666
        else
            config_uvc_frame_nv12 320 240 333333
        fi
    fi

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/uncompressed/nv12 ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default/nv12
}

config_uvc_mjpeg()
{
    config_uvc_format_mjpeg
    config_uvc_frame_mjpeg 720  1280 333333
    config_uvc_frame_mjpeg 1080 1920 333333
    config_uvc_frame_mjpeg 1280 720  333333
    config_uvc_frame_mjpeg 1920 1080 333333
    config_uvc_frame_mjpeg 3840 2160 333333

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/mjpeg/default ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default/mjpeg
}

config_uvc_h264()
{
    config_uvc_format_h264
    config_uvc_frame_h264 720  1280 333333
    config_uvc_frame_h264 1080 1920 333333
    config_uvc_frame_h264 1280 720  333333
    config_uvc_frame_h264 1920 1080 333333
    config_uvc_frame_h264 3840 2160 333333

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h264 ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default/h264
}

config_uvc_h265()
{
    config_uvc_format_h265
    if [ $PREVIEW_ENALBE -eq 0 ] ; then
        config_uvc_frame_h265 320 240 333333
        config_uvc_frame_h265 640 480 333333
        config_uvc_frame_h265 1280 720 333333
        config_uvc_frame_h265 1920 1080 333333
        config_uvc_frame_h265 2560 1440 333333
        config_uvc_frame_h265 2592 1944 333333
        config_uvc_frame_h265 3840 2160 333333
    else
        if [ $UVC_STREAM_INDEX -eq 0 ] ; then
            config_uvc_frame_h265 320 240 333333
            config_uvc_frame_h265 640 480 333333
            config_uvc_frame_h265 1280 720 333333
            config_uvc_frame_h265 1920 1080 333333
            config_uvc_frame_h265 2560 1440 333333
            config_uvc_frame_h265 2592 1944 333333
            config_uvc_frame_h265 3840 2160 333333
        else
            config_uvc_frame_h265 320 240 333333
        fi
    fi

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/h265 ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default/h265
}

config_uvc_av1()
{
    config_uvc_format_av1
    if [ $PREVIEW_ENALBE -eq 0 ] ; then
        config_uvc_frame_av1 320 240 333333
        config_uvc_frame_av1 640 480 333333
        config_uvc_frame_av1 1280 720 333333
        config_uvc_frame_av1 1920 1080 333333
        config_uvc_frame_av1 2560 1440 333333
        config_uvc_frame_av1 2592 1944 333333
        config_uvc_frame_av1 3840 2160 333333
    else
        if [ $UVC_STREAM_INDEX -eq 0 ] ; then
            config_uvc_frame_av1 320 240 333333
            config_uvc_frame_av1 640 480 333333
            config_uvc_frame_av1 1280 720 333333
            config_uvc_frame_av1 1920 1080 333333
            config_uvc_frame_av1 2560 1440 333333
            config_uvc_frame_av1 2592 1944 333333
            config_uvc_frame_av1 3840 2160 333333
        else
            config_uvc_frame_av1 320 240 333333
        fi
    fi

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/framebase/av1 ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default/av1
}

config_uvc()
{
    UVC_STREAMING_MAX_PACKET=`echo $UVC_STREAMING_MAX_PACKET_ARRAY | awk -F ',' '{print $'$((UVC_STREAM_INDEX+1))'}'`
    UVC_STREAMING_MAX_BURST=`echo $UVC_STREAMING_MAX_BURST_ARRAY | awk -F ',' '{print $'$((UVC_STREAM_INDEX+1))'}'`
    UVC_STREAMING_INTERVAL=`echo $UVC_STREAMING_INTERVAL_ARRAY | awk -F ',' '{print $'$((UVC_STREAM_INDEX+1))'}'`
    UVC_STREAMING_NAME=`echo $UVC_STREAMING_NAME_ARRAY | awk -F ',' '{print $'$((UVC_STREAM_INDEX+1))'}'`

    # 配置speed/name
    # streaming_maxpacket/streaming_maxburst/streaming_interval/bulk_streaming_ep
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}
    echo $UVC_STREAMING_MAX_PACKET > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming_maxpacket
    echo $UVC_STREAMING_MAX_BURST > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming_maxburst
    echo $UVC_STREAMING_INTERVAL > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming_interval
    echo -n $UVC_STREAMING_NAME > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming_name
    echo $UVC_MODE > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/bulk_streaming_ep

    # 绑定USB前声明仅实现的标准控制：AE mode(bit1)、曝光时间(bit3)。
    # 308G configfs要求每个字节独占一行；缺少节点时停止，避免描述符与实现不符。
    camera_controls=${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/terminal/camera/default/bmControls
    processing_controls=${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/processing/default/bmControls
    if [ ! -w "$camera_controls" ] || [ ! -w "$processing_controls" ]; then
        echo "Missing writable UVC bmControls attributes; gadget remains unbound" >&2
        exit 1
    fi
    printf '10\n0\n0\n' > "$camera_controls" || exit 1
    # 不向主机声称支持尚未接入的brightness等PU控制。
    printf '0\n0\n0\n' > "$processing_controls" || exit 1

    # 配置control
    # bcdUVC/dwClockFrequency
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/header/default
    echo $UVC_VERSION > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/header/default/bcdUVC
    echo 0x02DC6C00 > ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/header/default/dwClockFrequency
    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/header/default ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/class/fs/default
    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/header/default ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/control/class/ss/default

    # 配置streaming
    mkdir ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default

    if [ $UVC_STREAMING_FORMAT_YUV_ENABLE -gt 0 ]; then
        config_uvc_yuv
    fi
    if [ $UVC_STREAMING_FORMAT_MJPEG_ENABLE -gt 0 ]; then
        config_uvc_mjpeg
    fi
    if [ $UVC_STREAMING_FORMAT_NV12_ENABLE -gt 0 ]; then
        config_uvc_nv12
    fi
    if [ $UVC_STREAMING_FORMAT_H264_ENABLE -gt 0 ]; then
        config_uvc_h264
    fi
    if [ $UVC_STREAMING_FORMAT_H265_ENABLE -gt 0 ]; then
        config_uvc_h265
    fi

    if [ $UVC_STREAMING_FORMAT_AV1_ENABLE -gt 0 ]; then
        config_uvc_av1
    fi

    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/class/fs/default
    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/class/hs/default
    ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/header/default ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX}/streaming/class/ss/default
}

###########################################RNDIS CONFIG####################################################
config_rndis()
{
    # dev_addr/host_addr/qmult/class/subclass/protocol
    mkdir ${USB_FUNCTIONS_DIR}/rndis.instance0
}

config_uac()
{
    # V03首版16kHz，与hal::kUacSampleRate及DMIC采集一致，不做重采样。
    uac_sample_rate=16000
    # 本SDK的p方向是设备送MIC到PC；关闭c方向（PC扬声器）。
    uac_path=${USB_FUNCTIONS_DIR}/uac1.instance0
    mkdir "$uac_path" || return 1
    echo 0x02 > "$uac_path/req_number" || return 1
    echo 0x00 > "$uac_path/c_chmask" || return 1
    echo "$uac_sample_rate" > "$uac_path/c_srate" || return 1
    echo 0x02 > "$uac_path/c_ssize" || return 1
    echo "$UAC_CHANNEL_MASK" > "$uac_path/p_chmask" || return 1
    echo "$uac_sample_rate" > "$uac_path/p_srate" || return 1
    echo 0x02 > "$uac_path/p_ssize" || return 1
}

###########################################HID CONFIG######################################################
config_hid()
{
    # protocol/report_desc/report_length/subclass
    case $HID_FUNCTION_ENABLE in
    1)
        mkdir ${USB_FUNCTIONS_DIR}/hid.instance0
        echo 0x01 > ${USB_FUNCTIONS_DIR}/hid.instance0/protocol
        echo -ne \\x05\\x01\\x09\\x06\\xa1\\x01\\x05\\x07\\x19\\xe0\\x29\\xe7\\x15\\x00\\x25\\x01\\x75\\x01\\x95\\x08\\x81\\x02\\x95\\x01\\x75\\x08\\x81\\x03\\x95\\x05\\x75\\x01\\x05\\x08\\x19\\x01\\x29\\x05\\x91\\x02\\x95\\x01\\x75\\x03\\x91\\x03\\x95\\x06\\x75\\x08\\x15\\x00\\x25\\x65\\x05\\x07\\x19\\x00\\x29\\x65\\x81\\x00\\xc0 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_desc
        echo 0x3F > ${USB_FUNCTIONS_DIR}/hid.instance0/report_length
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/subclass
        ;;
    2)
        mkdir ${USB_FUNCTIONS_DIR}/hid.instance0
        echo 0x02 > ${USB_FUNCTIONS_DIR}/hid.instance0/protocol
        echo -ne \\x05\\x01\\x09\\x02\\xa1\\x01\\x09\\x01\\xa1\\x00\\x05\\x09\\x19\\x01\\x29\\x03\\x15\\x00\\x25\\x01\\x95\\x08\\x75\\x01\\x81\\x02\\x05\\x01\\x09\\x30\\x09\\x31\\x09\\x38\\x15\\x81\\x25\\x7f\\x75\\x08\\x95\\x03\\x81\\x06\\xc0\\xc0 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_desc
        echo 0x2E > ${USB_FUNCTIONS_DIR}/hid.instance0/report_length
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/subclass
        ;;
    3)
        mkdir ${USB_FUNCTIONS_DIR}/hid.instance0
        echo 0x01 > ${USB_FUNCTIONS_DIR}/hid.instance0/protocol
        echo -ne \\x05\\x01\\x09\\x06\\xa1\\x01\\x05\\x07\\x19\\xe0\\x29\\xe7\\x15\\x00\\x25\\x01\\x75\\x01\\x95\\x08\\x81\\x02\\x95\\x01\\x75\\x08\\x81\\x03\\x95\\x05\\x75\\x01\\x05\\x08\\x19\\x01\\x29\\x05\\x91\\x02\\x95\\x01\\x75\\x03\\x91\\x03\\x95\\x06\\x75\\x08\\x15\\x00\\x25\\x65\\x05\\x07\\x19\\x00\\x29\\x65\\x81\\x00\\xc0 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_desc
        echo 0x3F > ${USB_FUNCTIONS_DIR}/hid.instance0/report_length
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/subclass

        mkdir ${USB_FUNCTIONS_DIR}/hid.instance1
        echo 0x02 > ${USB_FUNCTIONS_DIR}/hid.instance1/protocol
        echo -ne \\x05\\x01\\x09\\x02\\xa1\\x01\\x09\\x01\\xa1\\x00\\x05\\x09\\x19\\x01\\x29\\x03\\x15\\x00\\x25\\x01\\x95\\x08\\x75\\x01\\x81\\x02\\x05\\x01\\x09\\x30\\x09\\x31\\x09\\x38\\x15\\x81\\x25\\x7f\\x75\\x08\\x95\\x03\\x81\\x06\\xc0\\xc0 > ${USB_FUNCTIONS_DIR}/hid.instance1/report_desc
        echo 0x2E > ${USB_FUNCTIONS_DIR}/hid.instance1/report_length
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance1/subclass
        ;;
    4)
        # Demo Kit
        mkdir ${USB_FUNCTIONS_DIR}/hid.instance0
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/protocol
        echo -ne   \\x06\\x00\\xFF\\x09\\x01\\xa1\\x01\\x15\\x00\\x26\\xFF\\x00\\x85\\xaa\\x75\\x08\\x95\\x3f\\x09\\x01\\x81\\x02\\x09\\x01\\x91\\x02\\xc0 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_desc
        echo 0x40 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_length
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/subclass
        ;;
    5)
        # HID Sensor
        mkdir ${USB_FUNCTIONS_DIR}/hid.instance0
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/protocol
        echo -ne \\x05\\x20\\x09\\x01\\xA1\\x01\\x85\\x01\\x05\\x20\\x09\\x11\\xA1\\x00\\x05\\x20\\x0A\\x09\\x03\\x15\\x00\\x25\\x02\\x75\\x08\\x95\\x01\\xA1\\x02\\x0A\\x30\\x08\\x0A\\x31\\x08\\x0A\\x32\\x08\\xB1\\x00\\xC0\\x0A\\x1F\\x03\\x15\\x00\\x25\\x01\\x75\\x01\\x95\\x01\\xA1\\x02\\x0A\\xC0\\x09\\xB1\\x03\\xC0\\x75\\x07\\x95\\x01\\xB1\\x03\\x0A\\x16\\x03\\x15\\x00\\x25\\x05\\x75\\x08\\x95\\x01\\xA1\\x02\\x0A\\x40\\x08\\x0A\\x41\\x08\\x0A\\x42\\x08\\x0A\\x43\\x08\\x0A\\x44\\x08\\x0A\\x44\\x08\\xB1\\x00\\xC0\\x0A\\x19\\x03\\x15\\x00\\x25\\x05\\x75\\x08\\x95\\x01\\xA1\\x02\\x0A\\x50\\x08\\x0A\\x51\\x08\\x0A\\x52\\x08\\x0A\\x53\\x08\\x0A\\x54\\x08\\x0A\\x55\\x08\\xB1\\x00\\xC0\\x0A\\x01\\x02\\x15\\x00\\x25\\x06\\x75\\x08\\x95\\x01\\xA1\\x02\\x0A\\x00\\x08\\x0A\\x01\\x08\\x0A\\x02\\x08\\x0A\\x03\\x08\\x0A\\x04\\x08\\x0A\\x05\\x08\\x0A\\x06\\x08\\xB1\\x00\\xC0\\x0A\\x0E\\x03\\x15\\x00\\x27\\xFF\\xFF\\xFF\\x7F\\x75\\x20\\x95\\x01\\x55\\x00\\xB1\\x02\\x0A\\x04\\x03\\x15\\x00\\x27\\xFF\\xFF\\xFF\\x7F\\x75\\x20\\x95\\x01\\x55\\x00\\xB1\\x02\\x0A\\xB1\\x24\\x16\\x01\\x80\\x26\\xFF\\x7F\\x75\\x10\\x95\\x01\\x55\\x0D\\xB1\\x02\\x0A\\xB1\\x34\\x16\\x01\\x80\\x26\\xFF\\x7F\\x75\\x10\\x95\\x01\\x55\\x0D\\xB1\\x02\\x0A\\xB2\\x14\\x16\\x01\\x80\\x26\\xFF\\x7F\\x75\\x10\\x95\\x01\\x55\\x00\\xB1\\x02\\x0A\\xB1\\x74\\x16\\x01\\x80\\x26\\xFF\\x7F\\x75\\x10\\x95\\x01\\x55\\xFD\\xB1\\x02\\x05\\x20\\x0A\\x01\\x02\\x15\\x00\\x25\\x06\\x75\\x08\\x95\\x01\\xA1\\x02\\x0A\\x00\\x08\\x0A\\x01\\x08\\x0A\\x02\\x08\\x0A\\x03\\x08\\x0A\\x04\\x08\\x0A\\x05\\x08\\x0A\\x06\\x08\\x81\\x02\\xC0\\x0A\\x02\\x02\\x15\\x00\\x25\\x05\\x75\\x08\\x95\\x01\\xA1\\x02\\x0A\\x10\\x08\\x0A\\x11\\x08\\x0A\\x12\\x08\\x0A\\x13\\x08\\x0A\\x14\\x08\\x0A\\x15\\x08\\x81\\x02\\xC0\\x0A\\xB1\\x04\\x15\\x00\\x25\\x01\\x75\\x08\\x95\\x01\\x55\\x00\\x81\\x02\\x0A\\xB2\\x04\\x16\\x00\\x00\\x26\\xFF\\x7F\\x75\\x10\\x95\\x01\\x55\\x0D\\x81\\x02\\xC0\\xC0 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_desc
        echo 0x16 > ${USB_FUNCTIONS_DIR}/hid.instance0/report_length
        echo 0x00 > ${USB_FUNCTIONS_DIR}/hid.instance0/subclass
        echo 0x01 > ${USB_FUNCTIONS_DIR}/hid.instance0/no_out_endpoint
        ;;
    esac
}

###########################################CDC ACM CONFIG###################################################
config_acm()
{
    mkdir ${USB_FUNCTIONS_DIR}/acm.instance0
}

config_usb_ffs()
{
    mkdir -p ${USB_FUNCTIONS_DIR}/ffs.${FFS_NAME}
    ln -s ${USB_FUNCTIONS_DIR}/ffs.${FFS_NAME} ${USB_CONFIGS_DIR}/ffs.${FFS_NAME}

    if [ ! -e /dev/usb-ffs/${FFS_NAME} ]; then
        mkdir -p /dev/usb-ffs/${FFS_NAME}
        mount -o uid=2000,gid=2000 -t functionfs ${FFS_NAME} /dev/usb-ffs/${FFS_NAME}
    fi

    mkdir -p ${USB_DEVICE_DIR}/os_desc
    echo MSFT100 > ${USB_DEVICE_DIR}/os_desc/qw_sign
    echo 0xB9    > ${USB_DEVICE_DIR}/os_desc/b_vendor_code
    echo 1       > ${USB_DEVICE_DIR}/os_desc/use
    ln -s ${USB_CONFIGS_DIR} ${USB_DEVICE_DIR}/os_desc/default.1

    # start usb ffs app
    /customer/bin/prog_usb_ffs loopback &

    # wait for usb ffs device ready
    for i in $(seq 1 30); do
        if [ -e /dev/usb-ffs/${FFS_NAME}/ep1 ] && [ -c /dev/usb-ffs/${FFS_NAME}/ep2 ]; then
            break
        fi
        sleep 0.1
    done
}

config_clear()
{
    if [ ! -d $USB_DEVICE_DIR ];then
        return
    fi

    # 判断UVC设备是否正在被使用
    if [ -e /dev/video0 ]; then
        if fuser /dev/video0 >/dev/null 2>&1; then
            fail "video0 is in use; stop the application first"
        fi
    fi

    # 判断ACM设备是否正在被使用
    if [ -e /dev/ttyGS0 ]; then
        if fuser /dev/ttyGS0 >/dev/null 2>&1; then
            fail "ttyGS0 is in use; stop its owner first"
        fi
    fi

    # 上次准备失败可能尚未绑定；内核对未绑定gadget再次解绑可返回ENODEV。
    old_udc=$(cat "$USB_DEVICE_DIR/UDC")
    if [ -n "$old_udc" ]; then
        echo "" > "$USB_DEVICE_DIR/UDC"
    fi
    old_udc=$(cat "$USB_DEVICE_DIR/UDC")
    [ -z "$old_udc" ] || fail "old gadget is still bound"

    for link in "$USB_CONFIGS_DIR"/*; do
        if [ -L "$link" ]; then rm "$link"; fi
    done

    #clear for ffs bulk
    if [ -e /dev/usb-ffs/${FFS_NAME} ]; then
        umount /dev/usb-ffs/${FFS_NAME}
        rmdir /dev/usb-ffs/${FFS_NAME}
        if [ -L "${USB_CONFIGS_DIR}/ffs.${FFS_NAME}" ]; then
            rm "${USB_CONFIGS_DIR}/ffs.${FFS_NAME}"
        fi
        if [ -d "${USB_FUNCTIONS_DIR}/ffs.${FFS_NAME}" ]; then
            rmdir "${USB_FUNCTIONS_DIR}/ffs.${FFS_NAME}"
        fi
    fi

    if [ -d $USB_CONFIGS_DIR/strings/0x409 ]; then
        rmdir  $USB_CONFIGS_DIR/strings/0x409
    fi
    if [ -d $USB_CONFIGS_DIR ]; then
        rmdir  $USB_CONFIGS_DIR
    fi

    for function_path in "$USB_FUNCTIONS_DIR"/*; do
        [ -d "$function_path" ] || continue
        i=${function_path##*/}
        case "$i" in uvc.*)
            rm -f $USB_FUNCTIONS_DIR/$i/control/class/fs/default
            rm -f $USB_FUNCTIONS_DIR/$i/control/class/ss/default
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/class/fs/default
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/class/hs/default
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/class/ss/default
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/header/default/yuyv
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/header/default/nv12
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/header/default/mjpeg
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/header/default/h264
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/header/default/h265
            rm -f $USB_FUNCTIONS_DIR/$i/streaming/header/default/av1

            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/uncompressed/yuyv ]; then
                for frame in "$function_path/streaming/uncompressed/yuyv"/*p; do
                    [ -d "$frame" ] || continue
                    rmdir "$frame"
                done
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/uncompressed/yuyv
            fi
            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/uncompressed/nv12 ]; then
                for frame in "$function_path/streaming/uncompressed/nv12"/*p; do
                    [ -d "$frame" ] || continue
                    rmdir "$frame"
                done
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/uncompressed/nv12
            fi
            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/mjpeg/default ]; then
                for frame in "$function_path/streaming/mjpeg/default"/*p; do
                    [ -d "$frame" ] || continue
                    rmdir "$frame"
                done
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/mjpeg/default
            fi
            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/framebase/h264 ]; then
                for frame in "$function_path/streaming/framebase/h264"/*p; do
                    [ -d "$frame" ] || continue
                    rmdir "$frame"
                done
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/framebase/h264
            fi
            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/framebase/h265 ]; then
                for frame in "$function_path/streaming/framebase/h265"/*p; do
                    [ -d "$frame" ] || continue
                    rmdir "$frame"
                done
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/framebase/h265
            fi

            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/framebase/av1 ]; then
                for frame in "$function_path/streaming/framebase/av1"/*p; do
                    [ -d "$frame" ] || continue
                    rmdir "$frame"
                done
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/framebase/av1
            fi

            if [ -d $USB_FUNCTIONS_DIR/$i/control/header/default ]; then
                rmdir $USB_FUNCTIONS_DIR/$i/control/header/default
            fi
            if [ -d $USB_FUNCTIONS_DIR/$i/streaming/header/default ]; then
                rmdir $USB_FUNCTIONS_DIR/$i/streaming/header/default
            fi

        ;; esac
        rmdir "$function_path"
    done

    if [ -d $USB_DEVICE_DIR/strings/0x409 ]; then
        rmdir  $USB_DEVICE_DIR/strings/0x409
    fi
    rmdir $USB_DEVICE_DIR
}

usage()
{
    echo -e "Usage:./gadget-configfs.sh -x NUM\n"
    echo -e "\t -a        add UVC, Examples: ./gadget-configfs.sh -a1 ---> one UVC device"
    echo -e "\t -d        add UAC"
    echo -e "\t -b        UVC close H265 and av1 format"
    echo -e "\t -c        add rndis"
    echo -e "\t -e        add HID"
    echo -e "\t -f        add remote wake up"
    echo -e "\t -g        add USB ffs bulk"
    echo -e "\t -n        add UVC name, Examples: ./gadget-configfs.sh -n usb1,usb2"
    echo -e "\t -m        UVC mode, Examples: ./gadget-configfs.sh -m 0, 0 :isoc mode,1:bulk mode"
    echo -e "\t -p        add CDC ACM"
    echo -e "\t -s        add Mass Storage"
    echo -e "\t -k FILE_DEV   backing file/block device for Mass Storage"
    echo -e "\t -r NUM    Mass Storage read only, 0/1"
    echo -e "\t -z        clear configfs"
}

main()
{
    while getopts ":a:b:c:d:e:f:g:n:m:s:p:k:r:z" opt
    do
        case $opt in
        a)
            UVC_FUNCTION_ENABLE=$OPTARG
            ;;
        b)
            PREVIEW_ENALBE=$OPTARG
            UVC_STREAMING_FORMAT_H265_ENABLE=0
            UVC_STREAMING_FORMAT_AV1_ENABLE=0
            ;;
        c)
            RNDIS_FUNCTION_ENABLE=$OPTARG
            ;;
        d)
            UAC_FUNCTION_ENABLE=$OPTARG
            ;;
        e)
            HID_FUNCTION_ENABLE=$OPTARG
            ;;
        f)
            REMOTE_WAKE_UP_ENABLE=$OPTARG
            ;;
        g)
            USB_FFS_FUNCTION_ENABLE=$OPTARG
            ;;
        n)
            UVC_STREAMING_NAME_ARRAY=$OPTARG
            ;;
        m)
            UVC_MODE=$OPTARG
            if [ $UVC_MODE -eq 0 ] ; then
                UVC_MODE=0x0
            else
                UVC_MODE=0x1
            fi
            ;;
        p)
            ACM_FUNCTION_ENABLE=$OPTARG
            ;;
        s)
            MASS_STORAGE_ENABLE=$OPTARG
            ;;
        k)
            MASS_STORAGE_BACKING_FILE=$OPTARG
            ;;
        r)
            MASS_STORAGE_RO=$OPTARG
            ;;
        z)
            config_clear
            exit 0
            ;;
        ?)
            usage
            exit 1
            ;;
        esac
    done

    if [ $UVC_FUNCTION_ENABLE -eq 0 ] && [ $UAC_FUNCTION_ENABLE -eq 0 ] && [ $RNDIS_FUNCTION_ENABLE -eq 0 ] && [ $ACM_FUNCTION_ENABLE -eq 0 ] && [ $HID_FUNCTION_ENABLE -eq 0 ] && [ $USB_FFS_FUNCTION_ENABLE -eq 0 ] && [ $MASS_STORAGE_ENABLE -eq 0 ]; then
        usage
        exit 1
    fi

    config_clear

    echo "UVC:$UVC_FUNCTION_ENABLE"
    echo "UAC:$UAC_FUNCTION_ENABLE"
    echo "RNDIS:$RNDIS_FUNCTION_ENABLE"
    echo "HID:$HID_FUNCTION_ENABLE"
    echo "FFS:$USB_FFS_FUNCTION_ENABLE"
    echo "CDC ACM:$ACM_FUNCTION_ENABLE"
    echo "MASS STORAGE:$MASS_STORAGE_ENABLE"
    # 已挂载时复用，避免其他gadget存在时umount失败后仍继续。
    if [ ! -d /sys/kernel/config/usb_gadget ]; then
        mount -t configfs none /sys/kernel/config
    fi
    mkdir $USB_DEVICE_DIR
    mkdir $USB_CONFIGS_DIR
    mkdir ${USB_DEVICE_DIR}/strings/0x409
    mkdir ${USB_CONFIGS_DIR}/strings/0x409

    # 配置configs
    # MaxPower/bmAttributes
    echo 0x02 > ${USB_CONFIGS_DIR}/MaxPower
    if [ $REMOTE_WAKE_UP_ENABLE -eq 1 ]; then
        echo 0xE0 > ${USB_CONFIGS_DIR}/bmAttributes
    else
        echo 0xC0 > ${USB_CONFIGS_DIR}/bmAttributes
    fi

    # 配置strings
    # manufacturer/product/serialnumber/configuration
    echo "$MANUFACTURER" > ${USB_DEVICE_DIR}/strings/0x409/manufacturer
    echo "$PRODUCT" > ${USB_DEVICE_DIR}/strings/0x409/product
    #echo "$SERIAL_NUM" > ${USB_DEVICE_DIR}/strings/0x409/serialnumber
    echo "$CONFIGURATION" > ${USB_CONFIGS_DIR}/strings/0x409/configuration

    # functions
    if [ $RNDIS_FUNCTION_ENABLE -gt 0 ]; then
        config_rndis
        ln -s ${USB_FUNCTIONS_DIR}/rndis.instance0 ${USB_CONFIGS_DIR}/rndis.instance0
    fi

    # functions
    while [ $UVC_STREAM_INDEX -lt $UVC_FUNCTION_ENABLE ]
    do
        config_uvc
        ln -s ${USB_FUNCTIONS_DIR}/uvc.instance${UVC_STREAM_INDEX} ${USB_CONFIGS_DIR}/uvc.instance${UVC_STREAM_INDEX}
        UVC_STREAM_INDEX=$((UVC_STREAM_INDEX + 1))
    done

    if [ $UAC_FUNCTION_ENABLE -gt 0 ]; then
        config_uac
        ln -s ${USB_FUNCTIONS_DIR}/uac1.instance0 ${USB_CONFIGS_DIR}/uac1.instance0 || exit 1
    fi

    # functions
    case $HID_FUNCTION_ENABLE in
    1)
        config_hid
        ln -s ${USB_FUNCTIONS_DIR}/hid.instance0 ${USB_CONFIGS_DIR}/hid.instance0
        ;;
    2)
        config_hid
        ln -s ${USB_FUNCTIONS_DIR}/hid.instance0 ${USB_CONFIGS_DIR}/hid.instance0
        ;;
    3)
        config_hid
        ln -s ${USB_FUNCTIONS_DIR}/hid.instance0 ${USB_CONFIGS_DIR}/hid.instance0
        ln -s ${USB_FUNCTIONS_DIR}/hid.instance1 ${USB_CONFIGS_DIR}/hid.instance1
        ;;
    4)
        config_hid
        ln -s ${USB_FUNCTIONS_DIR}/hid.instance0 ${USB_CONFIGS_DIR}/hid.instance0
        ;;
    5)
        config_hid
        ln -s ${USB_FUNCTIONS_DIR}/hid.instance0 ${USB_CONFIGS_DIR}/hid.instance0
        ;;
    esac

    # functions
    if [ $ACM_FUNCTION_ENABLE -gt 0 ]; then
        config_acm
        ln -s ${USB_FUNCTIONS_DIR}/acm.instance0 ${USB_CONFIGS_DIR}/acm.instance0
    fi

    if [ $MASS_STORAGE_ENABLE -gt 0 ]; then
        config_mass_storage
        ln -s ${USB_FUNCTIONS_DIR}/mass_storage.instance0 ${USB_CONFIGS_DIR}/mass_storage.instance0
    fi

    if [ $USB_FFS_FUNCTION_ENABLE -gt 0 ]; then
        config_usb_ffs
    fi

    # 配置device
    # UDC/bDeviceClass/bDeviceProtocol/bDeviceSubClass/bMaxPacketSize0/bcdDevice/bcdUSB/idProduct/idVendor
    echo 0xef > ${USB_DEVICE_DIR}/bDeviceClass
    echo 0x01 > ${USB_DEVICE_DIR}/bDeviceProtocol
    echo 0x02 > ${USB_DEVICE_DIR}/bDeviceSubClass
    echo 0x00 > ${USB_DEVICE_DIR}/bMaxPacketSize0
    echo 0x0419 > ${USB_DEVICE_DIR}/bcdDevice
    echo 0x0200 > ${USB_DEVICE_DIR}/bcdUSB
    echo $USB_DEVICE_PID > ${USB_DEVICE_DIR}/idProduct
    echo $USB_DEVICE_VID > ${USB_DEVICE_DIR}/idVendor
    # 绑定前检查所请求的功能均已加入配置，且UAC格式与应用一致。
    if [ "$UVC_FUNCTION_ENABLE" -gt 0 ]; then
        [ -L "$USB_CONFIGS_DIR/uvc.instance0" ] && [ -d "$USB_CONFIGS_DIR/uvc.instance0" ] || fail "UVC configuration link missing"
    fi
    if [ "$UAC_FUNCTION_ENABLE" -gt 0 ]; then
        [ -L "$USB_CONFIGS_DIR/uac1.instance0" ] && [ -d "$USB_CONFIGS_DIR/uac1.instance0" ] || fail "UAC configuration link missing"
        uac_path=$USB_FUNCTIONS_DIR/uac1.instance0
        [ "$(cat "$uac_path/p_srate")" = 16000 ] || fail "UAC rate readback differs from 16000"
        [ "$(( $(cat "$uac_path/p_chmask") ))" -eq "$((UAC_CHANNEL_MASK))" ] || fail "UAC channels readback mismatch"
        [ "$(( $(cat "$uac_path/p_ssize") ))" -eq 2 ] || fail "UAC sample size readback mismatch"
        [ "$(( $(cat "$uac_path/c_chmask") ))" -eq 0 ] || fail "unexpected UAC speaker direction"
    fi
    UDC=
    for controller in /sys/class/udc/*; do
        [ -d "$controller" ] || continue
        [ -z "$UDC" ] || fail "multiple UDCs found; controller selection required"
        UDC=${controller##*/}
    done
    [ -n "$UDC" ] || fail "no USB device controller found"
    echo "$UDC" > "${USB_DEVICE_DIR}/UDC" || fail "UDC binding failed"
    if [ "$(cat "${USB_DEVICE_DIR}/UDC")" != "$UDC" ]; then
        echo "" > "${USB_DEVICE_DIR}/UDC"
        fail "UDC binding readback mismatch"
    fi
    echo "UDC configuration is done (bound to $UDC; PC enumeration still requires a USB connection)"
}

main "$@"
