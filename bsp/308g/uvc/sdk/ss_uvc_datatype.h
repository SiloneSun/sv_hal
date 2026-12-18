/* SigmaStar trade secret */
/* Copyright (c) [2019~2020] SigmaStar Technology.
All rights reserved.

Unless otherwise stipulated in writing, any and all information contained
herein regardless in any format shall remain the sole proprietary of
SigmaStar and be kept in strict confidence
(SigmaStar Confidential Information) by the recipient.
Any unauthorized act including without limitation unauthorized disclosure,
copying, use, reproduction, sale, distribution, modification, disassembling,
reverse engineering and compiling of the contents of SigmaStar Confidential
Information is unlawful and strictly prohibited. SigmaStar hereby reserves the
rights to any and all damages, losses, costs and expenses resulting therefrom.
*/
#ifndef _SS_UVC_DATATYPE_H_
#define _SS_UVC_DATATYPE_H_

#include <linux/usb/ch9.h>
#include <linux/videodev2.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "video.h"
#include "uvc.h"
#include "list.h"

#define MSB250X_DIR "/sys/class/udc/1f284200.msb250x-udc-p0"
#define DWC3_DIR "/sys/class/udc/1f100400.dwc3"

#define v4l2_fourcc_usr(a, b, c, d)\
    ((__u32)(a) | ((__u32)(b) << 8) | ((__u32)(c) << 16) | ((__u32)(d) << 24))
#define UVC_SUPPORT_DEBUG
#define UVC_VC_EXTENSION1_UNIT_ID   6 //ISP
#define UVC_VC_EXTENSION2_UNIT_ID   2 //customer
#define UVC_VC_EXTENSION3_UNIT_ID   4 //Microsoft
#define UVC_VC_OUTPUT_TERMINAL_ID   7
#define UVC_VC_PROCESSING_UNIT_ID   3
#define UVC_VC_INPUT_TERMINAL_ID    1
#define UVC_VC_SELECTOR_UNIT_ID     0xfe

#define SS_UVC_SUCCESS 0

typedef unsigned int size_t;
#ifndef V4L2_PIX_FMT_HEVC
#define V4L2_PIX_FMT_HEVC     v4l2_fourcc('H', 'E', 'V', 'C') /* HEVC aka H.265 */
#endif
#define V4L2_PIX_FMT_H265     V4L2_PIX_FMT_HEVC /* add claude.rao */
#define V4L2_PIX_FMT_AV01     v4l2_fourcc('A', 'V', '0', '1')

#define MaxFrameSize    320*240*2   //define in kernel

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a)                  ((sizeof(a) / sizeof(a[0])))
#endif
#define CLEAR(x)                       memset(&(x), 0, sizeof (x))
#define FrameInterval2FrameRate(val)   ((int)(1.0/val*10000000))
#define FrameRate2FrameInterval(val)   ((int)(1.0/val*10000000))

#define clamp(val, min, max) ({                 \
        __typeof__(val) __val = (val);              \
        __typeof__(min) __min = (min);              \
        __typeof__(max) __max = (max);              \
        __val = __val < __min ? __min: __val;   \
        __val > __max ? __max: __val; })

#define IS_NULL(val)   ((val==NULL)?true:false)
#define IS_TRUE(val)   ((val!=0)?true:false)
#define IS_ZERO(val)   ((val==0)?true:false)
#define IS_NOZERO(val) ((val!=0)?true:false)
#define IS_EQUAL(vala,valb) ((vala==valb)?true:false)

/*FOR UVC DEVICE STATUS*/
#define UVC_DEVICE_MASK  0
#define UVC_DEVICE_INITIAL        ((1<<7) << UVC_DEVICE_MASK)
#define UVC_DEVICE_ENUMURATED     ((1<<6) << UVC_DEVICE_MASK)
#define UVC_DEVICE_REQBUFS        ((1<<5) << UVC_DEVICE_MASK)
#define UVC_DEVICE_STREAMON       ((1<<4) << UVC_DEVICE_MASK)
#define UVC_INTDEV_INITIAL        ((1<<3) << UVC_DEVICE_MASK)
#define UVC_INTDEV_STARTED        ((1<<2) << UVC_DEVICE_MASK)
#define UVC_INTDEV_STREAMON       ((1<<1) << UVC_DEVICE_MASK)
#define UVC_INTDEV_UNDEFINE       ((1<<0) << UVC_DEVICE_MASK)

