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

#include <stdlib.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <signal.h>
#include <sys/mman.h>
#include <stdbool.h>
#include <assert.h>
#include <sys/time.h>
#include <stdatomic.h>

#include "ss_uvc.h"
#include "ss_uvc_xu.h"

#define ONLY_ONE_VIDEO  (1)
atomic_uint g_device_count = ATOMIC_VAR_INIT(0);

bool uvc_func_trace = 1;
UVC_DBG_LEVEL_e uvc_debug_level = UVC_DBG_ERR;

#define MAX_THREAD_PRIORITY 99

#define TO_STR_NATIVE(e) #e
#define TO_STR_PROXY(m, e) m(e)
#define MACRO_TO_STRING(e) TO_STR_PROXY(TO_STR_NATIVE, e)
static char *version = MACRO_TO_STRING(DEMO_VERSION);

#define DEVICE_CHECK_INITED(pdev) \
    do{ \
        if (!pdev) \
        { \
           UVC_ERR(pdev, "pdev is NULL"); \
           return -EINVAL; \
        } \
        if (GET_MOD(pdev->magic) != UVC_MOD_MAGIC) \
        { \
            UVC_ERR(pdev,"Please Init UVC Device First: %x\n", GET_MOD(pdev->magic)); \
            return -EINVAL; \
        } \
      }while(0)

#define DOWN() \
    do \
    {\
        pthread_mutex_lock(&pdev->mutex);\
    } while(0)


#define UP() \
    do \
    {\
        pthread_mutex_unlock(&pdev->mutex);\
    } while(0)

static struct uvc_streaming_control
_UVC_Fill_Streaming_Control(SS_UVC_Device_t * pdev,
                struct uvc_streaming_control *ctrl,
                int32_t iframe, int32_t iformat);
static struct uvc_still_image_streaming_control
_UVC_Fill_Still_Image_Streaming_Control(SS_UVC_Device_t * pdev,
                struct uvc_still_image_streaming_control *sti_ctrl);
static void _UVC_StopWakeup_Exit(SS_UVC_Device_t *pdev);

static void _UVC_StopWakeup_Drain(SS_UVC_Device_t *pdev)
{
    char buf[16];

    if (pdev->stop_pipe[0] < 0)
        return;

    while (read(pdev->stop_pipe[0], buf, sizeof(buf)) > 0)
        ;
    return;
}

static int32_t _UVC_StopWakeup_Init(SS_UVC_Device_t *pdev)
{
    int32_t flags = 0;

    pdev->stop_pipe[0] = -1;
    pdev->stop_pipe[1] = -1;

    if (pipe(pdev->stop_pipe) < 0)
    {
        UVC_ERR(pdev, "pipe create failed: %s (%d)", strerror(errno), errno);
        return -errno;
    }

    flags = fcntl(pdev->stop_pipe[0], F_GETFL, 0);
    if (flags < 0 || fcntl(pdev->stop_pipe[0], F_SETFL, flags | O_NONBLOCK) < 0)
    {
        UVC_ERR(pdev, "set stop pipe read end nonblock failed: %s (%d)", strerror(errno), errno);
        _UVC_StopWakeup_Exit(pdev);
        return -errno;
    }

    flags = fcntl(pdev->stop_pipe[1], F_GETFL, 0);
    if (flags < 0 || fcntl(pdev->stop_pipe[1], F_SETFL, flags | O_NONBLOCK) < 0)
    {
        UVC_ERR(pdev, "set stop pipe write end nonblock failed: %s (%d)", strerror(errno), errno);
        _UVC_StopWakeup_Exit(pdev);
        return -errno;
    }

    return SS_UVC_SUCCESS;
}

static void _UVC_StopWakeup_Exit(SS_UVC_Device_t *pdev)
{
    if (pdev->stop_pipe[0] >= 0)
    {
        close(pdev->stop_pipe[0]);
        pdev->stop_pipe[0] = -1;
    }

    if (pdev->stop_pipe[1] >= 0)
    {
        close(pdev->stop_pipe[1]);
        pdev->stop_pipe[1] = -1;
    }
    return;
}

static void _UVC_StopWakeup_Signal(SS_UVC_Device_t *pdev)
{
    char ch = 0;

    if (pdev->stop_pipe[1] < 0)
        return;

    if (write(pdev->stop_pipe[1], &ch, sizeof(ch)) < 0 && errno != EAGAIN)
        UVC_WRN(pdev, "stop wakeup signal failed: %s (%d)", strerror(errno), errno);
    return;
}

static int32_t set_thread_max_priority(pthread_t thread)
{
    struct sched_param param;
    param.sched_priority = MAX_THREAD_PRIORITY;

    if (pthread_setschedparam(thread, SCHED_FIFO, &param) != 0)
    {
        if (pthread_setschedparam(thread, SCHED_RR, &param) != 0)
        {
            printf("Failed to set thread priority, need root privileges.\n");
            return -1;
        }
    }
    return 0;
}

static char *TraceLevel2Str(int level)
{
    switch (level){
    case UVC_DBG_ERR:
       return "error";
    case UVC_DBG_WRN:
       return "warn";
    case UVC_DBG_INFO:
       return "Info";
    case UVC_DBG_DEBUG:
       return "debug";
    case UVC_DBG_TRACE:
       return "trace";
    case UVC_DBG_ALL:
       return "all";
    default:
       return "none";
    }
    return "none";
}

int SS_UVC_SetTraceLevel(int level)
{
    if (level>= UVC_DBG_ERR && level<=UVC_DBG_ALL)
    {
        uvc_debug_level = level;
        printf("UVC Set Trace Level: %s\n", TraceLevel2Str(level));
        return 0;
    }
    return -EINVAL;
}

char* SS_UVC_GetCurrentSpeed(char* cmd, char* buff, int size)
{
    char temp[256];
    FILE* fp = NULL;
    int offset = 0;
    int len;

    fp = popen(cmd, "r");
    if(fp == NULL)
    {
        return NULL;
    }

    while(fgets(temp, sizeof(temp), fp) != NULL)
    {
        len = strlen(temp);
        if(offset + len < size)
        {
            strcpy(buff+offset, temp);
            offset += len;
        }
        else
        {
            buff[offset] = 0;
            break;
        }
    }

    if(fp != NULL)
    {
        pclose(fp);
    }

    return buff;
}

static inline uint32_t UVC_GetTime(void)
{
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return 1000000 * (t1.tv_sec) + (t1.tv_nsec) / 1000;
}

static inline void trace_time(char *str)
{
    static uint32_t pre, cur;

    cur = UVC_GetTime();

    if (!pre)
        pre = cur;

    printf("[UVC Trace: %s] pre: %u ms, cur: %u ms, total: %u ms\n", str, pre, cur, cur - pre);

    pre = cur;
    return;
}
#if 0
static inline void _uvc_test(void)
{
    int32_t s32Ret;
    int32_t buftype = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    int32_t fd     = pdev->fd;
    struct v4l2_buffer ubuf;

    ubuf.type   = buftype;
    ubuf.memory = V4L2_MEMORY_MMAP;
    s32Ret = ioctl(fd, VIDIOC_DQBUF, &ubuf);
    if (s32Ret < 0)
        UVC_WRN(pdev,"VIDIOC_DQBUF Fail s32Ret: %d",s32Ret);
}
#endif
static int32_t _UVC_FillBuffer(SS_UVC_Device_t * pdev, struct buffer *mem, UVC_IO_MODE_e io_mode)
{
    SS_UVC_BufInfo_t BufInfo;
    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;

    /* only wait half frame to ensure userptr mode's max latency is one frame */
    if(false==UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON))
        return -1;

    memset(&BufInfo,0x00,sizeof(SS_UVC_BufInfo_t));
    BufInfo.is_tail = true;
    BufInfo.ir_status = false;

    if(true==UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON)){
        if(UVC_MEMORY_MMAP==io_mode){
            if(IS_NULL(fops.m.UVC_DevFillBuffer))
                return -1;
            BufInfo.b.buf = mem->mmap;
            /* Fill BUF,set param if successfully */
            if(0 <= fops.m.UVC_DevFillBuffer(pdev, &BufInfo)){
                mem->is_tail = BufInfo.is_tail;
                mem->ir_status = BufInfo.ir_status;
                mem->buf.bytesused = BufInfo.length;
                if (BufInfo.is_keyframe) {
                    mem->buf.flags |= V4L2_BUF_FLAG_KEYFRAME;
                } else {
                    mem->buf.flags &= ~(V4L2_BUF_FLAG_KEYFRAME);
                }
            } else {
                usleep(1000);
                return -EBUSY;
            }
        } else
        if(UVC_MEMORY_USERPTR==io_mode){
            if(IS_NULL(fops.u.UVC_DevFillBuffer))
                return -1;
            /* Fill BUF,set param if successfully */
            if(0 <= (fops.u.UVC_DevFillBuffer(pdev, &BufInfo))){

                mem->is_tail = BufInfo.is_tail;
                mem->ir_status = BufInfo.ir_status;
                mem->buf.bytesused = BufInfo.length;
                *mem->userptr = BufInfo.b.start;
                mem->handle = BufInfo.b.handle;
                if (BufInfo.is_keyframe) {
                    mem->buf.flags |= V4L2_BUF_FLAG_KEYFRAME;
                } else {
                    mem->buf.flags &= ~(V4L2_BUF_FLAG_KEYFRAME);
                }
            } else {
                usleep(1000);
                return -EBUSY;
            }
        }
    } else {
        UVC_WRN(pdev,"Input device is no ready");
        return -1;
    }

    /* check format */
    if(mem->buf.bytesused > mem->length){
        UVC_WRN(pdev,"bytesused[%d] is bigger than buf length[%d] ,Drop it", mem->buf.bytesused, mem->length);
         return -EBUSY;
    }
    return mem->buf.bytesused;
}

