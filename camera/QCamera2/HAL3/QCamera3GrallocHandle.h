/*
 * Buffer handle access for the QTI gralloc and for minigbm.
 *
 * The HAL reads the dma-buf fd, the size and the width of a gralloc
 * buffer straight from its handle. Under the mainline display stack the
 * buffers come from minigbm, whose handle has another layout: builds
 * for it define CAMERA_GRALLOC_MINIGBM and read the cros_gralloc handle.
 */
#ifndef __QCAMERA3_GRALLOC_HANDLE_H__
#define __QCAMERA3_GRALLOC_HANDLE_H__

#include <unistd.h>
#include <cutils/native_handle.h>
#include <hardware/gralloc.h>

#ifdef CAMERA_GRALLOC_MINIGBM
#include <cros_gralloc_handle.h>

/* Only ever held as a pointer to the handle */
struct private_handle_t;

/* The QTI formats the HAL reports in its scaler formats */
#define HAL_PIXEL_FORMAT_YCbCr_420_SP 0x109
#define HAL_PIXEL_FORMAT_YCrCb_420_SP_ADRENO 0x7FA30C01

/* The QTI gralloc flags video encoder buffers with the same bit */
#define QCAMERA3_USAGE_VIDEO_ENCODER GRALLOC_USAGE_HW_VIDEO_ENCODER

namespace qcamera {

static inline const cros_gralloc_handle *crosHandle(buffer_handle_t h)
{
    return (const cros_gralloc_handle *)h;
}

static inline int grallocHandleFd(buffer_handle_t h)
{
    return crosHandle(h)->fds[0];
}

static inline size_t grallocHandleSize(buffer_handle_t h)
{
    const cros_gralloc_handle *ch = crosHandle(h);
    /* The size of the dma-buf: total_size may count more than it holds */
    off_t end = lseek(ch->fds[0], 0, SEEK_END);

    lseek(ch->fds[0], 0, SEEK_SET);
    return end > 0 ? (size_t)end : (size_t)ch->total_size;
}

static inline int grallocHandleWidth(buffer_handle_t h)
{
    return (int)crosHandle(h)->width;
}

/* The bytes from one line of a RAW16 buffer to the next */
static inline size_t grallocHandleRaw16Stride(buffer_handle_t h)
{
    return crosHandle(h)->strides[0];
}

}; // namespace qcamera

#else
#include <gralloc_priv.h>

#define QCAMERA3_USAGE_VIDEO_ENCODER private_handle_t::PRIV_FLAGS_VIDEO_ENCODER

namespace qcamera {

static inline int grallocHandleFd(buffer_handle_t h)
{
    return ((const private_handle_t *)h)->fd;
}

static inline size_t grallocHandleSize(buffer_handle_t h)
{
    return (size_t)((const private_handle_t *)h)->size;
}

static inline int grallocHandleWidth(buffer_handle_t h)
{
    return ((const private_handle_t *)h)->width;
}

/* The bytes from one line of a RAW16 buffer to the next */
static inline size_t grallocHandleRaw16Stride(buffer_handle_t h)
{
    return ((((const private_handle_t *)h)->width + 15) & ~15) * 2;
}

}; // namespace qcamera

#endif

namespace qcamera {

/* The formats that hold the data of the sensor, all sent as MIPI RAW10 */
static inline bool isRawFormat(int format)
{
    return format == HAL_PIXEL_FORMAT_RAW_OPAQUE ||
            format == HAL_PIXEL_FORMAT_RAW10 ||
            format == HAL_PIXEL_FORMAT_RAW16;
}

}; // namespace qcamera

#endif
