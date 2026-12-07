#include "video.h"

#include <stddef.h>

#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>

#define FB_BYTES  ((size_t)VIDEO_WIDTH * VIDEO_HEIGHT * 4)
/* Direct memory is allocated by 2 MiB pages; each framebuffer starts on
   one. */
#define FB_ALIGN  0x200000u
#define FB_STRIDE ((FB_BYTES + FB_ALIGN - 1) / FB_ALIGN * FB_ALIGN)
/* A8R8G8B8, sRGB: the canvas pixel layout. */
#define PIXEL_FORMAT_A8R8G8B8_SRGB 0x80000000u
#define TILING_LINEAR              1
#define MEMORY_WC_GARLIC           3    /* write-combined, for the display */
#define PROT_CPU_GPU_RW            0x33
/* Longest wait for one flip event: a flip that never comes (the display
   taken by another screen) must not freeze the app. */
#define FLIP_WAIT_US               100000

static int g_video = -1;
static OrbisKernelEqueue g_queue;
static void* g_fb[2];
static int g_back;
static int64_t g_frame;

int video_init(void)
{
    g_video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if(g_video < 0)
        return g_video;
    int rc = sceKernelCreateEqueue(&g_queue, "backsound flip");
    if(rc < 0)
        return rc;
    rc = sceVideoOutAddFlipEvent(g_queue, g_video, NULL);
    if(rc < 0)
        return rc;
    off_t off;
    size_t size = 2 * FB_STRIDE;
    rc = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), size, FB_ALIGN, MEMORY_WC_GARLIC, &off);
    if(rc < 0)
        return rc;
    void* mem = NULL;
    rc = sceKernelMapDirectMemory(&mem, size, PROT_CPU_GPU_RW, 0, off, FB_ALIGN);
    if(rc < 0)
    {
        sceKernelReleaseDirectMemory(off, size);
        return rc;
    }
    g_fb[0] = mem;
    g_fb[1] = (char*)mem + FB_STRIDE;
    OrbisVideoOutBufferAttribute attr;
    sceVideoOutSetBufferAttribute(&attr, PIXEL_FORMAT_A8R8G8B8_SRGB, TILING_LINEAR, 0, VIDEO_WIDTH, VIDEO_HEIGHT,
                                  VIDEO_WIDTH);
    rc = sceVideoOutRegisterBuffers(g_video, 0, g_fb, 2, &attr);
    if(rc < 0)
        return rc;
    sceVideoOutSetFlipRate(g_video, 0);
    return 0;
}

uint32_t* video_buffer(void)
{
    return g_fb[g_back];
}

void video_flip(void)
{
    g_frame++;
    if(sceVideoOutSubmitFlip(g_video, g_back, ORBIS_VIDEO_OUT_FLIP_VSYNC, g_frame) < 0)
        return;
    for(;;)
    {
        OrbisVideoOutFlipStatus fs;
        if(sceVideoOutGetFlipStatus(g_video, &fs) < 0 || fs.flipArg >= g_frame)
            break;
        OrbisKernelEvent ev;
        int count;
        OrbisKernelUseconds timeout = FLIP_WAIT_US;
        if(sceKernelWaitEqueue(g_queue, &ev, 1, &count, &timeout) != 0)
            break;
    }
    g_back ^= 1;
}