static inline int8_t _UVC_Get_User_Buf_Count(SS_UVC_Device_t * pdev, buffer_status_e status)
{
    if(NULL == pdev->mem)
        return 0;

    int8_t  i ,count = 0;
    SS_UVC_Setting_t set = pdev->ChnAttr.setting;

    for(i = 0; i < pdev->allocated_buffers; i++) {
        if(pdev->mem[i].status == status) {
            count++;
        }
    }
    return count;
}

static int _UVC_FinishBuf(SS_UVC_Device_t * pdev, struct buffer *mem)
{
    int32_t s32Ret = SS_UVC_SUCCESS;
    SS_UVC_Setting_t set = pdev->ChnAttr.setting;
    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;
    SS_UVC_BufInfo_t bufInfo;

    if (set.io_mode == UVC_MEMORY_USERPTR && mem->handle)
    {
        bufInfo.b.start = *mem->userptr;
        bufInfo.b.handle = mem->handle;
        s32Ret = fops.u.UVC_DevFinishBuffer(pdev, &bufInfo);
        if (s32Ret)
        {
            UVC_ERR(pdev, "Fail %d", s32Ret);
        }
        *mem->userptr = 0;
        mem->handle = 0;
    }
    mem->status = BUFFER_DEQUEUE;
    return s32Ret;
}

static int8_t _UVC_QBuf(SS_UVC_Device_t * pdev, struct buffer *mem, bool sti)
{
    int32_t s32Ret;
    int32_t fd     = pdev->fd;
    SS_UVC_Setting_t set = pdev->ChnAttr.setting;

    assert(mem);

    if(mem->status != BUFFER_DEQUEUE)
         return -EINVAL;

    mem->status = BUFFER_FILLING;

    s32Ret = _UVC_FillBuffer(pdev, mem, set.io_mode);
    if( s32Ret <= 0 ) {
        goto fail;
    }

    /* if dev is already streamoff ,return -1 */
    if(false==UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON))
    {
        s32Ret = -EBUSY;
        goto fail;
    }

    if(!mem->is_tail)
        mem->buf.reserved = UVC_BUFFER_FLAGS_FRAME_NOEND;

    if(mem->ir_status)
        mem->buf.reserved |= UVC_BUFFER_FLAGS_IR_ON;

    if (sti)
        mem->buf.reserved |= UVC_BUFFER_FLAGS_STILL_IMAGE;

    s32Ret = ioctl(fd, VIDIOC_QBUF, &(mem->buf));
    if (s32Ret < 0) {
        UVC_WRN(pdev,"Unable to queue buffer: %s (%d).",
                strerror(errno), errno);
        goto fail;
    }
    mem->status = BUFFER_QUEUE;
    UVC_TRACE(pdev,"Qbuf Success, buf index %d buflen %d",mem->buf.index, mem->buf.bytesused);
    return 0;

fail:
    _UVC_FinishBuf(pdev, mem);
    return s32Ret;
}

/* flags: 0 from v4l2 device , 1 from from user buf */
static struct buffer *_UVC_DQBuf(SS_UVC_Device_t * pdev, bool flags)
{
    int32_t s32Ret;
    SS_UVC_Setting_t set = pdev->ChnAttr.setting;
    struct buffer *mem = NULL;

    if(NULL == pdev || NULL == pdev->mem)
        return NULL;

    if (!flags) {
        int32_t buftype = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        int32_t fd     = pdev->fd;
        struct v4l2_buffer ubuf;

        CLEAR(ubuf);
        ubuf.type   = buftype;
        if(UVC_MEMORY_MMAP == set.io_mode)
            ubuf.memory = V4L2_MEMORY_MMAP;
        else if(UVC_MEMORY_USERPTR == set.io_mode)
            ubuf.memory = V4L2_MEMORY_USERPTR;

        s32Ret = ioctl(fd, VIDIOC_DQBUF, &ubuf);
        if (s32Ret < 0) {
            UVC_WRN(pdev,"VIDIOC_DQBUF Fail s32Ret: %d ",s32Ret);
            return NULL;
        }
        UVC_TRACE(pdev,"dqbuf successfully index: %d", ubuf.index);
        if (ubuf.index >= pdev->allocated_buffers) { return NULL; }
        mem = &(pdev->mem[ubuf.index]);
        mem->buf = ubuf;
        _UVC_FinishBuf(pdev, mem);
    } else {
        int32_t i;

        for(i = 0; i < pdev->allocated_buffers; i++) {
            if(pdev->mem[i].status == BUFFER_DEQUEUE) {
                mem = &pdev->mem[i];
                return mem;
            }
        }
        return NULL;
    }
    return mem;
}

static int8_t _UVC_Video_QBuf(SS_UVC_Device_t * pdev)
{
    uint32_t i, s32Ret = SS_UVC_SUCCESS;
    SS_UVC_Setting_t set = pdev->ChnAttr.setting;
    struct buffer *mem = NULL;

    if(false==UVC_GET_STATUS(pdev->status, UVC_DEVICE_REQBUFS))
    {
        usleep(1000);
        return -EBUSY;
    }

    DOWN();
    for (i = 0; i < pdev->allocated_buffers; ++i) {
        mem = _UVC_DQBuf(pdev, 1);
        if(NULL == mem)
        {
            s32Ret = -ENOMEM;
            continue;
        }

        s32Ret = _UVC_QBuf(pdev, mem, false);
    }
    UP();

    return s32Ret;
}

/* SV_HAL_LOCAL: track actual buffer count, partial maps, and retryable cleanup. */
static int8_t _UVC_Video_ReqBufs(SS_UVC_Device_t *pdev, int32_t allocate)
{
    struct v4l2_requestbuffers request;
    memset(&request, 0, sizeof(request));
    request.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    request.memory = V4L2_MEMORY_MMAP;
    if (pdev->ChnAttr.setting.io_mode != UVC_MEMORY_MMAP) { return -EINVAL; }
    if (!allocate) {
        for (uint32_t i = 0; i < pdev->allocated_buffers; ++i) {
            if (pdev->mem[i].mmap && pdev->mem[i].length) {
                if (munmap(pdev->mem[i].mmap, pdev->mem[i].length) < 0) { return -EIO; }
                pdev->mem[i].mmap = NULL;
                pdev->mem[i].length = 0;
            }
        }
        if (UVC_GET_STATUS(pdev->status, UVC_DEVICE_REQBUFS)) {
            if (ioctl(pdev->fd, VIDIOC_REQBUFS, &request) < 0) { return -EIO; }
        }
        free(pdev->mem);
        pdev->mem = NULL;
        pdev->allocated_buffers = 0;
        UVC_UNSET_STATUS(pdev->status, UVC_DEVICE_REQBUFS);
        return 0;
    }
    if (pdev->mem || UVC_GET_STATUS(pdev->status, UVC_DEVICE_REQBUFS)) { return -EBUSY; }
    request.count = pdev->ChnAttr.setting.nbuf;
    if (ioctl(pdev->fd, VIDIOC_REQBUFS, &request) < 0) { return -EIO; }
    UVC_SET_STATUS(pdev->status, UVC_DEVICE_REQBUFS);
    if (request.count < 2) { _UVC_Video_ReqBufs(pdev, 0); return -ENOMEM; }
    pdev->mem = calloc(request.count, sizeof(*pdev->mem));
    if (!pdev->mem) { _UVC_Video_ReqBufs(pdev, 0); return -ENOMEM; }
    pdev->allocated_buffers = request.count;
    for (uint32_t i = 0; i < request.count; ++i) {
        struct buffer *buffer = &pdev->mem[i];
        buffer->buf.type = request.type;
        buffer->buf.memory = request.memory;
        buffer->buf.index = i;
        buffer->status = BUFFER_DEQUEUE;
        if (ioctl(pdev->fd, VIDIOC_QUERYBUF, &buffer->buf) < 0) {
            _UVC_Video_ReqBufs(pdev, 0); return -EIO;
        }
        void *mapped = mmap(NULL, buffer->buf.length, PROT_READ | PROT_WRITE,
                            MAP_SHARED, pdev->fd, buffer->buf.m.offset);
        if (mapped == MAP_FAILED) { _UVC_Video_ReqBufs(pdev, 0); return -EIO; }
        buffer->mmap = mapped;
        buffer->length = buffer->buf.length;
    }
    return 0;
}

