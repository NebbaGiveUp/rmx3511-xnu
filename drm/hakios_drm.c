/*
 * Hakios Panfrost DRM user-space bridge to HakiosGPU IOKit UserClient.
 * Designed for Darwin arm64 (xnu-12377-hakios) + Mesa 25.0.7 Panfrost.
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#include "xf86drm.h"

#ifndef PAGE_SHIFT_16K
#define HAKIOS_PAGE_SIZE 16384u
#endif
#define HAKIOS_MALI_BO_HEAP_CAP (8u << 20)

/* HakiosGPU external method selectors (iokit/Kernel/BoardGPU.cpp) */
enum {
	kPanfrostGetParam        = 0x100,
	kPanfrostCreateBO        = 0x101,
	kPanfrostMmapBO          = 0x102,
	kPanfrostDestroyBO       = 0x103,
	kPanfrostSubmit          = 0x104,
	kPanfrostWaitBO          = 0x105,
	kPanfrostMadvise         = 0x106,
	kPanfrostImportIOSurface = 0x107,
	kPanfrostSyncobjCreate   = 0x108,
	kPanfrostSyncobjDestroy  = 0x109,
	kPanfrostSyncobjWait     = 0x10a,
	kPanfrostSyncobjReset    = 0x10b,
};

struct k_panfrost_param {
	uint32_t param, pad;
	uint64_t value;
};

struct k_panfrost_create_bo {
	uint32_t size, flags, handle, pad;
	uint64_t offset;
};

struct k_panfrost_mmap_bo {
	uint32_t handle, flags;
	uint64_t offset;
};

struct k_panfrost_destroy_bo {
	uint32_t handle, pad;
};

struct k_panfrost_submit {
	uint64_t jc;
	uint64_t in_syncs;
	uint32_t in_sync_count;
	uint32_t out_sync;
	uint64_t bo_handles;
	uint32_t bo_handle_count;
	uint32_t requirements;
	uint64_t fence;
};

struct k_panfrost_wait_bo {
	uint32_t handle, pad;
	int64_t timeout_ns;
};

struct k_panfrost_madvise {
	uint32_t handle, madv, retained;
};

struct k_panfrost_syncobj_create {
	uint32_t flags, handle;
};

struct k_panfrost_syncobj_handle {
	uint32_t handle, pad;
};

struct k_panfrost_syncobj_wait {
	uint64_t handles;
	int64_t timeout_ns;
	uint32_t count_handles, flags, first_signaled, pad;
};

struct k_panfrost_syncobj_array {
	uint64_t handles;
	uint32_t count_handles, pad;
};

/* Mirrors include/drm-uapi/panfrost_drm.h locally so we stay standalone */
#define DRM_PANFROST_SUBMIT         0x00
#define DRM_PANFROST_WAIT_BO        0x01
#define DRM_PANFROST_CREATE_BO      0x02
#define DRM_PANFROST_MMAP_BO        0x03
#define DRM_PANFROST_GET_PARAM      0x04
#define DRM_PANFROST_GET_BO_OFFSET  0x05
#define DRM_PANFROST_MADVISE        0x08

struct u_panfrost_submit {
	uint64_t jc;
	uint64_t in_syncs;
	uint32_t in_sync_count;
	uint32_t out_sync;
	uint64_t bo_handles;
	uint32_t bo_handle_count;
	uint32_t requirements;
};

struct u_panfrost_wait_bo {
	uint32_t handle, pad;
	int64_t timeout_ns;
};

struct u_panfrost_create_bo {
	uint32_t size, flags, handle, pad;
	uint64_t offset;
};

struct u_panfrost_mmap_bo {
	uint32_t handle, flags;
	uint64_t offset;
};

struct u_panfrost_get_param {
	uint32_t param, pad;
	uint64_t value;
};

struct u_panfrost_get_bo_offset {
	uint32_t handle, pad;
	uint64_t offset;
};

struct u_panfrost_madvise {
	uint32_t handle, madv, retained;
};

#define HAKIOS_MAX_BOS      4096
#define HAKIOS_MAX_MAPS     4096
#define HAKIOS_MAX_SYNCOBJS 512
#define HAKIOS_MAX_FDS      512

struct bo_entry {
	bool used;
	uint32_t handle;
	uint64_t gpu_va;
	uint64_t size;
};

struct map_entry {
	bool used;
	uint32_t handle;
	mach_vm_address_t base;
	mach_vm_size_t size;
};

struct syncobj_entry {
	bool used;
	uint32_t handle;
	uint32_t last_bo;
	bool signaled;
	bool imported;
};

struct shadow_fd_entry {
	bool used;
	int fd;
	uint32_t syncobj_handle;
	uint32_t sync_bo;
	uint32_t prime_gem_handle;
	bool signaled;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static io_connect_t g_conn = MACH_PORT_NULL;
static struct bo_entry g_bos[HAKIOS_MAX_BOS];
static struct map_entry g_maps[HAKIOS_MAX_MAPS];
static struct syncobj_entry g_syncobjs[HAKIOS_MAX_SYNCOBJS];
static struct shadow_fd_entry g_shadow_fds[HAKIOS_MAX_FDS];
static uint32_t g_sub_calls;
static uint32_t g_sub_ok;
static uint32_t g_sub_err;
static int g_sub_last_errno;

static io_connect_t
ensure_connection_locked(void)
{
	if (g_conn != MACH_PORT_NULL)
		return g_conn;

	CFMutableDictionaryRef matching = IOServiceMatching("HakiosGPU");
	if (!matching)
		return MACH_PORT_NULL;

	io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, matching);
	if (service == MACH_PORT_NULL)
		return MACH_PORT_NULL;

	kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &g_conn);
	IOObjectRelease(service);
	if (kr != KERN_SUCCESS) {
		g_conn = MACH_PORT_NULL;
		return MACH_PORT_NULL;
	}
	return g_conn;
}

static io_connect_t
ensure_connection(void)
{
	pthread_mutex_lock(&g_lock);
	io_connect_t c = ensure_connection_locked();
	pthread_mutex_unlock(&g_lock);
	return c;
}

static int
kr_to_errno(kern_return_t kr)
{
	switch (kr) {
	case KERN_SUCCESS:
		return 0;
	case kIOReturnTimeout:
	case kIOReturnBusy:
		return ETIMEDOUT;
	case kIOReturnNoMemory:
		return ENOMEM;
	case kIOReturnNotPrivileged:
		return EPERM;
	case kIOReturnBadArgument:
		return EINVAL;
	case kIOReturnAborted:
		return EIO;
	default:
		return EIO;
	}
}

static int
call_struct(uint32_t selector, const void *in_buf, size_t in_sz,
            void *out_buf, size_t out_sz)
{
	io_connect_t conn = ensure_connection();
	if (conn == MACH_PORT_NULL) {
		errno = ENODEV;
		return -1;
	}
	size_t out_cnt = out_sz;
	kern_return_t kr = IOConnectCallStructMethod(conn, selector,
	                                             in_buf, in_sz,
	                                             out_buf, &out_cnt);
	if (kr != KERN_SUCCESS) {
		errno = kr_to_errno(kr);
		return -1;
	}
	return 0;
}

/*
 * BoardGPU panfrostMsUntil() compares timeout_ns against mach_continuous_time(),
 * whereas Mesa os_time_get_absolute_timeout() passes CLOCK_MONOTONIC nanoseconds.
 */
static int64_t
monotonic_ns_to_mach_ns(int64_t abs_mono_ns)
{
	if (abs_mono_ns <= 0 || abs_mono_ns == INT64_MAX)
		return abs_mono_ns;

	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return abs_mono_ns;

	int64_t now_mono = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
	int64_t delta = abs_mono_ns - now_mono;
	if (delta <= 0)
		return 0;

	mach_timebase_info_data_t tb;
	mach_timebase_info(&tb);
	uint64_t now_mach = mach_continuous_time();
	if (tb.numer != tb.denom)
		now_mach = (uint64_t)((__uint128_t)now_mach * tb.numer / tb.denom);

	if ((uint64_t)delta >= (uint64_t)(INT64_MAX - 1000) - now_mach)
		return INT64_MAX;

	return (int64_t)(now_mach + (uint64_t)delta);
}

static void
bo_track(uint32_t handle, uint64_t gpu_va, uint64_t size)
{
	pthread_mutex_lock(&g_lock);
	int free_idx = -1;
	for (int i = 0; i < HAKIOS_MAX_BOS; i++) {
		if (g_bos[i].used && g_bos[i].handle == handle) {
			g_bos[i].gpu_va = gpu_va;
			g_bos[i].size = size;
			pthread_mutex_unlock(&g_lock);
			return;
		}
		if (!g_bos[i].used && free_idx < 0)
			free_idx = i;
	}
	if (free_idx >= 0) {
		g_bos[free_idx].used = true;
		g_bos[free_idx].handle = handle;
		g_bos[free_idx].gpu_va = gpu_va;
		g_bos[free_idx].size = size;
	}
	pthread_mutex_unlock(&g_lock);
}

static bool
bo_lookup(uint32_t handle, uint64_t *gpu_va, uint64_t *size)
{
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_BOS; i++) {
		if (g_bos[i].used && g_bos[i].handle == handle) {
			if (gpu_va) *gpu_va = g_bos[i].gpu_va;
			if (size) *size = g_bos[i].size;
			pthread_mutex_unlock(&g_lock);
			return true;
		}
	}
	pthread_mutex_unlock(&g_lock);
	return false;
}