#define UVC_CHANGE_STATUS(val,mask,bit) \
         do{val= bit ? (mask | val) : ( val & (~mask));}while(0)
#define UVC_SET_STATUS(val,mask)    UVC_CHANGE_STATUS(val,mask,1)
#define UVC_UNSET_STATUS(val,mask)  UVC_CHANGE_STATUS(val,mask,0)
#define UVC_GET_STATUS(val,mask)    IS_TRUE((val & mask))
#define UVC_INPUT_ISENABLE(val)   ( UVC_GET_STATUS(val,UVC_INTDEV_INITIAL  )     &&\
                                    UVC_GET_STATUS(val,UVC_INTDEV_STARTED  )     && \
                                    UVC_GET_STATUS(val,UVC_INTDEV_STREAMON ))
#define UVC_OUTPUT_ISENABLE(val)  ( UVC_GET_STATUS(val,UVC_DEVICE_INITIAL )      && \
                                    UVC_GET_STATUS(val,UVC_DEVICE_ENUMURATED )   && \
                                    UVC_GET_STATUS(val,UVC_DEVICE_REQBUFS )      && \
                                    UVC_GET_STATUS(val,UVC_DEVICE_STREAMON ))
#define UVC_DEVICE_ISREADY(val)   ( UVC_GET_STATUS(val,UVC_DEVICE_INITIAL )      &&\
                                    UVC_GET_STATUS(val,UVC_INTDEV_INITIAL )      &&\
                                    UVC_GET_STATUS(val,UVC_INTDEV_STARTED ))

#define UVC_BUFFER_FLAGS_FRAME_NOEND    (1 << 0)
#define UVC_BUFFER_FLAGS_STILL_IMAGE    (1 << 1)
#define UVC_BUFFER_FLAGS_IR_ON          (1 << 2)

typedef enum
{
    UVC_STILL_IMAGE_TRIGGER_NORMAL = 0,
    UVC_STILL_IMAGE_TRIGGER_TRANSMIT = 1,
    UVC_STILL_IMAGE_TRIGGER_BULK_TRANSMIT = 2,
    UVC_STILL_IMAGE_TRIGGER_ABORT_TRANSMIT = 3,
} UVC_STILL_IMAGE_TRIGGER_TYPE_e;

typedef enum
{
    UVC_DBG_NONE = 0,
    UVC_DBG_ERR,
    UVC_DBG_WRN,
    UVC_DBG_INFO,
    UVC_DBG_DEBUG,
    UVC_DBG_TRACE,
    UVC_DBG_ALL
} UVC_DBG_LEVEL_e;


#define ASCII_COLOR_RED                          "\033[1;31m"
#define ASCII_COLOR_WHITE                        "\033[1;37m"
#define ASCII_COLOR_YELLOW                       "\033[1;33m"
#define ASCII_COLOR_BLUE                         "\033[1;36m"
#define ASCII_COLOR_GREEN                        "\033[1;32m"
#define ASCII_COLOR_END                          "\033[0m"

extern UVC_DBG_LEVEL_e uvc_debug_level;
extern bool  uvc_func_trace;