/* SV_HAL_LOCAL: failures and driver-adjusted formats must not become success. */
static int8_t _UVC_SetFormat(SS_UVC_Device_t *pdev, int32_t fd)
{
    struct v4l2_format format;
    memset(&format, 0, sizeof(format));
    format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    format.fmt.pix.pixelformat = pdev->stream_param.fcc;
    format.fmt.pix.width = pdev->stream_param.width;
    format.fmt.pix.height = pdev->stream_param.height;
    format.fmt.pix.sizeimage = pdev->stream_param.maxframesize;
    if (ioctl(fd, VIDIOC_S_FMT, &format) < 0) { return -EIO; }
    if (ioctl(fd, VIDIOC_G_FMT, &format) < 0) { return -EIO; }
    if (format.fmt.pix.pixelformat != pdev->stream_param.fcc ||
        format.fmt.pix.width != pdev->stream_param.width ||
        format.fmt.pix.height != pdev->stream_param.height) { return -EINVAL; }
    return 0;
}

static int8_t _UVC_Video_Stream_on_off(SS_UVC_Device_t * pdev, int32_t fd,int32_t enable)
{
    int32_t buftype = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    int32_t s32Ret = SS_UVC_SUCCESS;

    if (!enable) {
        if(false==UVC_GET_STATUS(pdev->status,UVC_DEVICE_STREAMON)) {
#ifndef UVC_USE_MAXSZ_BUF
            if (pdev->mem || UVC_GET_STATUS(pdev->status, UVC_DEVICE_REQBUFS)) { s32Ret = _UVC_Video_ReqBufs(pdev, 0); }
#endif
            goto done;
        }
        else{
           s32Ret = ioctl(fd, VIDIOC_STREAMOFF, &buftype);
           if (s32Ret < 0){
               UVC_ERR(pdev,"VIDIOC_STREAMOFF failed: %s (%d).",
                    strerror(errno), errno);
               goto done;
           }
           UVC_UNSET_STATUS(pdev->status, UVC_DEVICE_STREAMON);
#ifndef UVC_USE_MAXSZ_BUF
           s32Ret = _UVC_Video_ReqBufs(pdev, 0);
#else
           for (int32_t i = 0; i < pdev->allocated_buffers; ++i)
           {
               _UVC_FinishBuf(pdev, &mem[i]);
           }
#endif
        }
        printf("UVC: Stop video stream Successfully.\n");
    } else {
        if(true==UVC_GET_STATUS(pdev->status,UVC_DEVICE_STREAMON))
           goto done;
        else{
            s32Ret = _UVC_SetFormat(pdev, fd);
            if (s32Ret < 0) { goto done; }
#ifndef UVC_USE_MAXSZ_BUF
            /* Request UVC buffers & mmap. */
            s32Ret = _UVC_Video_ReqBufs(pdev, 1);
            if (s32Ret < 0)
                goto done;
#endif
           /* And now Stream On the V4l2 Device */
           s32Ret = ioctl(fd, VIDIOC_STREAMON, &buftype);
           if (s32Ret < 0) {
               UVC_ERR(pdev,"Unable to start streaming %s (%d).",
                       strerror(errno), errno);
               goto done;
           }
           UVC_SET_STATUS(pdev->status,UVC_DEVICE_STREAMON);
        }
        printf("UVC: Start video stream Successfully.\n");
    }

done:
    return s32Ret;
}

static void _UVC_SYS_Exit(SS_UVC_Device_t * pdev)
{
    UVC_INFO(pdev,"");

    int32_t s32Ret = -1;
    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;

    if(IS_NULL(fops.UVC_Inputdev_Deinit))
        return;

    if(true==UVC_GET_STATUS(pdev->status,UVC_INTDEV_INITIAL) )
    {
       s32Ret = fops.UVC_Inputdev_Deinit(pdev);
       if(0>s32Ret)
           return;
       UVC_UNSET_STATUS(pdev->status, UVC_INTDEV_INITIAL);
    }
    return;
}

static void _UVC_StopCapture(SS_UVC_Device_t * pdev)
{
    UVC_INFO(pdev,"");

    int32_t s32Ret = -1;
    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;
    if(IS_NULL(fops.UVC_StopCapture))
        return;

/* Stream Off the V4l2 Device */
    // USB teardown failure must not skip App/encoder cleanup on physical disconnect.
    const int32_t usb_result = _UVC_Video_Stream_on_off(pdev, pdev->fd, 0);

/* Stop Input streaming... */
    if(true==UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON))
    {
        s32Ret = fops.UVC_StopCapture(pdev);
        if(0 > s32Ret)
        {
            UVC_ERR(pdev,"Failed to Stop Stream, s32Ret: %d", s32Ret);
            return;
        }
        UVC_UNSET_STATUS(pdev->status, UVC_INTDEV_STREAMON);
    }
    if (usb_result < 0) { UVC_ERR(pdev, "USB stop incomplete: %d", usb_result); }
    return;
}

static int8_t _UVC_SYS_Init(SS_UVC_Device_t * pdev)
{
    int32_t s32Ret = -1;

    UVC_INFO(pdev,"%s\n", version);

    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;
    if(IS_NULL(fops.UVC_Inputdev_Init))
        return -EINVAL;

    if(false==UVC_GET_STATUS(pdev->status,UVC_INTDEV_INITIAL))
    {
        s32Ret = fops.UVC_Inputdev_Init(pdev);
        if(s32Ret < 0)
            return -EINVAL;
        UVC_SET_STATUS(pdev->status,UVC_INTDEV_INITIAL);
    }
    return SS_UVC_SUCCESS;
}

/*
 * device start streaming -->
 *   request buf -->
 *       uvc streamon -->
 */
// SV_HAL_LOCAL: honor App completion before enabling USB; never fake a running stream.
static int8_t _UVC_StartCapture(SS_UVC_Device_t *pdev)
{
    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;
    if (!fops.UVC_StartCapture || !fops.UVC_StopCapture) { return -EINVAL; }
    _UVC_StopCapture(pdev);
    if (UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON) ||
        UVC_GET_STATUS(pdev->status, UVC_DEVICE_STREAMON)) { return -EBUSY; }
    int32_t result = fops.UVC_StartCapture(pdev, pdev->stream_param);
    if (result < 0) { return result; }
    UVC_SET_STATUS(pdev->status, UVC_INTDEV_STREAMON);
    pdev->active_indicator = 3;
    result = _UVC_Video_Stream_on_off(pdev, pdev->fd, 1);
    if (result < 0) { _UVC_StopCapture(pdev); }
    return result;
}

static void _UVC_ForceIdr(SS_UVC_Device_t * pdev)
{
    SS_UVC_OPS_t fops = pdev->ChnAttr.fops;

    if(IS_NULL(fops.UVC_ForceIdr))
        return;

    fops.UVC_ForceIdr(pdev);
    return;
}

/* SV_HAL_LOCAL: bounded SET setup/DATA pairing; never execute a SET at setup. */
static int8_t _UVC_Events_Process_Control(SS_UVC_Device_t *pdev, uint8_t request,
    uint8_t selector, uint8_t entity, uint32_t length, struct uvc_request_data *response)
{
    pdev->control.pending_set = 0;
    if (entity == 0 && selector == UVC_VC_REQUEST_ERROR_CODE_CONTROL && request == UVC_GET_CUR) {
        response->length = 1;
        response->data[0] = pdev->request_error_code.data[0];
        return 0;
    }
    uint32_t size = length;
    if (length > sizeof(response->data) || !pdev->ChnAttr.fops.UVC_Control ||
        pdev->ChnAttr.fops.UVC_Control(pdev, entity, selector, request, response->data, &size, 0) != 0 ||
        size > sizeof(response->data)) {
        response->length = -EL2HLT;
        pdev->request_error_code.data[0] = 0x07;
        pdev->request_error_code.length = 1;
        return -EINVAL;
    }
    response->length = size;
    if (request == UVC_SET_CUR) {
        pdev->control.entity = entity;
        pdev->control.control = selector;
        pdev->control.length = size;
        pdev->control.pending_set = 1;
    }
    return 0;
}