static void
bo_untrack(uint32_t handle)
{
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_BOS; i++) {
		if (g_bos[i].used && g_bos[i].handle == handle) {
			g_bos[i].used = false;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
}

static void
syncobj_record_bo_locked(uint32_t handle, uint32_t bo, bool signaled, bool imported)
{
	int free_idx = -1;
	for (int i = 0; i < HAKIOS_MAX_SYNCOBJS; i++) {
		if (g_syncobjs[i].used && g_syncobjs[i].handle == handle) {
			g_syncobjs[i].last_bo = bo;
			g_syncobjs[i].signaled = signaled;
			g_syncobjs[i].imported = imported;
			return;
		}
		if (!g_syncobjs[i].used && free_idx < 0)
			free_idx = i;
	}
	if (free_idx >= 0) {
		g_syncobjs[free_idx].used = true;
		g_syncobjs[free_idx].handle = handle;
		g_syncobjs[free_idx].last_bo = bo;
		g_syncobjs[free_idx].signaled = signaled;
		g_syncobjs[free_idx].imported = imported;
	}
}

static int
open_dummy_fd(void)
{
	int fd = open("/dev/null", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		fd = open("/dev/null", O_RDWR);
	return fd;
}

int
hakios_drm_open_node(const char *path)
{
	(void)path;
	if (ensure_connection() == MACH_PORT_NULL) {
		errno = ENODEV;
		return -1;
	}
	return open_dummy_fd();
}

int
drmOpenWithType(const char *name, const char *busid, int type)
{
	(void)name;
	(void)busid;
	(void)type;
	return hakios_drm_open_node("/dev/dri/renderD128");
}

int
drmOpen(const char *name, const char *busid)
{
	return drmOpenWithType(name, busid, DRM_NODE_RENDER);
}

int
drmClose(int fd)
{
	if (fd < 0) {
		errno = EBADF;
		return -1;
	}
	return close(fd);
}

drmVersionPtr
drmGetVersion(int fd)
{
	(void)fd;
	if (ensure_connection() == MACH_PORT_NULL)
		return NULL;

	drmVersionPtr v = calloc(1, sizeof(*v));
	if (!v)
		return NULL;

	v->version_major = 1;
	v->version_minor = 2;
	v->version_patchlevel = 0;
	v->name = strdup("panfrost");
	v->name_len = v->name ? (int)strlen(v->name) : 0;
	v->date = strdup("20190815");
	v->date_len = v->date ? (int)strlen(v->date) : 0;
	v->desc = strdup("panfrost hakios");
	v->desc_len = v->desc ? (int)strlen(v->desc) : 0;
	return v;
}

void
drmFreeVersion(drmVersionPtr v)
{
	if (!v)
		return;
	free(v->name);
	free(v->date);
	free(v->desc);
	free(v);
}

int
drmGetCap(int fd, uint64_t capability, uint64_t *value)
{
	(void)fd;
	if (!value) {
		errno = EINVAL;
		return -1;
	}
	switch (capability) {
	case DRM_CAP_DUMB_BUFFER:
	case DRM_CAP_TIMESTAMP_MONOTONIC:
	case DRM_CAP_SYNCOBJ:
		*value = 1;
		return 0;
	case DRM_CAP_PRIME:
		*value = DRM_PRIME_CAP_IMPORT | DRM_PRIME_CAP_EXPORT;
		return 0;
	case DRM_CAP_SYNCOBJ_TIMELINE:
	default:
		*value = 0;
		return 0;
	}
}

int drmGetMagic(int fd, drm_magic_t *magic) { (void)fd; if (magic) *magic = 1; return 0; }
int drmAuthMagic(int fd, drm_magic_t magic) { (void)fd; (void)magic; return 0; }
int drmDropMaster(int fd) { (void)fd; return 0; }
int drmSetMaster(int fd) { (void)fd; return 0; }

static drmDevicePtr
alloc_hakios_device(void)
{
	drmDevicePtr dev = calloc(1, sizeof(*dev));
	if (!dev)
		return NULL;

	dev->nodes = calloc(DRM_NODE_MAX, sizeof(char *));
	dev->businfo.platform = calloc(1, sizeof(drmPlatformBusInfo));
	dev->deviceinfo.platform = calloc(1, sizeof(drmPlatformDeviceInfo));
	if (!dev->nodes || !dev->businfo.platform || !dev->deviceinfo.platform)
		goto fail;

	dev->deviceinfo.platform->compatible = calloc(3, sizeof(char *));
	if (!dev->deviceinfo.platform->compatible)
		goto fail;

	dev->available_nodes = (1 << DRM_NODE_PRIMARY) | (1 << DRM_NODE_RENDER);
	dev->bustype = DRM_BUS_PLATFORM;
	dev->nodes[DRM_NODE_PRIMARY] = strdup("/dev/dri/card0");
	dev->nodes[DRM_NODE_RENDER] = strdup("/dev/dri/renderD128");
	dev->businfo.platform->fullname = strdup("/soc/gpu@13000000");
	dev->deviceinfo.platform->compatible[0] = strdup("arm,mali-valhall-jm");
	dev->deviceinfo.platform->compatible[1] = strdup("arm,mali-g57");
	dev->deviceinfo.platform->compatible[2] = NULL;

	if (!dev->nodes[DRM_NODE_PRIMARY] || !dev->nodes[DRM_NODE_RENDER] ||
	    !dev->businfo.platform->fullname ||
	    !dev->deviceinfo.platform->compatible[0] ||
	    !dev->deviceinfo.platform->compatible[1])
		goto fail;

	return dev;

fail:
	drmFreeDevice(&dev);
	return NULL;
}

int
drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
	(void)flags;
	if (ensure_connection() == MACH_PORT_NULL)
		return 0;
	if (!devices)
		return 1;
	if (max_devices <= 0)
		return 0;

	devices[0] = alloc_hakios_device();
	if (!devices[0])
		return -ENOMEM;
	return 1;
}

int
drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
	(void)fd;
	(void)flags;
	if (!device)
		return -EINVAL;
	if (ensure_connection() == MACH_PORT_NULL)
		return -ENODEV;
	*device = alloc_hakios_device();
	return *device ? 0 : -ENOMEM;
}

