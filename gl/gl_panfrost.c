/*
 * OpenGL ES backend for src/eagl.c using Mesa 25.0.7 Panfrost over
 * surfaceless EGL (libEGL.1.dylib + libGLESv2.2.dylib + libdrm.2.dylib).
 *
 * Phase D2a: hakios_gl_surface_texture() returns 0 so eagl.c transfers
 * IOSurfaces with glTexImage2D / glReadPixels while Mali-G57 renders.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "board/gl.h"

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

#define kPanfrostTestReport 0x10c
struct panfrost_test_report {
        char line[256];
};

static pthread_mutex_t g_egl_lock = PTHREAD_MUTEX_INITIALIZER;
static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLConfig g_cfg = NULL;
static int g_egl_ready = 0;
static unsigned g_mc_fail_logs = 0;

struct hakios_gl {
        EGLDisplay dpy;
        EGLContext ctx;
        pthread_t owner;
        int has_owner;
        unsigned bind_cnt;
};

static void
panfrost_report(const char *fmt, ...)
{
        struct panfrost_test_report rep;
        memset(&rep, 0, sizeof(rep));
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(rep.line, sizeof(rep.line), fmt, ap);
        va_end(ap);
        fprintf(stderr, "hakios-gl: %s\n", rep.line);

        CFMutableDictionaryRef m = IOServiceMatching("HakiosGPU");
        if (!m) return;
        io_service_t svc = IOServiceGetMatchingService(0, m);
        if (svc == MACH_PORT_NULL) return;
        io_connect_t conn = MACH_PORT_NULL;
        if (IOServiceOpen(svc, mach_task_self(), 0, &conn) == KERN_SUCCESS) {
                size_t out_sz = sizeof(rep);
                IOConnectCallStructMethod(conn, kPanfrostTestReport,
                    &rep, sizeof(rep), &rep, &out_sz);
                IOServiceClose(conn);
        }
        IOObjectRelease(svc);
}

static int
panfrost_egl_init_locked(void)
{
        if (g_egl_ready) {
                return 1;
        }
        setenv("PAN_MESA_DEBUG", "noafbc", 0);

        EGLDisplay dpy = EGL_NO_DISPLAY;
        PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_dpy =
            (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
        if (get_platform_dpy != NULL) {
                dpy = get_platform_dpy(EGL_PLATFORM_SURFACELESS_MESA,
                    EGL_DEFAULT_DISPLAY, NULL);
        }
        if (dpy == EGL_NO_DISPLAY) {
                dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        }
        if (dpy == EGL_NO_DISPLAY) {
                panfrost_report("d2a eglGetDisplay FAIL");
                return 0;
        }

        EGLint maj = 0, min = 0;
        if (!eglInitialize(dpy, &maj, &min)) {
                panfrost_report("d2a eglInitialize FAIL err=0x%x", (unsigned)eglGetError());
                return 0;
        }
        if (!eglBindAPI(EGL_OPENGL_ES_API)) {
                panfrost_report("d2a eglBindAPI FAIL err=0x%x", (unsigned)eglGetError());
                return 0;
        }

        const EGLint cfg_attribs[] = {
                EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                EGL_RED_SIZE, 8,
                EGL_GREEN_SIZE, 8,
                EGL_BLUE_SIZE, 8,
                EGL_ALPHA_SIZE, 8,
                EGL_NONE
        };
        EGLConfig cfg = NULL;
        EGLint ncfg = 0;
        if (!eglChooseConfig(dpy, cfg_attribs, &cfg, 1, &ncfg) || ncfg < 1) {
                panfrost_report("d2a eglChooseConfig FAIL n=%d err=0x%x", ncfg, (unsigned)eglGetError());
                return 0;
        }

        g_dpy = dpy;
        g_cfg = cfg;
        g_egl_ready = 1;
        return 1;
}

struct hakios_gl *
hakios_gl_create(int version)
{
        pthread_mutex_lock(&g_egl_lock);
        if (!panfrost_egl_init_locked()) {
                pthread_mutex_unlock(&g_egl_lock);
                return NULL;
        }
        EGLDisplay dpy = g_dpy;
        EGLConfig cfg = g_cfg;
        pthread_mutex_unlock(&g_egl_lock);

        (void)eglBindAPI(EGL_OPENGL_ES_API);

        const EGLint req_ver = (version >= 3) ? 3 : 2;
        const EGLint ctx_attribs[] = {
                EGL_CONTEXT_CLIENT_VERSION, req_ver,
                EGL_NONE
        };
        EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attribs);
        if (ctx == EGL_NO_CONTEXT && req_ver > 2) {
                const EGLint fallback_attribs[] = {
                        EGL_CONTEXT_CLIENT_VERSION, 2,
                        EGL_NONE
                };
                ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, fallback_attribs);
        }
        if (ctx == EGL_NO_CONTEXT) {
                panfrost_report("d2a eglCreateContext FAIL ver=%d err=0x%x", version, (unsigned)eglGetError());
                return NULL;
        }

        struct hakios_gl *gl = calloc(1, sizeof(*gl));
        if (gl == NULL) {
                eglDestroyContext(dpy, ctx);
                return NULL;
        }
        gl->dpy = dpy;
        gl->ctx = ctx;
        panfrost_report("d2a create OK ver=%d ctx=%p tid=%p", version, ctx, (void *)pthread_self());
        return gl;
}

int
hakios_gl_make_current(struct hakios_gl *gl)
{
        pthread_t self = pthread_self();
        if (gl == NULL) {
                EGLDisplay dpy = g_dpy;
                if (dpy == EGL_NO_DISPLAY) {
                        return 1;
                }
                return eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) == EGL_TRUE;
        }
        if (eglMakeCurrent(gl->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, gl->ctx) == EGL_TRUE) {
                int switched = (!gl->has_owner || !pthread_equal(gl->owner, self));
                gl->owner = self;
                gl->has_owner = 1;
                gl->bind_cnt++;
                if (gl->bind_cnt <= 2 || (switched && gl->bind_cnt <= 20)) {
                        panfrost_report("d2a bind#%u OK ctx=%p tid=%p", gl->bind_cnt, gl->ctx, (void *)self);
                }
                return 1;
        }
        unsigned err = (unsigned)eglGetError();
        if (++g_mc_fail_logs <= 5) {
                panfrost_report("d2a bind FAIL err=0x%x ctx=%p tid=%p owner=%p", err, gl->ctx, (void *)self, gl->has_owner ? (void *)gl->owner : NULL);
        }
        return 0;
}

void
hakios_gl_destroy(struct hakios_gl *gl)
{
        if (gl == NULL) {
                return;
        }
        if (gl->ctx != EGL_NO_CONTEXT && gl->dpy != EGL_NO_DISPLAY) {
                if (eglGetCurrentContext() == gl->ctx) {
                        (void)eglMakeCurrent(gl->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                }
                eglDestroyContext(gl->dpy, gl->ctx);
        }
        free(gl);
}

const char *
hakios_gl_library(void)
{
        return "Mesa Panfrost (surfaceless EGL)";
}

int
hakios_gl_surface_texture(struct hakios_gl *gl, uint32_t surface)
{
        static PFNEGLCREATEIMAGEKHRPROC p_create_img;
        static PFNEGLDESTROYIMAGEKHRPROC p_destroy_img;
        static void (*p_img_target)(unsigned target, void *image);
        static int resolved;
        static unsigned ok_logs, fail_logs;

        if (gl == NULL || surface == 0) return 0;
        if (!resolved) {
                resolved = 1;
                p_create_img = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
                p_destroy_img = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
                p_img_target = (void (*)(unsigned, void *))eglGetProcAddress("glEGLImageTargetTexture2DOES");
                panfrost_report("d2b procs create=%d destroy=%d target=%d", p_create_img != NULL, p_destroy_img != NULL, p_img_target != NULL);
        }
        if (!p_create_img || !p_destroy_img || !p_img_target) return 0;

        struct hakios_panfrost_iosurface info;
        memset(&info, 0, sizeof(info));
        if (hakios_drm_import_iosurface(-1, surface, 0, &info) < 0) {
                if (++fail_logs <= 8) panfrost_report("d2b import FAIL sid=%u", surface);
                return 0;
        }
        int prime_fd = -1;
        if (drmPrimeHandleToFD(-1, info.handle, 0, &prime_fd) < 0 || prime_fd < 0) {
                if (++fail_logs <= 8) panfrost_report("d2b prime FAIL sid=%u h=%u", surface, info.handle);
                return 0;
        }
        const EGLint attribs[] = {
                EGL_WIDTH, (EGLint)info.width,
                EGL_HEIGHT, (EGLint)info.height,
                EGL_LINUX_DRM_FOURCC_EXT, 0x34325241, /* DRM_FORMAT_ARGB8888 (BGRA8888 LE) */
                EGL_DMA_BUF_PLANE0_FD_EXT, prime_fd,
                EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint)info.offset,
                EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)info.row_bytes,
                EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, 0,
                EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, 0,
                EGL_NONE
        };
        EGLImageKHR img = p_create_img(gl->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attribs);
        close(prime_fd);
        if (img == EGL_NO_IMAGE_KHR) {
                if (++fail_logs <= 8) panfrost_report("d2b eglCreateImage FAIL sid=%u %ux%u pitch=%u off=%u err=0x%x", surface, info.width, info.height, info.row_bytes, info.offset, (unsigned)eglGetError());
                return 0;
        }
        p_img_target(0x0DE1 /* GL_TEXTURE_2D */, img);
        p_destroy_img(gl->dpy, img);
        if (++ok_logs <= 8) panfrost_report("d2b zero-copy OK sid=%u %ux%u pitch=%u", surface, info.width, info.height, info.row_bytes);
        return 1;
}