static int8_t _UVC_Events_Process_Streaming(SS_UVC_Device_t *pdev,uint8_t req, uint8_t cs,
                                            struct uvc_request_data *resp)
{
    struct uvc_streaming_control *ctrl;
    struct uvc_still_image_streaming_control *sti_ctrl;
    /* SV_HAL_LOCAL: still capture is outside this video-only implementation. */
    if (cs != UVC_VS_PROBE_CONTROL && cs != UVC_VS_COMMIT_CONTROL) {
        resp->length = -EL2HLT;
        return -EINVAL;
    }

    if (cs == UVC_VS_PROBE_CONTROL || cs == UVC_VS_COMMIT_CONTROL)
    {
        ctrl = (struct uvc_streaming_control *)&resp->data;
        resp->length = sizeof *ctrl;
    } else
    if (cs == UVC_VS_STILL_PROBE_CONTROL || cs == UVC_VS_STILL_COMMIT_CONTROL)
    {
        sti_ctrl = (struct uvc_still_image_streaming_control *)&resp->data;
        resp->length = sizeof *sti_ctrl;
    } else
    if (cs == UVC_VS_STILL_IMAGE_TRIGGER_CONTROL)
    {
        resp->length = 1;
    } else {
        return resp->length = -EL2HLT;
    }

    switch (req) {
    case UVC_SET_CUR:
        if (pdev->control.length != 26 && pdev->control.length != sizeof(struct uvc_streaming_control)) {
            resp->length = -EL2HLT; return -EINVAL;
        }
        pdev->control.control = cs;
        pdev->control.pending_set = 1;
        resp->length = pdev->control.length;
        break;

    case UVC_GET_MIN:
    case UVC_GET_MAX:
    case UVC_GET_DEF:
    case UVC_GET_CUR:
        switch (cs) {
        case UVC_VS_PROBE_CONTROL:
            memcpy(ctrl, &pdev->probe, sizeof *ctrl);
            break;
        case UVC_VS_COMMIT_CONTROL:
            memcpy(ctrl, &pdev->commit, sizeof *ctrl);
            break;
        case UVC_VS_STILL_PROBE_CONTROL:
            memcpy(sti_ctrl, &pdev->sti_probe, sizeof *sti_ctrl);
            break;
        case UVC_VS_STILL_COMMIT_CONTROL:
            memcpy(sti_ctrl, &pdev->sti_commit, sizeof *sti_ctrl);
            break;
        default:
            return resp->length = -EL2HLT;
        }
        break;

    case UVC_GET_RES:
        CLEAR(ctrl);
        break;

    case UVC_GET_LEN:
        switch (cs)
        {
        case UVC_VS_PROBE_CONTROL:
        case UVC_VS_COMMIT_CONTROL:
            resp->data[0] = sizeof(struct uvc_streaming_control);
            resp->data[1] = 0;
            resp->length = 2;
            break;
        case UVC_VS_STILL_PROBE_CONTROL:
        case UVC_VS_STILL_COMMIT_CONTROL:
            resp->data[0] = sizeof(struct uvc_still_image_streaming_control);
            resp->length = 1;
            break;
        default:
            return resp->length = -EL2HLT;
        }
        break;

    case UVC_GET_INFO:
        resp->data[0] = 0x03;
        resp->length = 1;
        break;
    }
    return SS_UVC_SUCCESS;
}

/* ctrl request:
 * wValue: the wValue field contains the Control Selector (CS) in the high byte
 * wIndex: high byte for entity or zero,low byte for endpoint or interface
 *
 * */
static int8_t _UVC_Events_Process_Class(SS_UVC_Device_t *pdev,struct usb_ctrlrequest *ctrl,
                                        struct uvc_request_data *resp)
{
    SS_UVC_Setting_t setting = pdev->ChnAttr.setting;

    if ((ctrl->bRequestType & USB_RECIP_MASK) != USB_RECIP_INTERFACE)
        return -EINVAL;
    /* Reject malformed/different-interface controls before keeping any SET state. */
    const unsigned int interface = ctrl->wIndex & 0xff;
    if ((interface != setting.c_intf && interface != setting.s_intf) ||
        (ctrl->wValue & 0xff) ||
        ((ctrl->bRequest == UVC_SET_CUR) == !!(ctrl->bRequestType & USB_DIR_IN))) { return -EINVAL; }

    if (!setting.c_intf && !setting.s_intf)
    {
        pdev->control.ctype = (ctrl->wIndex & 0xff)%2;;
    } else
    {
        if ((ctrl->wIndex & 0xff) == setting.c_intf)
        {
           pdev->control.ctype = UVC_CONTROL_INTERFACE;
        } else
        {
           pdev->control.ctype = UVC_STREAMING_INTERFACE;
        }
    }

    UVC_SET_STATUS(pdev->status,UVC_DEVICE_ENUMURATED);
    switch (pdev->control.ctype) {
    case UVC_CONTROL_INTERFACE:
    UVC_INFO(pdev,"bRequest %x wValue %x wIndex %x wLength %x ",
                    ctrl->bRequest,ctrl->wValue >> 8,ctrl->wIndex >> 8,ctrl->wLength);
        _UVC_Events_Process_Control(pdev,
                        ctrl->bRequest,     // req
                        ctrl->wValue >> 8,  // CS
                        ctrl->wIndex >> 8,  // entity_id
                        ctrl->wLength,      // Length.
                        resp);              // resp.
        break;

    case UVC_STREAMING_INTERFACE:
    UVC_INFO(pdev,"bRequest %x wValue %x wIndex %x wLength %x ",
                    ctrl->bRequest,ctrl->wValue >> 8,ctrl->wIndex >> 8,ctrl->wLength);
        pdev->control.length = ctrl->wLength;
        _UVC_Events_Process_Streaming(pdev,
                        ctrl->bRequest,
                        ctrl->wValue >> 8, resp);
        break;

    default:
        break;
    }
    return SS_UVC_SUCCESS;
}

static int8_t _UVC_Events_Process_Standard(SS_UVC_Device_t *pdev, struct usb_ctrlrequest *ctrl,
                                           struct uvc_request_data *resp)
{
    (void)ctrl;
    (void)resp;
    return SS_UVC_SUCCESS;
}

static int8_t _UVC_Events_Process_Setup(SS_UVC_Device_t * pdev, struct usb_ctrlrequest *ctrl,
                                        struct uvc_request_data *resp)
{
    UVC_INFO(pdev,"( bRequestType %02x bRequest %02x wValue %04x wIndex %04x wLength %04x )",
                  ctrl->bRequestType, ctrl->bRequest,ctrl->wValue, ctrl->wIndex, ctrl->wLength);

    pdev->control.pending_set = 0;
    switch (ctrl->bRequestType & USB_TYPE_MASK) {
    case USB_TYPE_STANDARD:
        _UVC_Events_Process_Standard(pdev, ctrl, resp);
        break;

    case USB_TYPE_CLASS:
        _UVC_Events_Process_Class(pdev, ctrl, resp);
        break;

    default:
        break;
    }
    return SS_UVC_SUCCESS;
}