#ifdef UVC_SUPPORT_DEBUG
#define UVC_TRACE(dev, fmt, args...) ({do{if(uvc_debug_level>=UVC_DBG_TRACE)\
                {printf(ASCII_COLOR_GREEN"[APP TRACE][dev:%s]:%s[%d]: " fmt ASCII_COLOR_END"\n", dev?dev->name:NULL, __FUNCTION__,__LINE__,##args);}}while(0);})
#define UVC_DEBUG(dev, fmt, args...) ({do{if(uvc_debug_level>=UVC_DBG_DEBUG)\
                {printf(ASCII_COLOR_GREEN"[APP DEBUG][dev:%s]:%s[%d]: " fmt ASCII_COLOR_END"\n", dev?dev->name:NULL, __FUNCTION__,__LINE__,##args);}}while(0);})
#define UVC_INFO(dev, fmt, args...)     ({do{if(uvc_debug_level>=UVC_DBG_INFO)\
                {printf(ASCII_COLOR_GREEN"[APP INFO][dev:%s]:%s[%d]: " fmt ASCII_COLOR_END"\n", dev?dev->name:NULL, __FUNCTION__,__LINE__,##args);}}while(0);})
#define UVC_WRN(dev, fmt, args...)      ({do{if(uvc_debug_level>=UVC_DBG_WRN)\
                {printf(ASCII_COLOR_YELLOW"[APP WRN][dev:%s]: %s[%d]: " fmt ASCII_COLOR_END"\n", dev?dev->name:NULL, __FUNCTION__,__LINE__, ##args);}}while(0);})
#define UVC_ERR(dev, fmt, args...)      ({do{if(uvc_debug_level>=UVC_DBG_ERR)\
                {printf(ASCII_COLOR_RED"[APP ERR][dev:%s]: %s[%d]: " fmt ASCII_COLOR_END"\n", dev?dev->name:NULL, __FUNCTION__,__LINE__, ##args);}}while(0);})
#define UVC_EXIT_ERR(fmt, args...) ({do\
                {printf(ASCII_COLOR_RED"<<<%s[%d] " fmt ASCII_COLOR_END"\n",__FUNCTION__,__LINE__,##args);}while(0);})
#define UVC_ENTER()                ({do{if(uvc_func_trace)\
                {printf(ASCII_COLOR_BLUE">>>%s[%d] \n" ASCII_COLOR_END"\n",__FUNCTION__,__LINE__);}}while(0);})
#define UVC_EXIT_OK()              ({do{if(uvc_func_trace)\
                {printf(ASCII_COLOR_BLUE"<<<%s[%d] \n" ASCII_COLOR_END"\n",__FUNCTION__,__LINE__);}}while(0);})
#else
#define UVC_DEBUG(fmt, args...) NULL
#define UVC_ERR(fmt, args...)   NULL
#define UVC_INFO(fmt, args...)  NULL
#define UVC_WRN(fmt, args...)   NULL
#endif

#ifndef ExecFunc
#define ExecFunc(_func_, _ret_) \
    if (_func_ != _ret_)\
    {\
        printf("[%s %d]exec function failed\n", __FUNCTION__,__LINE__);\
        return -1;\
    }
#endif

typedef enum {
    USB_ISOC_MODE,
    USB_BULK_MODE,
} Transfer_Mode_e;

typedef enum {
    UVC_CONTROL_INTERFACE = UVC_INTF_CONTROL,
    UVC_STREAMING_INTERFACE = UVC_INTF_STREAMING,
} Control_Type_e;

typedef struct UVC_Control_s {
    Control_Type_e ctype;
    unsigned char control;
    unsigned char entity;
    uint32_t length;
    unsigned char pending_set;
} UVC_Control_t;

typedef enum {
    BUFFER_FREE,
    BUFFER_DEQUEUE,
    BUFFER_FILLING,
    BUFFER_QUEUE,
} buffer_status_e;

struct buffer {
    struct v4l2_buffer buf;
    union {
        void   *mmap;
        struct {
            unsigned long *userptr;
            unsigned long handle;
        };
    };
    size_t length;
    buffer_status_e status;
    bool is_tail;
    bool ir_status;
};

struct uvc_frame_info {
    uint32_t width;
    uint32_t height;
    uint32_t intervals[8];
};

struct uvc_format_info {
    uint32_t fcc;
    const struct uvc_frame_info *frames;
};

static const struct uvc_frame_info uvc_frames_yuyv[] = {
    {  320, 240, { 333333, 0 }, },
    {  640, 480, { 333333, 0 }, },
    { 1280, 720, { 333333, 0 }, },
    { 1920, 1080,{ 333333, 0 }, },
    { 2560, 1440,{ 333333, 0 }, },
    { 2592, 1944,{ 333333, 0 }, },
    { 3840, 2160,{ 333333, 0 }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_frames_nv12[] = {
    {  320, 240, { 333333, 0 }, },
    {  640, 480, { 333333, 0 }, },
    { 1280, 720, { 333333, 0 }, },
    { 1920, 1080,{ 333333, 0 }, },
    { 2560, 1440,{ 333333, 0 }, },
    { 2592, 1944,{ 333333, 0 }, },
    { 3840, 2160,{ 333333, 0 }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_frames_mjpg[] = {
    { 720,  1280, { 333333, 0 }, },
    { 1080, 1920, { 333333, 0 }, },
    { 1280, 720 , { 333333, 0 }, },
    { 1920, 1080, { 333333, 0 }, },
    { 3840, 2160, { 333333, 0 }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_frames_h264[] = {
    { 720,  1280, { 333333, 0 }, },
    { 1080, 1920, { 333333, 0 }, },
    { 1280, 720 , { 333333, 0 }, },
    { 1920, 1080, { 333333, 0 }, },
    { 3840, 2160, { 333333, 0 }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_frames_h265[] = {
    {  320, 240, { 333333, 0 }, },
    {  640, 480, { 333333, 0 }, },
    { 1280, 720, { 333333, 0 }, },
    { 1920,1080, { 333333, 0 }, },
    { 2560,1440, { 333333, 0 }, },
    { 2592, 1944,{ 333333, 0 }, },
    { 3840,2160, { 333333, 0 }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_frames_ir[] = {
    {  340, 340, { 333333, 0 }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_frames_av1[] = {
    {  320, 240, { 333333, 0 }, },
    {  640, 480, { 333333, 0 }, },
    { 1280, 720, { 333333, 0 }, },
    { 1920,1080, { 333333, 0 }, },
    { 2560,1440, { 333333, 0 }, },
    { 2592, 1944,{ 333333, 0 }, },
    { 3840,2160, { 333333, 0 }, },
    { 0, 0, { 0, }, },
};


static const struct uvc_format_info uvc_formats_wh[] = {
    { V4L2_PIX_FMT_MJPEG, uvc_frames_mjpg },
};

static const struct uvc_format_info uvc_formats[] = {
    // { V4L2_PIX_FMT_YUYV,  uvc_frames_yuyv },
    { V4L2_PIX_FMT_MJPEG, uvc_frames_mjpg },
    // { V4L2_PIX_FMT_NV12,  uvc_frames_nv12 },
    { V4L2_PIX_FMT_H264,  uvc_frames_h264 },
    // { V4L2_PIX_FMT_H265,  uvc_frames_h265 },
    // { V4L2_PIX_FMT_AV01,  uvc_frames_av1  },
};

static const struct uvc_format_info uvc_formats_ir[] = {
    { V4L2_PIX_FMT_GREY,  uvc_frames_ir },
};

static const struct uvc_frame_info uvc_still_frames_yuyv[] = {
    { 1920,1080, { 0, }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_still_frames_nv12[] = {
    { 1920,1080, { 0, }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_still_frames_mjpg[] = {
    { 1920,1080, { 0, }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_still_frames_h264[] = {
    { 1920,1080, { 0, }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_still_frames_h265[] = {
    { 1920,1080, { 0, }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_frame_info uvc_still_frames_av1[] = {
    { 1920,1080, { 0, }, },
    { 0, 0, { 0, }, },
};

static const struct uvc_format_info uvc_still_formats[] = {
    { V4L2_PIX_FMT_YUYV,  uvc_still_frames_yuyv },
    { V4L2_PIX_FMT_MJPEG, uvc_still_frames_mjpg },
    { V4L2_PIX_FMT_NV12,  uvc_still_frames_nv12 },
    { V4L2_PIX_FMT_H264,  uvc_still_frames_h264 },
    { V4L2_PIX_FMT_H265,  uvc_still_frames_h265 },
    { V4L2_PIX_FMT_H265,  uvc_still_frames_av1  },
};

typedef struct Stream_Params_s {
    /* video format framerate */
    uint32_t fcc;
    uint32_t iformat;
    uint32_t iframe;
    uint32_t width;
    uint32_t height;
    double frameRate;
    uint32_t maxframesize;
} Stream_Params_t;

typedef enum {
    UVC_MEMORY_MMAP,
    UVC_MEMORY_USERPTR,
} UVC_IO_MODE_e;

typedef enum{
    UVC_DEV_NORMAL,
    UVC_DEV_WHCOLOR,
    UVC_DEV_WHIR,
} UVC_DEV_TYPE_e;

typedef struct SS_UVC_Setting_s {
    /* buffer related*/
    uint8_t nbuf;
    /* payload related*/
    uint32_t maxpacket;
    uint8_t mult;
    uint8_t burst;
    /* interface num */
    uint8_t c_intf;
    uint8_t s_intf;
    /* v4l2 memory type */
    UVC_IO_MODE_e io_mode;
    /* transfer mode : bulk or isoc */
    Transfer_Mode_e mode;
    UVC_DEV_TYPE_e dev_type;
} SS_UVC_Setting_t;

typedef struct SS_UVC_BufInfo_s {
    unsigned long length;
    union {
        struct { // for userptr
            unsigned long start;
            unsigned long handle;
        };
        void *buf;           // for mmap
    } b;
    bool is_tail;
    bool is_keyframe;
    bool ir_status;
} SS_UVC_BufInfo_t;

typedef struct SS_UVC_USERPTR_BufOpts_s {
    int32_t  (* UVC_DevFillBuffer)(void *uvc,SS_UVC_BufInfo_t *bufInfo);
    int32_t  (* UVC_DevFinishBuffer)(void *uvc,SS_UVC_BufInfo_t *bufInfo);
} SS_UVC_USERPTR_BufOpts_t;

typedef struct SS_UVC_MMAP_BufOpts_s {
    int32_t  (* UVC_DevFillBuffer)(void *uvc,SS_UVC_BufInfo_t *bufInfo);
} SS_UVC_MMAP_BufOpts_t;

typedef struct SS_UVC_OPS_s {
    int32_t  (* UVC_Inputdev_Init)  (void *uvc);
    int32_t  (* UVC_Inputdev_Deinit)(void *uvc);
    union {
        SS_UVC_MMAP_BufOpts_t m;
        SS_UVC_USERPTR_BufOpts_t u;
    };
    int32_t  (* UVC_StartCapture)   (void *uvc,Stream_Params_t format);
    int32_t  (* UVC_StopCapture)    (void *uvc);
    void     (* UVC_ForceIdr)       (void *uvc);
    /* Local bounded control hook. SET setup is validated separately from DATA. */
    int32_t (*UVC_Control)(void *uvc, uint8_t entity, uint8_t selector,
        uint8_t request, uint8_t *data, uint32_t *length, int data_stage);
    void (*UVC_ControlDisconnect)(void *uvc);
} SS_UVC_OPS_t;

typedef struct SS_UVC_ChnAttr_s {
    SS_UVC_Setting_t setting;
    SS_UVC_OPS_t fops;
} SS_UVC_ChnAttr_t;

typedef struct SS_UVC_Device_s {
#define UVC_MOD_MAGIC 0xEFDBAE00
#define UVC_MOD_MAGIC_MASK 0xFFFFFF00
#define UVC_NOD_MAGIC_MASK 0x000000FF
#define UVC_MKMAGIC(nod) (UVC_MOD_MAGIC | (nod & UVC_NOD_MAGIC_MASK))
#define GET_MOD(magic) (magic & UVC_MOD_MAGIC_MASK)
#define GET_NOD(magic) (magic & UVC_NOD_MAGIC_MASK)
    int32_t magic;
    int32_t fd;
    int32_t index;
    char name[20];
    void *private_data;

    /* UVC thread Releated */
    pthread_t event_handle_thread;
    bool event_thread_created;
    bool video_thread_created;
    pthread_t video_process_thread;
    pthread_t fw_update_thread;
    pthread_mutex_t mutex;
    sem_t dfu_sem;
    int stop_pipe[2];

    /* UVC Setting */
    SS_UVC_ChnAttr_t ChnAttr;

    /* Input Video Specific */
    void *Input_Device;

    /* UVC Stream Control Specific */
    Stream_Params_t stream_param;
    struct uvc_streaming_control probe;
    struct uvc_streaming_control commit;
    struct uvc_still_image_streaming_control sti_probe;
    struct uvc_still_image_streaming_control sti_commit;

    /* UVC Control Request Specific */
    UVC_Control_t control;
    struct uvc_request_data request_error_code;

    /* UVC Device buffer */
    struct buffer *mem;
    uint32_t allocated_buffers; /* SV_HAL_LOCAL: actual VIDIOC_REQBUFS count. */

    /* UVC Specific flags */
    unsigned char status;
    int32_t active_indicator;

    /* FW update information */
    u_int8_t *fw_buf;
    size_t fw_size;
    size_t fw_size_cur;
    u_int32_t fw_upd_cnt;
    u_int8_t dfu_status;
    #define UVC_DFU_STATE_IDLE      0
    #define UVC_DFU_STATE_INIT      1
    #define UVC_DFU_STATE_DNL       2
    #define UVC_DFU_STATE_DNL_END   3
    #define UVC_DFU_STATE_PROG      4

    int exit_request;

    struct list_head ListHeadRoi;
    pthread_mutex_t ListMutexRoi;
    pthread_mutex_t CaptureMutex;
    pthread_t cap_thread;
    int capture_ret;

} SS_UVC_Device_t;

typedef void* SS_UVC_Handle_h;
#endif //_SS_UVC_DATATYPE_H_
