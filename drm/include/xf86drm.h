/*
 * Hakios Panfrost DRM user-space header for Darwin arm64.
 * Provides standard libdrm API subset + hakios memory-map / IOSurface extensions.
 */
#ifndef _XF86DRM_H_
#define _XF86DRM_H_

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <drm-uapi/drm.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DRM_DIR_NAME "/dev/dri"
#define DRM_DEV_NAME "%s/card%d"
#define DRM_RENDER_DEV_NAME "%s/renderD%d"

#define DRM_NODE_PRIMARY 0
#define DRM_NODE_CONTROL 1
#define DRM_NODE_RENDER  2
#define DRM_NODE_MAX     3

#define DRM_BUS_PCI       0
#define DRM_BUS_USB       1
#define DRM_BUS_PLATFORM  2
#define DRM_BUS_HOST1X    3

#define DRM_DEVICE_GET_PCI_REVISION (1 << 0)

#ifndef DRM_CLOEXEC
#define DRM_CLOEXEC O_CLOEXEC
#endif
#ifndef DRM_RDWR
#define DRM_RDWR O_RDWR
#endif

typedef struct _drmVersion {
	int version_major;
	int version_minor;
	int version_patchlevel;
	int name_len;
	char *name;
	int date_len;
	char *date;
	int desc_len;
	char *desc;
} drmVersion, *drmVersionPtr;

typedef struct _drmPciBusInfo {
	uint16_t domain;
	uint8_t bus;
	uint8_t dev;
	uint8_t func;
} drmPciBusInfo, *drmPciBusInfoPtr;

typedef struct _drmPciDeviceInfo {
	uint16_t vendor_id;
	uint16_t device_id;
	uint16_t subvendor_id;
	uint16_t subdevice_id;
	uint8_t revision_id;
} drmPciDeviceInfo, *drmPciDeviceInfoPtr;

typedef struct _drmPlatformBusInfo {
	char *fullname;
} drmPlatformBusInfo, *drmPlatformBusInfoPtr;

typedef struct _drmPlatformDeviceInfo {
	char **compatible;
} drmPlatformDeviceInfo, *drmPlatformDeviceInfoPtr;

typedef struct _drmHost1xBusInfo {
	char *fullname;
} drmHost1xBusInfo, *drmHost1xBusInfoPtr;

typedef struct _drmHost1xDeviceInfo {
	char **compatible;
} drmHost1xDeviceInfo, *drmHost1xDeviceInfoPtr;

typedef struct _drmDevice {
	char **nodes;
	int available_nodes;
	int bustype;
	union {
		drmPciBusInfoPtr pci;
		drmPlatformBusInfoPtr platform;
		drmHost1xBusInfoPtr host1x;
	} businfo;
	union {
		drmPciDeviceInfoPtr pci;
		drmPlatformDeviceInfoPtr platform;
		drmHost1xDeviceInfoPtr host1x;
	} deviceinfo;
} drmDevice, *drmDevicePtr;

int drmIoctl(int fd, unsigned long request, void *arg);
int drmCommandNone(int fd, unsigned long drmCommandIndex);
int drmCommandRead(int fd, unsigned long drmCommandIndex, void *data, unsigned long size);
int drmCommandWrite(int fd, unsigned long drmCommandIndex, void *data, unsigned long size);
int drmCommandWriteRead(int fd, unsigned long drmCommandIndex, void *data, unsigned long size);

int drmOpenWithType(const char *name, const char *busid, int type);
int drmOpen(const char *name, const char *busid);
int drmClose(int fd);

drmVersionPtr drmGetVersion(int fd);
void drmFreeVersion(drmVersionPtr v);

int drmGetCap(int fd, uint64_t capability, uint64_t *value);
int drmGetMagic(int fd, drm_magic_t *magic);
int drmAuthMagic(int fd, drm_magic_t magic);
int drmDropMaster(int fd);
int drmSetMaster(int fd);

int drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices);
int drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device);
int drmGetDeviceFromDevId(dev_t dev_id, uint32_t flags, drmDevicePtr *device);
void drmFreeDevice(drmDevicePtr *device);
void drmFreeDevices(drmDevicePtr devices[], int count);
int drmDevicesEqual(drmDevicePtr a, drmDevicePtr b);
char *drmGetDeviceNameFromFd2(int fd);
char *drmGetPrimaryDeviceNameFromFd(int fd);
char *drmGetRenderDeviceNameFromFd(int fd);
int drmGetNodeTypeFromFd(int fd);

int drmCloseBufferHandle(int fd, uint32_t handle);
int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd);
int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle);

int drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle);
int drmSyncobjDestroy(int fd, uint32_t handle);
int drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd);
int drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle);
int drmSyncobjImportSyncFile(int fd, uint32_t handle, int sync_file_fd);
int drmSyncobjExportSyncFile(int fd, uint32_t handle, int *sync_file_fd);
int drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles,
                   int64_t timeout_nsec, unsigned flags,
                   uint32_t *first_signaled);
int drmSyncobjReset(int fd, const uint32_t *handles, uint32_t handle_count);
int drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t handle_count);
int drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points,
                           unsigned num_handles,
                           int64_t timeout_nsec, unsigned flags,
                           uint32_t *first_signaled);
int drmSyncobjTransfer(int fd,
                       uint32_t dst_handle, uint64_t dst_point,
                       uint32_t src_handle, uint64_t src_point,
                       uint32_t flags);

/* Hakios-specific helpers (not part of upstream libdrm): */
struct hakios_panfrost_iosurface {
	uint32_t surface_id;
	uint32_t flags;
	uint32_t handle;
	uint32_t row_bytes;
	uint64_t gpu_va;
	uint64_t size;
	uint32_t offset;
	uint32_t width;
	uint32_t height;
	uint32_t pixel_format;
};

int hakios_drm_open_node(const char *path);
void *hakios_drm_bo_mmap(int fd, uint32_t handle, off_t bo_offset, size_t size);
int hakios_drm_munmap(void *addr, size_t size);
int hakios_drm_import_iosurface(int fd, uint32_t surface_id, uint32_t flags,
                                struct hakios_panfrost_iosurface *out);
void hakios_drm_get_stats(uint32_t *sub_calls, uint32_t *sub_ok,
                          uint32_t *sub_err, int *last_errno);


uint64_t hakios_drm_bo_size(int fd, uint32_t handle);

#ifdef __cplusplus
}
#endif

#endif /* _XF86DRM_H_ */