// process PU, CT, XU job.
/* SV_HAL_LOCAL: validate bounded Probe/Commit data; reject unsupported still controls. */
static int8_t _UVC_Events_Process_Data(SS_UVC_Device_t *pdev, struct uvc_request_data *data)
{
    if (pdev->control.ctype == UVC_CONTROL_INTERFACE) {
        const int pending = pdev->control.pending_set;
        pdev->control.pending_set = 0;
        if (!pending || data->length < 0 || data->length != pdev->control.length ||
            data->length > sizeof(data->data) || !pdev->ChnAttr.fops.UVC_Control) { return -EINVAL; }
        uint32_t length = data->length;
        const int result = pdev->ChnAttr.fops.UVC_Control(pdev, pdev->control.entity,
            pdev->control.control, UVC_SET_CUR, data->data, &length, 1);
        pdev->request_error_code.data[0] = result == 0 ? 0 : 0x04;
        pdev->request_error_code.length = 1;
        return result == 0 ? 0 : -EINVAL;
    }
    if (pdev->control.ctype != UVC_STREAMING_INTERFACE) { return -EINVAL; }
    const int pending = pdev->control.pending_set;
    pdev->control.pending_set = 0;
    if (!pending || data->length < 0 || data->length != pdev->control.length) { return -EINVAL; }
    if (pdev->control.control != UVC_VS_PROBE_CONTROL &&
        pdev->control.control != UVC_VS_COMMIT_CONTROL) { return -EINVAL; }
    /* Accept UVC 1.0 (26 bytes) and UVC 1.1 (34 bytes), never read an absent suffix. */
    if (data->length != 26 && data->length != sizeof(struct uvc_streaming_control)) { return -EINVAL; }
    struct uvc_streaming_control control;
    memset(&control, 0, sizeof(control));
    memcpy(&control, data->data, data->length);
    struct uvc_streaming_control accepted = _UVC_Fill_Streaming_Control(pdev, &control, 0, 0);
    if (!accepted.bFormatIndex || !accepted.bFrameIndex) { return -EINVAL; }
    if (pdev->control.control == UVC_VS_PROBE_CONTROL) { pdev->probe = accepted; }
    else { pdev->commit = accepted; }
    return 0;
}

static int8_t _UVC_Events_Process(SS_UVC_Device_t * pdev)
{
    struct v4l2_event v4l2_event;
    struct uvc_event *uvc_event = (struct uvc_event *)&v4l2_event.u.data;
    struct uvc_request_data resp;
    int32_t fd = pdev->fd;
    int32_t s32Ret;

    s32Ret= ioctl(fd, VIDIOC_DQEVENT, &v4l2_event);
    if (s32Ret< 0) {
        UVC_ERR(pdev,"VIDIOC_DQEVENT failed: %s (%d)", strerror(errno),
            errno);
        return s32Ret;
    }

    memset(&resp, 0, sizeof resp);
    resp.length = -EL2HLT;

    switch (v4l2_event.type) {
    case UVC_EVENT_CONNECT:
        pdev->exit_request = 0;
        UVC_INFO(pdev,"Possible USB  requested from "
                        "Host, seen via UVC_EVENT_CONNECT");
        return SS_UVC_SUCCESS;

    case UVC_EVENT_DISCONNECT:
        pdev->control.pending_set = 0;
        if (pdev->ChnAttr.fops.UVC_ControlDisconnect) { pdev->ChnAttr.fops.UVC_ControlDisconnect(pdev); }
        pdev->exit_request = 1;
        DOWN();
        _UVC_StopCapture(pdev);
        UP();
        UVC_INFO(pdev,"Possible USB shutdown requested from "
                "Host, seen via UVC_EVENT_DISCONNECT");
        return SS_UVC_SUCCESS;

    case UVC_EVENT_SETUP:
        _UVC_Events_Process_Setup(pdev, &uvc_event->req, &resp);
        break;

    case UVC_EVENT_DATA:
        s32Ret= _UVC_Events_Process_Data(pdev, &uvc_event->data);
        if (s32Ret< 0)
        {
            resp.length = -1;
        }
        else
        {
            resp.length = 0;
        }
        break;

    case UVC_EVENT_STREAMON:
        /* Only Isoc mode can be here */
        UVC_TRACE(pdev,"streamon");
        DOWN();
        s32Ret = _UVC_StartCapture(pdev);
        UP();
        if (s32Ret < 0) {
            // Abort the pending host request instead of reporting a usable empty stream.
            resp.length = -EL2HLT;
            ioctl(fd, UVCIOC_SEND_RESPONSE, &resp);
        }
        return s32Ret;

    case UVC_EVENT_STREAMOFF:
        /* Stop Input streaming... */
        UVC_TRACE(pdev,"streamff");
        DOWN();
        _UVC_StopCapture(pdev);
        UP();
        return SS_UVC_SUCCESS;

    case UVC_EVENT_FORCEIDR:
        DOWN();
        _UVC_ForceIdr(pdev);
        UP();
        return SS_UVC_SUCCESS;
    }

    s32Ret= ioctl(fd, UVCIOC_SEND_RESPONSE, &resp);
    if (s32Ret< 0) {
        UVC_ERR(pdev,"UVCIOC_S_EVENT failed: %s (%d)", strerror(errno),errno);
        return s32Ret;
    }

    return SS_UVC_SUCCESS;
}

static int8_t _UVC_Video_Process(SS_UVC_Device_t * pdev)
{
    int32_t s32Ret = SS_UVC_SUCCESS;
    struct buffer *mem = NULL;

    /*
     * Return immediately if UVC video output device has not started
     * streaming yet.
     */

    if(false==UVC_INPUT_ISENABLE(pdev->status)  ||
       false==UVC_OUTPUT_ISENABLE(pdev->status))
    {
        usleep(1000);
        return -1;
    }

    DOWN();
    //usleep(30*1000);
    mem = _UVC_DQBuf(pdev, 0);
    if(NULL == mem)
    {
         s32Ret = -1;
    }

    if(SS_UVC_SUCCESS == s32Ret)
    {
         s32Ret = _UVC_QBuf(pdev, mem, false);
    }
    UP();
    return s32Ret;
}

int8_t UVC_Get_Usb_Speed(void)
{
    int8_t usb_speed = USB_SPEED_UNKNOWN;
    /* get dwc3 current_speed: usb3.0:super-speed usb2.0:high-speed */
    char speedName[100]={0};

    if(!access(DWC3_DIR"/current_speed", 0))
    {
        SS_UVC_GetCurrentSpeed("cat "DWC3_DIR"/current_speed", speedName, sizeof(speedName));
        if(0 == strncmp("super-speed", speedName, 11))
        {
            usb_speed = USB_SPEED_SUPER;
        }
        else if(0 == strncmp("high-speed", speedName, 10))
        {
            usb_speed = USB_SPEED_HIGH;
        }
    }
    else if(!access(MSB250X_DIR"/current_speed", 0))
    {
        SS_UVC_GetCurrentSpeed("cat "MSB250X_DIR"/current_speed", speedName, sizeof(speedName));
        if(0 == strncmp("high-speed", speedName, 10))
        {
            usb_speed = USB_SPEED_HIGH;
        }
    }
    return usb_speed;
}

static uint32_t calculate_payloadsize(SS_UVC_Device_t * pdev,
                const struct uvc_format_info *format,
                uint32_t maxFrameSize, uint32_t frameInterval)
{
    uint32_t MaxPayloadTransferSize;
    uint32_t calculate_payloadsize;

    int8_t bSuperSpeed = UVC_Get_Usb_Speed();

    if(bSuperSpeed == USB_SPEED_SUPER)
    {
        MaxPayloadTransferSize = pdev->ChnAttr.setting.maxpacket * (pdev->ChnAttr.setting.mult + 1) * (pdev->ChnAttr.setting.burst + 1);
    }
    else
    {
        MaxPayloadTransferSize = pdev->ChnAttr.setting.maxpacket * (pdev->ChnAttr.setting.mult + 1);
    }

    /* reserve some packet for uvc_header(12 bytes) */
    calculate_payloadsize = (maxFrameSize * FrameInterval2FrameRate(frameInterval) / 8000) + 1;

    /* payload adjust to maxpayload */
    if(calculate_payloadsize > MaxPayloadTransferSize)
    {
        calculate_payloadsize = MaxPayloadTransferSize;
        if((V4L2_PIX_FMT_YUYV == format->fcc) || (V4L2_PIX_FMT_NV12 == format->fcc) || (V4L2_PIX_FMT_GREY == format->fcc))
            UVC_WRN(pdev,"Payload is not enough, frameate can't reach %dfps", FrameInterval2FrameRate(frameInterval));
    }

    // if (pdev->ChnAttr.setting.mode == USB_ISOC_MODE && bSuperSpeed != true && g_device_count != ONLY_ONE_VIDEO)
    // {
    //     /* set different maxpaysize base on number of videos */
    //    calculate_payloadsize = calculate_payloadsize <= 2048 ? calculate_payloadsize:2048;
    // }

    return calculate_payloadsize;
}