int
drmGetDeviceFromDevId(dev_t dev_id, uint32_t flags, drmDevicePtr *device)
{
	(void)dev_id;
	return drmGetDevice2(-1, flags, device);
}

void
drmFreeDevice(drmDevicePtr *device)
{
	if (!device || !*device)
		return;
	drmDevicePtr d = *device;
	if (d->nodes) {
		for (int i = 0; i < DRM_NODE_MAX; i++)
			free(d->nodes[i]);
		free(d->nodes);
	}
	if (d->bustype == DRM_BUS_PLATFORM) {
		if (d->businfo.platform) {
			free(d->businfo.platform->fullname);
			free(d->businfo.platform);
		}
		if (d->deviceinfo.platform) {
			if (d->deviceinfo.platform->compatible) {
				for (int i = 0; d->deviceinfo.platform->compatible[i]; i++)
					free(d->deviceinfo.platform->compatible[i]);
				free(d->deviceinfo.platform->compatible);
			}
			free(d->deviceinfo.platform);
		}
	}
	free(d);
	*device = NULL;
}

void
drmFreeDevices(drmDevicePtr devices[], int count)
{
	if (!devices)
		return;
	for (int i = 0; i < count; i++)
		drmFreeDevice(&devices[i]);
}

int
drmDevicesEqual(drmDevicePtr a, drmDevicePtr b)
{
	if (!a || !b)
		return 0;
	if (a->bustype != b->bustype)
		return 0;
	if (a->nodes && b->nodes &&
	    a->nodes[DRM_NODE_RENDER] && b->nodes[DRM_NODE_RENDER])
		return strcmp(a->nodes[DRM_NODE_RENDER], b->nodes[DRM_NODE_RENDER]) == 0;
	return a->available_nodes == b->available_nodes;
}

char *
drmGetDeviceNameFromFd2(int fd)
{
	(void)fd;
	return strdup("/dev/dri/renderD128");
}

char *
drmGetPrimaryDeviceNameFromFd(int fd)
{
	(void)fd;
	return strdup("/dev/dri/card0");
}

char *
drmGetRenderDeviceNameFromFd(int fd)
{
	(void)fd;
	return strdup("/dev/dri/renderD128");
}

int
drmGetNodeTypeFromFd(int fd)
{
	(void)fd;
	return DRM_NODE_RENDER;
}

int
drmCloseBufferHandle(int fd, uint32_t handle)
{
	(void)fd;
	struct k_panfrost_destroy_bo kreq = { .handle = handle, .pad = 0 };
	int r = call_struct(kPanfrostDestroyBO, &kreq, sizeof(kreq), &kreq, sizeof(kreq));
	bo_untrack(handle);
	return r;
}

