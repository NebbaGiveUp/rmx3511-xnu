/* Minimal xf86drmMode stub for Darwin/hakios Mesa build. */
#ifndef _XF86DRM_MODE_H_
#define _XF86DRM_MODE_H_

#include <stdint.h>
#include <xf86drm.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _drmModeRes {
	int count_fbs;
	uint32_t *fbs;
	int count_crtcs;
	uint32_t *crtcs;
	int count_connectors;
	uint32_t *connectors;
	int count_encoders;
	uint32_t *encoders;
	uint32_t min_width, max_width;
	uint32_t min_height, max_height;
} drmModeRes, *drmModeResPtr;

static inline void drmModeFreeResources(drmModeResPtr ptr) { (void)ptr; }

#ifdef __cplusplus
}
#endif

#endif