static struct uvc_still_image_streaming_control
_UVC_Fill_Still_Image_Streaming_Control(SS_UVC_Device_t * pdev, struct uvc_still_image_streaming_control *sti_ctrl)
{
    int32_t nframes = 0, iformat = 0, iframe = 0;
    const struct uvc_format_info *format = NULL;
    const struct uvc_frame_info *frame = NULL;
    struct uvc_still_image_streaming_control ctrl;
    uint32_t format_array_size = ARRAY_SIZE(uvc_still_formats);

    memset(&ctrl, 0, sizeof ctrl);
    /* Get Stream iFormat */
    if (NULL!=sti_ctrl)
        iformat = clamp((uint32_t)sti_ctrl->bFormatIndex, 1U, format_array_size) - 1;

    if (iformat >= format_array_size){
        UVC_ERR(pdev,"No Support Format");
        return ctrl;
    }
    format = &uvc_still_formats[iformat];

    /* Get Stream iFrame */
    nframes = 0;
    while (format->frames[nframes].width != 0)
        ++nframes;

    if (NULL!=sti_ctrl) {
        iframe = clamp((uint32_t)sti_ctrl->bFrameIndex, 1U, nframes) - 1;
    }

    if (iframe >= (int)nframes){
        UVC_ERR(pdev,"No Support Frame");
        return ctrl;
    }
    frame = &format->frames[iframe];

    /* Commit the Ctrl data */
    ctrl.bFormatIndex = iformat + 1;
    ctrl.bFrameIndex = iframe + 1;
    ctrl.bCompressionIndex = 3;

#ifndef UVC_USE_MAXSZ_BUF
    switch (format->fcc) {
    case V4L2_PIX_FMT_YUYV:
        ctrl.dwMaxVideoFrameSize = frame->width*frame->height * 2.0;
        break;
    case V4L2_PIX_FMT_NV12:
        ctrl.dwMaxVideoFrameSize = frame->width*frame->height * 1.5;
        break;
    case V4L2_PIX_FMT_GREY:
        ctrl.dwMaxVideoFrameSize = frame->width*frame->height * 1.0;
        break;
    case V4L2_PIX_FMT_MJPEG:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height*2.0)/2;
        break;
    case V4L2_PIX_FMT_H264:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height*2.0)/2;
        break;
    case V4L2_PIX_FMT_H265:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height *2.0)/2;
        break;
    case V4L2_PIX_FMT_AV01:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height *2.0)/10;
        break;
    }
#else
    ctrl.dwMaxVideoFrameSize = (1920 * 1080 * 2.0);
#endif
    ctrl.dwMaxPayloadTransferSize = pdev->commit.dwMaxPayloadTransferSize;

    ctrl.dwMaxPayloadTransferSize =
            calculate_payloadsize(pdev, format, ctrl.dwMaxVideoFrameSize, 333333);
    ctrl.dwMaxVideoFrameSize = 1000;
    return ctrl;
}

/* when uvc_streaming_control is no NULL ,use c for ctrl setting
 *   iframe   : 0 - max
 *   ifrormat : 0 - max
 * */
static struct uvc_streaming_control
_UVC_Fill_Streaming_Control(SS_UVC_Device_t * pdev, struct uvc_streaming_control *c,int32_t iframe, int32_t iformat)
{
    int32_t nframes = 0;
    const uint32_t *interval = NULL;
    const struct uvc_format_info *format = NULL;
    const struct uvc_frame_info *frame = NULL;
    struct uvc_streaming_control ctrl;
    uint32_t format_array_size = 0;
    if(pdev->ChnAttr.setting.dev_type == UVC_DEV_WHCOLOR)
    {
        format_array_size = ARRAY_SIZE(uvc_formats_wh);

        memset(&ctrl, 0, sizeof ctrl);
        /* Get Stream iFormat */
        if (NULL!=c)
            iformat = clamp((uint32_t)c->bFormatIndex, 1U, format_array_size) - 1;

        if (iformat < 0)
            iformat = format_array_size + iformat;

        if (iformat < 0 || iformat >= format_array_size){
            UVC_ERR(pdev,"No Support Format");
            return ctrl;
        }
        format = &uvc_formats_wh[iformat];
    }
    else
    {
        format_array_size = ARRAY_SIZE(uvc_formats);

        memset(&ctrl, 0, sizeof ctrl);
        /* Get Stream iFormat */
        if (NULL!=c)
            iformat = clamp((uint32_t)c->bFormatIndex, 1U, format_array_size) - 1;

        if (iformat < 0)
            iformat = format_array_size + iformat;

        if (iformat < 0 || iformat >= format_array_size){
            UVC_ERR(pdev,"No Support Format");
            return ctrl;
        }
        format = &uvc_formats[iformat];
    }

    if(pdev->ChnAttr.setting.dev_type == UVC_DEV_WHIR)
    {
        format_array_size = ARRAY_SIZE(uvc_formats_ir);

        memset(&ctrl, 0, sizeof ctrl);
        /* Get Stream iFormat */
        if (NULL!=c)
            iformat = clamp((uint32_t)c->bFormatIndex, 1U, format_array_size) - 1;

        if (iformat < 0)
            iformat = format_array_size + iformat;

        if (iformat < 0 || iformat >= format_array_size){
            UVC_ERR(pdev,"No Support Format");
            return ctrl;
        }
        format = &uvc_formats_ir[iformat];
    }


    /* Get Stream iFrame */
    nframes = 0;
    while (format->frames[nframes].width != 0)
        ++nframes;

    if (NULL!=c) {
        iframe = clamp((uint32_t)c->bFrameIndex, 1U, nframes) - 1;
    }

    if (iframe < 0)
        iframe = nframes + iframe;

    if (iframe < 0 || iframe >= (int)nframes){
        UVC_ERR(pdev,"No Support Format");
        return ctrl;
    }
    frame = &format->frames[iframe];

    /* Get Frame Interval */
    interval = frame->intervals;
    if (NULL!=c) {
        while (interval[0] < c->dwFrameInterval && interval[1])
            ++interval;
    } else {
        interval += 0;
    }

    /* Commit the Ctrl data */
    ctrl.bmHint = 1;
    ctrl.bFormatIndex = iformat + 1;
    ctrl.bFrameIndex = iframe + 1;
    ctrl.dwFrameInterval = *interval;
#ifndef UVC_USE_MAXSZ_BUF
    switch (format->fcc) {
    case V4L2_PIX_FMT_YUYV:
        ctrl.dwMaxVideoFrameSize = frame->width*frame->height * 2.0;
        break;
    case V4L2_PIX_FMT_NV12:
        ctrl.dwMaxVideoFrameSize = frame->width*frame->height * 1.5;
        break;
    case V4L2_PIX_FMT_GREY:
        ctrl.dwMaxVideoFrameSize = frame->width*frame->height * 1.0;
        break;
    case V4L2_PIX_FMT_MJPEG:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height*2.0)/2;
        break;
    case V4L2_PIX_FMT_H264:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height*2.0)/2;
        break;
    case V4L2_PIX_FMT_H265:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height *2.0)/2;
        break;
    case V4L2_PIX_FMT_AV01:
        ctrl.dwMaxVideoFrameSize = (frame->width*frame->height *2.0)/2;
        break;
    }
#else
    ctrl.dwMaxVideoFrameSize = (1920 * 1080 * 2.0);
#endif

    if (pdev->ChnAttr.setting.mode == USB_BULK_MODE)
        ctrl.dwMaxPayloadTransferSize = 16 * 1024;
    else
        ctrl.dwMaxPayloadTransferSize =
            calculate_payloadsize(pdev, format, ctrl.dwMaxVideoFrameSize, ctrl.dwFrameInterval);

    ctrl.bmFramingInfo = 3;
    ctrl.bPreferedVersion = 1;
    ctrl.bMaxVersion = 1;

    /* Finally Set the Strem Param For the Device */
    pdev->stream_param.fcc       = format->fcc ;
    pdev->stream_param.iformat   = iformat;
    pdev->stream_param.iframe    = iframe;
    pdev->stream_param.width     = frame->width;
    pdev->stream_param.height    = frame->height;
    pdev->stream_param.frameRate = FrameInterval2FrameRate(ctrl.dwFrameInterval);
    pdev->stream_param.maxframesize = ctrl.dwMaxVideoFrameSize;
    UVC_INFO(pdev," (iformat %d iframe %d width %d height %d FrameRate %f)",
                pdev->stream_param.iformat,pdev->stream_param.iframe,pdev->stream_param.width,
                pdev->stream_param.height,pdev->stream_param.frameRate);

    if( pdev->control.control == UVC_VS_COMMIT_CONTROL &&
        pdev->ChnAttr.setting.mode == USB_BULK_MODE )
    {
        DOWN();
        if( _UVC_StartCapture(pdev) < 0)
            UVC_ERR(pdev,"Some err Occur at _UVC_StartCapture");
        UP();
    }
    return ctrl;
}