int
drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd)
{
	(void)fd;
	(void)flags;
	if (!prime_fd) {
		errno = EINVAL;
		return -1;
	}
	int new_fd = open_dummy_fd();
	if (new_fd < 0)
		return -1;

	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_FDS; i++) {
		if (g_shadow_fds[i].used &&
		    (g_shadow_fds[i].fd == new_fd || fcntl(g_shadow_fds[i].fd, F_GETFD) < 0))
			g_shadow_fds[i].used = false;
	}
	for (int i = 0; i < HAKIOS_MAX_FDS; i++) {
		if (!g_shadow_fds[i].used) {
			g_shadow_fds[i].used = true;
			g_shadow_fds[i].fd = new_fd;
			g_shadow_fds[i].syncobj_handle = 0;
			g_shadow_fds[i].sync_bo = 0;
			g_shadow_fds[i].prime_gem_handle = handle;
			g_shadow_fds[i].signaled = false;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
	*prime_fd = new_fd;
	return 0;
}

int
drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle)
{
	(void)fd;
	if (!handle || prime_fd < 0) {
		errno = EINVAL;
		return -1;
	}
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_FDS; i++) {
		if (g_shadow_fds[i].used && g_shadow_fds[i].fd == prime_fd &&
		    g_shadow_fds[i].prime_gem_handle != 0) {
			*handle = g_shadow_fds[i].prime_gem_handle;
			pthread_mutex_unlock(&g_lock);
			return 0;
		}
	}
	pthread_mutex_unlock(&g_lock);
	errno = ENOENT;
	return -1;
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
	unsigned long nr = request & 0xFFul;
	unsigned long type = (request >> 8) & 0xFFul;

	if (type != DRM_IOCTL_BASE) {
		errno = ENOTTY;
		return -1;
	}

	if (nr == 0x09) { /* DRM_IOCTL_GEM_CLOSE */
		const struct drm_gem_close *c = (const struct drm_gem_close *)arg;
		return c ? drmCloseBufferHandle(fd, c->handle) : (errno = EINVAL, -1);
	}
	if (nr == 0x0c) { /* DRM_IOCTL_GET_CAP */
		struct drm_get_cap *c = (struct drm_get_cap *)arg;
		return c ? drmGetCap(fd, c->capability, &c->value) : (errno = EINVAL, -1);
	}
	if (nr == 0x2d) { /* DRM_IOCTL_PRIME_HANDLE_TO_FD */
		struct drm_prime_handle *p = (struct drm_prime_handle *)arg;
		return p ? drmPrimeHandleToFD(fd, p->handle, p->flags, &p->fd) : (errno = EINVAL, -1);
	}
	if (nr == 0x2e) { /* DRM_IOCTL_PRIME_FD_TO_HANDLE */
		struct drm_prime_handle *p = (struct drm_prime_handle *)arg;
		return p ? drmPrimeFDToHandle(fd, p->fd, &p->handle) : (errno = EINVAL, -1);
	}

	if (nr < DRM_COMMAND_BASE) {
		errno = ENOTTY;
		return -1;
	}

	unsigned long cmd = nr - DRM_COMMAND_BASE;
	switch (cmd) {
	case DRM_PANFROST_GET_PARAM: {
		struct u_panfrost_get_param *u = (struct u_panfrost_get_param *)arg;
		if (!u) { errno = EINVAL; return -1; }
		/* Kernel 1.2 doesn't implement SYSTEM_TIMESTAMP / FREQ (param 41..42) */
		if (u->param >= 41u) {
			errno = EINVAL;
			return -1;
		}
		struct k_panfrost_param kreq = { .param = u->param, .pad = 0, .value = 0 };
		if (call_struct(kPanfrostGetParam, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
			return -1;
		u->value = kreq.value;
		return 0;
	}

	case DRM_PANFROST_CREATE_BO: {
		struct u_panfrost_create_bo *u = (struct u_panfrost_create_bo *)arg;
		if (!u || u->size == 0) { errno = EINVAL; return -1; }
		struct k_panfrost_create_bo kreq = {
			.size = u->size,
			.flags = u->flags,
			.handle = 0,
			.pad = 0,
			.offset = 0,
		};
		/* BoardGPU caps PANFROST_BO_HEAP at 8 MiB; mirror the capped size back so tiler heap.top stays in mapped bounds */
		if ((kreq.flags & 2u /* PANFROST_BO_HEAP */) && kreq.size > HAKIOS_MALI_BO_HEAP_CAP)
			kreq.size = HAKIOS_MALI_BO_HEAP_CAP;
		uint32_t aligned_sz = (kreq.size + HAKIOS_PAGE_SIZE - 1u) & ~(HAKIOS_PAGE_SIZE - 1u);
		if (aligned_sz == 0) aligned_sz = HAKIOS_PAGE_SIZE;
		kreq.size = aligned_sz;

		if (call_struct(kPanfrostCreateBO, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
			return -1;

		u->handle = kreq.handle;
		u->offset = kreq.offset;
		u->size = aligned_sz;
		bo_track(u->handle, u->offset, aligned_sz);
		return 0;
	}

	case DRM_PANFROST_MMAP_BO: {
		struct u_panfrost_mmap_bo *u = (struct u_panfrost_mmap_bo *)arg;
		if (!u) { errno = EINVAL; return -1; }
		struct k_panfrost_mmap_bo kreq = {
			.handle = u->handle,
			.flags = u->flags,
			.offset = 0,
		};
		if (call_struct(kPanfrostMmapBO, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
			return -1;
		u->offset = kreq.offset ? kreq.offset : ((uint64_t)u->handle << 16);
		return 0;
	}

	case DRM_PANFROST_GET_BO_OFFSET: {
		struct u_panfrost_get_bo_offset *u = (struct u_panfrost_get_bo_offset *)arg;
		if (!u) { errno = EINVAL; return -1; }
		uint64_t va = 0;
		if (!bo_lookup(u->handle, &va, NULL)) {
			errno = ENOENT;
			return -1;
		}
		u->offset = va;
		return 0;
	}

	case DRM_PANFROST_WAIT_BO: {
		struct u_panfrost_wait_bo *u = (struct u_panfrost_wait_bo *)arg;
		if (!u) { errno = EINVAL; return -1; }
		struct k_panfrost_wait_bo kreq = {
			.handle = u->handle,
			.pad = 0,
			.timeout_ns = monotonic_ns_to_mach_ns(u->timeout_ns),
		};
		return call_struct(kPanfrostWaitBO, &kreq, sizeof(kreq), &kreq, sizeof(kreq));
	}

	case DRM_PANFROST_SUBMIT: {
		struct u_panfrost_submit *u = (struct u_panfrost_submit *)arg;
		if (!u) { errno = EINVAL; return -1; }
		uint32_t native_syncs[64];
		uint32_t native_cnt = 0;
		uint64_t in_syncs_ptr = u->in_syncs;
		uint32_t in_sync_cnt = u->in_sync_count;
		if (in_sync_cnt > 0 && u->in_syncs != 0 && in_sync_cnt <= 64) {
			const uint32_t *in_arr = (const uint32_t *)(uintptr_t)u->in_syncs;
			bool any_imported = false;
			for (uint32_t s = 0; s < in_sync_cnt; s++) {
				uint32_t imp_bo = 0;
				bool is_imp = false;
				pthread_mutex_lock(&g_lock);
				for (int i = 0; i < HAKIOS_MAX_SYNCOBJS; i++) {
					if (g_syncobjs[i].used && g_syncobjs[i].handle == in_arr[s]) {
						is_imp = g_syncobjs[i].imported;
						imp_bo = g_syncobjs[i].last_bo;
						break;
					}
				}
				pthread_mutex_unlock(&g_lock);
				if (is_imp) {
					any_imported = true;
					if (imp_bo != 0) {
						struct k_panfrost_wait_bo w = {
							.handle = imp_bo,
							.pad = 0,
							.timeout_ns = INT64_MAX,
						};
						call_struct(kPanfrostWaitBO, &w, sizeof(w), &w, sizeof(w));
					}
				} else {
					native_syncs[native_cnt++] = in_arr[s];
				}
			}
			if (any_imported) {
				in_syncs_ptr = native_cnt ? (uint64_t)(uintptr_t)native_syncs : 0ULL;
				in_sync_cnt = native_cnt;
			}
		}
		struct k_panfrost_submit kreq = {
			.jc = u->jc,
			.in_syncs = in_syncs_ptr,
			.in_sync_count = in_sync_cnt,
			.out_sync = u->out_sync,
			.bo_handles = u->bo_handles,
			.bo_handle_count = u->bo_handle_count,
			.requirements = u->requirements,
			.fence = 0,
		};
		__asm__ volatile("dsb sy" ::: "memory");
		int r = call_struct(kPanfrostSubmit, &kreq, sizeof(kreq), &kreq, sizeof(kreq));
		g_sub_calls++;
		if (r == 0) {
			g_sub_ok++;
		} else {
			g_sub_err++;
			g_sub_last_errno = errno;
		}
		if (r == 0 && u->out_sync != 0) {
			uint32_t first_bo = 0;
			if (u->bo_handle_count > 0 && u->bo_handles != 0) {
				const uint32_t *handles = (const uint32_t *)(uintptr_t)u->bo_handles;
				first_bo = handles[0];
			}
			pthread_mutex_lock(&g_lock);
			syncobj_record_bo_locked(u->out_sync, first_bo, false, false);
			pthread_mutex_unlock(&g_lock);
		}
		return r;
	}

	case DRM_PANFROST_MADVISE: {
		struct u_panfrost_madvise *u = (struct u_panfrost_madvise *)arg;
		if (!u) { errno = EINVAL; return -1; }
		struct k_panfrost_madvise kreq = {
			.handle = u->handle,
			.madv = u->madv,
			.retained = 0,
		};
		if (call_struct(kPanfrostMadvise, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
			return -1;
		u->retained = kreq.retained;
		return 0;
	}

	default:
		errno = ENOTTY;
		return -1;
	}
}

int
drmCommandNone(int fd, unsigned long drmCommandIndex)
{
	return drmIoctl(fd, DRM_IO(DRM_COMMAND_BASE + drmCommandIndex), NULL);
}

int
drmCommandRead(int fd, unsigned long drmCommandIndex, void *data, unsigned long size)
{
	(void)size;
	return drmIoctl(fd, _IOC(IOC_OUT, DRM_IOCTL_BASE, DRM_COMMAND_BASE + drmCommandIndex, size), data);
}

int
drmCommandWrite(int fd, unsigned long drmCommandIndex, void *data, unsigned long size)
{
	(void)size;
	return drmIoctl(fd, _IOC(IOC_IN, DRM_IOCTL_BASE, DRM_COMMAND_BASE + drmCommandIndex, size), data);
}

int
drmCommandWriteRead(int fd, unsigned long drmCommandIndex, void *data, unsigned long size)
{
	(void)size;
	return drmIoctl(fd, _IOC(IOC_INOUT, DRM_IOCTL_BASE, DRM_COMMAND_BASE + drmCommandIndex, size), data);
}

int
drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle)
{
	(void)fd;
	if (!handle) { errno = EINVAL; return -1; }
	struct k_panfrost_syncobj_create kreq = { .flags = flags, .handle = 0 };
	if (call_struct(kPanfrostSyncobjCreate, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
		return -errno;
	*handle = kreq.handle;
	pthread_mutex_lock(&g_lock);
	syncobj_record_bo_locked(kreq.handle, 0, (flags & DRM_SYNCOBJ_CREATE_SIGNALED) != 0, false);
	pthread_mutex_unlock(&g_lock);
	return 0;
}

int
drmSyncobjDestroy(int fd, uint32_t handle)
{
	(void)fd;
	struct k_panfrost_syncobj_handle kreq = { .handle = handle, .pad = 0 };
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_SYNCOBJS; i++) {
		if (g_syncobjs[i].used && g_syncobjs[i].handle == handle) {
			g_syncobjs[i].used = false;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
	if (call_struct(kPanfrostSyncobjDestroy, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
		return -errno;
	return 0;
}

int
drmSyncobjReset(int fd, const uint32_t *handles, uint32_t handle_count)
{
	(void)fd;
	struct k_panfrost_syncobj_array kreq = {
		.handles = (uint64_t)(uintptr_t)handles,
		.count_handles = handle_count,
		.pad = 0,
	};
	pthread_mutex_lock(&g_lock);
	for (uint32_t j = 0; j < handle_count; j++) {
		for (int i = 0; i < HAKIOS_MAX_SYNCOBJS; i++) {
			if (g_syncobjs[i].used && g_syncobjs[i].handle == handles[j]) {
				g_syncobjs[i].last_bo = 0;
				g_syncobjs[i].signaled = false;
				g_syncobjs[i].imported = false;
			}
		}
	}
	pthread_mutex_unlock(&g_lock);
	if (call_struct(kPanfrostSyncobjReset, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
		return -errno;
	return 0;
}

int
drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t handle_count)
{
	(void)fd;
	(void)handles;
	(void)handle_count;
	return 0;
}

int
drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles,
               int64_t timeout_nsec, unsigned flags, uint32_t *first_signaled)
{
	(void)fd;
	if (!handles || num_handles == 0) {
		errno = EINVAL;
		return -EINVAL;
	}

	int64_t mach_timeout = monotonic_ns_to_mach_ns(timeout_nsec);
	uint32_t native_handles[64];
	uint32_t native_idx[64];
	unsigned native_cnt = 0;
	bool wait_all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0;
	int first_imp_signaled = -1;

	for (unsigned h = 0; h < num_handles; h++) {
		uint32_t snap_bo = 0;
		bool is_imp = false;
		bool imp_sig = false;
		pthread_mutex_lock(&g_lock);
		for (int i = 0; i < HAKIOS_MAX_SYNCOBJS; i++) {
			if (g_syncobjs[i].used && g_syncobjs[i].handle == handles[h]) {
				snap_bo = g_syncobjs[i].last_bo;
				is_imp = g_syncobjs[i].imported;
				imp_sig = g_syncobjs[i].signaled;
				break;
			}
		}
		pthread_mutex_unlock(&g_lock);
		if (is_imp) {
			if (snap_bo != 0) {
				struct k_panfrost_wait_bo w = {
					.handle = snap_bo,
					.pad = 0,
					.timeout_ns = mach_timeout,
				};
				if (call_struct(kPanfrostWaitBO, &w, sizeof(w), &w, sizeof(w)) < 0) {
					if (wait_all)
						return -errno;
					continue;
				}
			} else if (!imp_sig) {
				if (wait_all) {
					errno = ETIME;
					return -ETIME;
				}
				continue;
			}
			if (first_imp_signaled < 0)
				first_imp_signaled = (int)h;
			if (!wait_all) {
				if (first_signaled)
					*first_signaled = (uint32_t)h;
				return 0;
			}
		} else if (native_cnt < 64) {
			native_handles[native_cnt] = handles[h];
			native_idx[native_cnt] = h;
			native_cnt++;
		}
	}

	if (native_cnt == 0) {
		if (first_signaled && first_imp_signaled >= 0)
			*first_signaled = (uint32_t)first_imp_signaled;
		return 0;
	}

	struct k_panfrost_syncobj_wait kreq = {
		.handles = (uint64_t)(uintptr_t)native_handles,
		.timeout_ns = mach_timeout,
		.count_handles = native_cnt,
		.flags = flags,
		.first_signaled = 0,
		.pad = 0,
	};
	if (call_struct(kPanfrostSyncobjWait, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0) {
		if (errno == ETIMEDOUT)
			errno = ETIME;
		return -errno;
	}
	if (first_signaled)
		*first_signaled = kreq.first_signaled < native_cnt ? native_idx[kreq.first_signaled] : 0;
	return 0;
}

int
drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points,
                       unsigned num_handles,
                       int64_t timeout_nsec, unsigned flags,
                       uint32_t *first_signaled)
{
	(void)points;
	return drmSyncobjWait(fd, handles, num_handles, timeout_nsec, flags, first_signaled);
}

int
drmSyncobjExportSyncFile(int fd, uint32_t handle, int *sync_file_fd)
{
	(void)fd;
	if (!sync_file_fd) { errno = EINVAL; return -EINVAL; }

	int new_fd = open_dummy_fd();
	if (new_fd < 0)
		return -errno;

	uint32_t bo = 0;
	bool signaled = true;
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_SYNCOBJS; i++) {
		if (g_syncobjs[i].used && g_syncobjs[i].handle == handle) {
			bo = g_syncobjs[i].last_bo;
			signaled = g_syncobjs[i].signaled;
			break;
		}
	}
	for (int i = 0; i < HAKIOS_MAX_FDS; i++) {
		if (g_shadow_fds[i].used &&
		    (g_shadow_fds[i].fd == new_fd || fcntl(g_shadow_fds[i].fd, F_GETFD) < 0))
			g_shadow_fds[i].used = false;
	}
	for (int i = 0; i < HAKIOS_MAX_FDS; i++) {
		if (!g_shadow_fds[i].used) {
			g_shadow_fds[i].used = true;
			g_shadow_fds[i].fd = new_fd;
			g_shadow_fds[i].syncobj_handle = handle;
			g_shadow_fds[i].sync_bo = bo;
			g_shadow_fds[i].prime_gem_handle = 0;
			g_shadow_fds[i].signaled = signaled;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
	*sync_file_fd = new_fd;
	return 0;
}

int
drmSyncobjImportSyncFile(int fd, uint32_t handle, int sync_file_fd)
{
	(void)fd;
	if (sync_file_fd < 0) { errno = EINVAL; return -EINVAL; }

	uint32_t bo = 0;
	bool signaled = true;
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_FDS; i++) {
		if (g_shadow_fds[i].used && g_shadow_fds[i].fd == sync_file_fd) {
			bo = g_shadow_fds[i].sync_bo;
			signaled = g_shadow_fds[i].signaled;
			break;
		}
	}
	syncobj_record_bo_locked(handle, bo, signaled, true);
	pthread_mutex_unlock(&g_lock);
	return 0;
}

int
drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd)
{
	return drmSyncobjExportSyncFile(fd, handle, obj_fd);
}

int
drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle)
{
	if (!handle) { errno = EINVAL; return -EINVAL; }
	uint32_t new_h = 0;
	int r = drmSyncobjCreate(fd, DRM_SYNCOBJ_CREATE_SIGNALED, &new_h);
	if (r < 0)
		return r;
	r = drmSyncobjImportSyncFile(fd, new_h, obj_fd);
	if (r < 0) {
		drmSyncobjDestroy(fd, new_h);
		return r;
	}
	*handle = new_h;
	return 0;
}

int
drmSyncobjTransfer(int fd,
                   uint32_t dst_handle, uint64_t dst_point,
                   uint32_t src_handle, uint64_t src_point,
                   uint32_t flags)
{
	(void)fd; (void)dst_handle; (void)dst_point;
	(void)src_handle; (void)src_point; (void)flags;
	return 0;
}

void *
hakios_drm_bo_mmap(int fd, uint32_t handle, off_t bo_offset, size_t size)
{
	(void)size;
	io_connect_t conn = ensure_connection();
	if (conn == MACH_PORT_NULL) {
		errno = ENODEV;
		return MAP_FAILED;
	}

	struct k_panfrost_mmap_bo kreq = { .handle = handle, .flags = 0, .offset = 0 };
	if (call_struct(kPanfrostMmapBO, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
		return MAP_FAILED;

	/* Reuse existing mapping for this BO handle if already mapped. */
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_MAPS; i++) {
		if (g_maps[i].used && g_maps[i].handle == handle) {
			void *ret = (void *)((uintptr_t)g_maps[i].base + (uintptr_t)bo_offset);
			pthread_mutex_unlock(&g_lock);
			return ret;
		}
	}
	pthread_mutex_unlock(&g_lock);

	mach_vm_address_t addr = 0;
	mach_vm_size_t mapped_size = 0;
	kern_return_t kr = IOConnectMapMemory(conn, handle, mach_task_self(),
	                                      &addr, &mapped_size, kIOMapAnywhere);
	if (kr != KERN_SUCCESS || addr == 0) {
		errno = kr_to_errno(kr);
		return MAP_FAILED;
	}

	pthread_mutex_lock(&g_lock);
	int free_idx = -1;
	for (int i = 0; i < HAKIOS_MAX_MAPS; i++) {
		if (!g_maps[i].used) {
			free_idx = i;
			break;
		}
	}
	if (free_idx >= 0) {
		g_maps[free_idx].used = true;
		g_maps[free_idx].handle = handle;
		g_maps[free_idx].base = addr;
		g_maps[free_idx].size = mapped_size;
	}
	pthread_mutex_unlock(&g_lock);
	(void)fd;

	return (void *)((uintptr_t)addr + (uintptr_t)bo_offset);
}

int
hakios_drm_munmap(void *addr, size_t size)
{
	if (!addr)
		return 0;

	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < HAKIOS_MAX_MAPS; i++) {
		if (!g_maps[i].used)
			continue;
		uintptr_t a = (uintptr_t)addr;
		uintptr_t b = (uintptr_t)g_maps[i].base;
		if (a >= b && a < b + (uintptr_t)g_maps[i].size) {
			uint32_t handle = g_maps[i].handle;
			mach_vm_address_t base = g_maps[i].base;
			g_maps[i].used = false;
			io_connect_t conn = g_conn;
			pthread_mutex_unlock(&g_lock);
			if (conn != MACH_PORT_NULL)
				IOConnectUnmapMemory(conn, handle, mach_task_self(), base);
			return 0;
		}
	}
	pthread_mutex_unlock(&g_lock);
	return munmap(addr, size);
}

int
hakios_drm_import_iosurface(int fd, uint32_t surface_id, uint32_t flags,
                            struct hakios_panfrost_iosurface *out)
{
	(void)fd;
	if (!out) { errno = EINVAL; return -1; }
	struct hakios_panfrost_iosurface kreq;
	memset(&kreq, 0, sizeof(kreq));
	kreq.surface_id = surface_id;
	kreq.flags = flags;
	if (call_struct(kPanfrostImportIOSurface, &kreq, sizeof(kreq), &kreq, sizeof(kreq)) < 0)
		return -1;
	*out = kreq;
	bo_track(kreq.handle, kreq.gpu_va, kreq.size);
	return 0;
}

void
hakios_drm_get_stats(uint32_t *sub_calls, uint32_t *sub_ok,
                     uint32_t *sub_err, int *last_errno)
{
	if (sub_calls) *sub_calls = g_sub_calls;
	if (sub_ok) *sub_ok = g_sub_ok;
	if (sub_err) *sub_err = g_sub_err;
	if (last_errno) *last_errno = g_sub_last_errno;
}