static void * UVC_Event_Handle_Task(void *arg)
{
     int32_t s32Ret = -1;
     fd_set fdsu;
     SS_UVC_Device_t * pdev = (SS_UVC_Device_t *)arg;
     int32_t fd = pdev->fd;
     int32_t max_fd = fd;
     struct timeval timeout;

     while(UVC_DEVICE_ISREADY(pdev->status))
     {
         FD_ZERO(&fdsu);

         /* We want both setup and data events on UVC interface.. */
         FD_SET(fd, &fdsu);
         if (pdev->stop_pipe[0] >= 0)
         {
             FD_SET(pdev->stop_pipe[0], &fdsu);
             if (pdev->stop_pipe[0] > max_fd)
                 max_fd = pdev->stop_pipe[0];
         }
         fd_set efds = fdsu;

         timeout.tv_sec  = 2;
         timeout.tv_usec = 0;
         s32Ret = select(max_fd + 1, NULL, NULL, &efds, &timeout);

         if (-1 == s32Ret) {
             UVC_ERR(pdev,"select error %d, %s",errno, strerror (errno));
              if (EINTR == errno)
                  return NULL;
         }

         if (0 == s32Ret){
             UVC_INFO(pdev,"select timeout, device status %x ", pdev->status);
             continue;
         }

         if (pdev->stop_pipe[0] >= 0 && FD_ISSET(pdev->stop_pipe[0], &efds))
         {
             _UVC_StopWakeup_Drain(pdev);
             break;
         }

         if (FD_ISSET(fd, &efds))
             _UVC_Events_Process(pdev);
    }
    return NULL;
}

static void * UVC_Video_Process_Task(void *arg)
{
    int32_t s32Ret = -1;
    fd_set fdsu;
    SS_UVC_Device_t * pdev = (SS_UVC_Device_t *)arg;
    int32_t fd = pdev->fd;
    int32_t max_fd = fd;
    struct timeval timeout;

     while(UVC_DEVICE_ISREADY(pdev->status))
     {
         /* queue buf from user */
         if( -EBUSY== _UVC_Video_QBuf(pdev))
         {
            usleep(1000);
            continue;
         }
         FD_ZERO(&fdsu);

        /* We want both setup and data events on UVC interface.. */
        FD_SET(fd, &fdsu);
        if (pdev->stop_pipe[0] >= 0)
        {
            FD_SET(pdev->stop_pipe[0], &fdsu);
            if (pdev->stop_pipe[0] > max_fd)
                max_fd = pdev->stop_pipe[0];
        }
        fd_set dfds = fdsu;

        timeout.tv_sec  = 2;
        timeout.tv_usec = 0;
        s32Ret = select(max_fd + 1, NULL,&dfds, NULL, &timeout);

        if (-1 == s32Ret)
        {
            UVC_ERR(pdev,"select error %d, %s",errno, strerror (errno));
            if (EINTR == errno)
                return NULL;
        }
        else if (pdev->stop_pipe[0] >= 0 && FD_ISSET(pdev->stop_pipe[0], &dfds))
        {
            _UVC_StopWakeup_Drain(pdev);
            break;
        }
        else if (0 == s32Ret)
        {
            DOWN();
            pdev->active_indicator--;
            if (pdev->ChnAttr.setting.mode == USB_BULK_MODE && pdev->active_indicator <= 0 && true == UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON))
            {
                SS_UVC_OPS_t fops = pdev->ChnAttr.fops;
                if(IS_NULL(fops.UVC_StopCapture))
                {
                    UP();
                    return NULL;
                }

                if (pdev->ChnAttr.setting.io_mode == UVC_MEMORY_USERPTR)
                {
                    for (int32_t i = 0; i < pdev->allocated_buffers; ++i)
                    {
                        _UVC_FinishBuf(pdev, &pdev->mem[i]);
                    }
                }
                UVC_UNSET_STATUS(pdev->status, UVC_INTDEV_STREAMON);
                s32Ret = fops.UVC_StopCapture(pdev);
                if(0 > s32Ret)
                {
                     UVC_ERR(pdev,"Failed to Stop Stream, s32Ret: %d", s32Ret);
                     UP();
                     return NULL;
                }
                printf("UVC: Pause video stream Successfully.\n");
            }
            UP();
        }

        if (FD_ISSET(fd, &dfds))
        {
            DOWN();
            pdev->active_indicator = 3;
            if (pdev->ChnAttr.setting.mode == USB_BULK_MODE && false == UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON)
                && true == UVC_OUTPUT_ISENABLE(pdev->status))
            {
                SS_UVC_OPS_t fops = pdev->ChnAttr.fops;
                if(IS_NULL(fops.UVC_StartCapture))
                {
                    UP();
                    return NULL;
                }

                s32Ret = fops.UVC_StartCapture(pdev, pdev->stream_param);
                if(0 > s32Ret)
                {
                     UVC_ERR(pdev,"Failed to Start Stream, s32Ret: %d", s32Ret);
                     UP();
                     return NULL;
                }
                UVC_SET_STATUS(pdev->status, UVC_INTDEV_STREAMON);
                printf("UVC: Resume video stream Successfully.\n");
            }
            UP();

            _UVC_Video_Process(pdev);
        }
    }
    return NULL;
}

/* SV_HAL_LOCAL: SDK sample firmware/MTD update implementation excluded. */

int32_t SS_UVC_Init(const char *uvc_name, void *pdata, SS_UVC_Handle_h *phandle)
{
    int32_t s32Ret = -1;
    struct v4l2_event_subscription sub;
    struct v4l2_capability cap;
    SS_UVC_Device_t * pdev = NULL;

    UVC_INFO(pdev,"");

    pdev = *phandle;

/* Malloc A UVC DEVICE */
    if (pdev && (GET_MOD(pdev->magic) == UVC_MOD_MAGIC))
    {
        UVC_WRN(pdev,"UVC_Device already Init");
        return SS_UVC_SUCCESS;
    }

    // SV_HAL_LOCAL: zero-init state and check allocation; source recorded in SOURCE.json.
    pdev = (SS_UVC_Device_t *)calloc(1, sizeof(SS_UVC_Device_t));
    if (!pdev) { return -ENOMEM; }
    pdev->private_data = pdata;

/* Set default Streaming control */
    pdev->stream_param.iframe  = 0;
    pdev->stream_param.iformat = 0;
    pdev->control.control = UVC_VS_PROBE_CONTROL;

/* Init UVC Specific */
    CLEAR(pdev->status);

/* Start Init the UVC DEVICE */
   /* open the uvc device */
    if(IS_NULL(uvc_name))
    {
        UVC_ERR(pdev, "the dev:NULL can't be opened \n");
        goto err1;
    }

    //default videoxxx
    pdev->magic = UVC_MKMAGIC(atoi(&uvc_name[5]));

    /* It seems strange,but you have to double open it for reset signal */
    pdev->fd = open(uvc_name, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  //  close(pdev->fd);
  //  pdev->fd = open(uvc_name, O_RDWR | O_NONBLOCK);

    if (pdev->fd < 0) {
        UVC_ERR(pdev, "device open failed: %s (%d).",
               strerror(errno), errno);
        goto err1;
    }
    strcpy(pdev->name, uvc_name);
   /* query uvc device */
    s32Ret = ioctl(pdev->fd, VIDIOC_QUERYCAP, &cap);
    if (s32Ret < 0) {
        UVC_ERR(pdev, "unable to query uvc device: %s (%d)",
                strerror(errno), errno);
        goto err2;
    }
   /* check the device type */
    if (!(cap.capabilities & V4L2_CAP_VIDEO_OUTPUT)) {
        UVC_ERR(pdev, "%s is no video output device", uvc_name);
        goto err2;
    }
    UVC_INFO(pdev, "device is %s on bus %s", cap.card, cap.bus_info);
    UVC_INFO(pdev, "open succeeded, file descriptor = %d", pdev->fd);

    pdev->exit_request = 0;
    pdev->fw_buf = 0;
    pdev->dfu_status = UVC_DFU_STATE_IDLE;

   /* Set default Function Operations */
    memset(&(pdev->ChnAttr.fops),0x00,sizeof(pdev->ChnAttr.fops));

   /* add the subscribe event to the uvc */
    memset(&sub, 0, sizeof sub);
    sub.type = UVC_EVENT_CONNECT;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = UVC_EVENT_DISCONNECT;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = UVC_EVENT_SETUP;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = UVC_EVENT_DATA;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = UVC_EVENT_STREAMON;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = UVC_EVENT_STREAMOFF;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = UVC_EVENT_FORCEIDR;
    ioctl(pdev->fd, VIDIOC_SUBSCRIBE_EVENT, &sub);

    UVC_SET_STATUS(pdev->status,UVC_DEVICE_INITIAL);

    *phandle = pdev;

    atomic_fetch_add(&g_device_count, 1); //for set different maxpaysize
    return SS_UVC_SUCCESS;

err2:
   close(pdev->fd);
err1:
   free(pdev);
   return -1;
}

int32_t SS_UVC_Uninit(SS_UVC_Handle_h handle)
{
    SS_UVC_Device_t * pdev = handle;

    UVC_INFO(pdev,"");

    if (pdev && (GET_MOD(pdev->magic) == UVC_MOD_MAGIC))
    {
        if(true==UVC_GET_STATUS(pdev->status,UVC_DEVICE_INITIAL))
        {
            close(pdev->fd);
            free(pdev);
            pdev = NULL;
        }
    }

    return SS_UVC_SUCCESS;
}

int32_t SS_UVC_CreateDev(SS_UVC_Handle_h handle, const SS_UVC_ChnAttr_t* pstAttr)
{
    SS_UVC_Device_t * pdev = handle;

    UVC_INFO(pdev,"");

    DEVICE_CHECK_INITED(pdev);

    SS_UVC_Setting_t setting = pstAttr->setting;
    SS_UVC_OPS_t fops = pstAttr->fops;

    if(IS_NULL(fops.UVC_Inputdev_Init)   ||
       IS_NULL(fops.UVC_Inputdev_Deinit) ||
       IS_NULL(fops.UVC_StartCapture)    ||
       IS_NULL(fops.UVC_StopCapture))
    {
        if(UVC_MEMORY_MMAP==setting.io_mode)

        UVC_ERR(pdev,"Err: Invalid Param ");
        return -EINVAL;
    }

    if(UVC_MEMORY_USERPTR==setting.io_mode &&
       (IS_NULL(fops.u.UVC_DevFillBuffer) ||
       (IS_NULL(fops.u.UVC_DevFillBuffer))))
    {
        UVC_ERR(pdev,"Err: Invalid Param ");
        return -EINVAL;
    }
    else if(UVC_MEMORY_MMAP==setting.io_mode &&
            IS_NULL(fops.m.UVC_DevFillBuffer)){
        UVC_ERR(pdev,"Err: Invalid Param ");
        return -EINVAL;
    }

    pdev->ChnAttr.fops = fops;
    pdev->ChnAttr.setting = setting;
    if (pdev->ChnAttr.setting.mult > 2)
    {
        UVC_WRN(pdev,"Invalid Mult %d Reset to 2", pdev->ChnAttr.setting.mult);
        pdev->ChnAttr.setting.mult = 2;
    }

    if (pdev->ChnAttr.setting.burst > 15)
    {
        UVC_WRN(pdev,"Invalid Burst %d Reset to 15", pdev->ChnAttr.setting.burst);
        pdev->ChnAttr.setting.burst = 15;
    }

    pdev->probe  = _UVC_Fill_Streaming_Control(pdev, NULL,
                    pdev->stream_param.iformat, pdev->stream_param.iframe);
    pdev->commit = _UVC_Fill_Streaming_Control(pdev, NULL,
                    pdev->stream_param.iformat, pdev->stream_param.iframe);
    UVC_INFO(pdev,"( probe iformat %d iframe %d )",
                    pdev->probe.bFormatIndex, pdev->probe.bFrameIndex);
    UVC_INFO(pdev,"( Probe dwFrameInterval %d frameRate %f )",
                    pdev->probe.dwFrameInterval, pdev->stream_param.frameRate);

    /* Init the Video Input SYSTEM */
    if (_UVC_SYS_Init(pdev) < 0) { return -EINVAL; }
    pthread_mutex_init(&pdev->mutex, NULL);
    sem_init(&pdev->dfu_sem, 0, 0);
    if (_UVC_StopWakeup_Init(pdev) != SS_UVC_SUCCESS)
    {
        _UVC_SYS_Exit(pdev);
        pthread_mutex_destroy(&pdev->mutex);
        sem_destroy(&pdev->dfu_sem);
        return -EINVAL;
    }

    INIT_LIST_HEAD(&pdev->ListHeadRoi);
    pthread_mutex_init(&pdev->ListMutexRoi, NULL);
    pthread_mutex_init(&pdev->CaptureMutex, NULL);

#ifdef UVC_USE_MAXSZ_BUF
    DOWN();
    _UVC_SetFormat(pdev, pdev->fd);
    /* Request UVC buffers & mmap. */
    if(0 > _UVC_Video_ReqBufs(1))
    {
        UVC_ERR(pdev,"Err: Invalid Param ");
        UP();
        return -EINVAL;
    }
    UP();
#endif
    return SS_UVC_SUCCESS;
}

int32_t SS_UVC_DestroyDev(SS_UVC_Handle_h handle)
{
    SS_UVC_Device_t * pdev = handle;

    SS_UVC_XuRoiNode_t *cur, *next;

    UVC_INFO(pdev,"");

    DEVICE_CHECK_INITED(pdev);
    DOWN();
#ifdef UVC_USE_MAXSZ_BUF
    /* Destroy UVC buffers & unmmap. */
    _UVC_Video_ReqBufs(pdev, 0);
#endif
    /* Stop Device First*/
    _UVC_StopCapture(pdev);
    const int stop_failed = UVC_GET_STATUS(pdev->status, UVC_INTDEV_STREAMON) ||
        UVC_GET_STATUS(pdev->status, UVC_DEVICE_STREAMON) || pdev->mem != NULL ||
        UVC_GET_STATUS(pdev->status, UVC_DEVICE_REQBUFS);
    UP();

    /* Uninit Device */
    _UVC_SYS_Exit(pdev);

    pthread_mutex_destroy(&pdev->mutex);
    sem_destroy(&pdev->dfu_sem);
    _UVC_StopWakeup_Exit(pdev);

    list_for_each_entry_safe(cur,next,&pdev->ListHeadRoi,list)
    {
        list_del(&cur->list);
    }
    pthread_mutex_destroy(&pdev->ListMutexRoi);
    pthread_mutex_destroy(&pdev->CaptureMutex);

    return stop_failed ? -EIO : SS_UVC_SUCCESS;
};

int32_t SS_UVC_StartDev(SS_UVC_Handle_h handle)
{
    SS_UVC_Device_t * pdev = handle;

    UVC_INFO(pdev,"");

    DEVICE_CHECK_INITED(pdev);

    if(true==UVC_GET_STATUS(pdev->status,UVC_INTDEV_INITIAL) &&
       false==UVC_GET_STATUS(pdev->status,UVC_INTDEV_STARTED))
    {
        UVC_SET_STATUS(pdev->status,UVC_INTDEV_STARTED);
        _UVC_StopWakeup_Drain(pdev);

        int created = pthread_create(&pdev->event_handle_thread, NULL, UVC_Event_Handle_Task, handle);
        if (created != 0) { UVC_UNSET_STATUS(pdev->status, UVC_INTDEV_STARTED); return -created; }
        pdev->event_thread_created = true;
        pthread_setname_np(pdev->event_handle_thread , "UVC_Event_Handle_Task");

        created = pthread_create(&pdev->video_process_thread, NULL, UVC_Video_Process_Task, handle);
        if (created != 0) { return -created; }
        pdev->video_thread_created = true;
        pthread_setname_np(pdev->video_process_thread , "UVC_Video_Process_Task");

        // SV_HAL_LOCAL: firmware update is outside this application's UVC contract.
        return SS_UVC_SUCCESS;
    } else
        return -1;
};

int32_t SS_UVC_StopDev(SS_UVC_Handle_h handle)
{
    SS_UVC_Device_t * pdev = handle;

    UVC_INFO(pdev,"");

    DEVICE_CHECK_INITED(pdev);

    if(true==UVC_GET_STATUS(pdev->status,UVC_INTDEV_STARTED))
    {
        UVC_UNSET_STATUS(pdev->status,UVC_INTDEV_STARTED);
    }
    _UVC_StopWakeup_Signal(pdev);
    //wakeup fw_update_thread to exit
    sem_post(&pdev->dfu_sem);

    int join_result = 0;
    if (pdev->event_thread_created) {
        join_result = pthread_join(pdev->event_handle_thread, NULL);
        if (join_result != 0) { return -join_result; }
        pdev->event_thread_created = false;
    }
    if (pdev->video_thread_created) {
        join_result = pthread_join(pdev->video_process_thread, NULL);
        if (join_result != 0) { return -join_result; }
        pdev->video_thread_created = false;
    }

    return SS_UVC_SUCCESS;
};

