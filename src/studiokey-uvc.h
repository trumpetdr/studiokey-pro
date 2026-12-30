#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	bool available;
	char device_name[128];
	uint16_t vendor_id;
	uint16_t product_id;

	/* Hardware min/max ranges queried directly from the webcam */
	int32_t exposure_min, exposure_max, exposure_cur;
	int32_t wb_min, wb_max, wb_cur;
	int32_t sharpness_min, sharpness_max, sharpness_cur;
	int32_t gain_min, gain_max, gain_cur;

	bool auto_exposure;
	bool auto_wb;
} studiokey_uvc_state_t;

typedef struct studiokey_uvc studiokey_uvc_t;

/*
 * Opens a non-exclusive UVC control handle to the connected webcam (prefers
 * Logitech UVC webcams such as Brio 100, then any UVC camera). Works live
 * while OBS is actively streaming from the camera.
 */
studiokey_uvc_t *studiokey_uvc_open(void);
void studiokey_uvc_close(studiokey_uvc_t *uvc);

/* Queries current hardware settings and valid min/max ranges */
bool studiokey_uvc_read_state(studiokey_uvc_t *uvc, studiokey_uvc_state_t *out);

/*
 * ONE-CLICK STUDIO CAMERA OPTIMIZATION:
 *  1. Reads the camera's current auto exposure & white balance so lighting matches.
 *  2. Disables Auto Exposure, Auto White Balance, Low-Light FPS drop, and Backlight Comp.
 *  3. Locks Exposure, White Balance, and Gain.
 *  4. Lowers Sharpness to ~20% to eliminate artificial hair/edge halo ringing.
 */
bool studiokey_uvc_auto_optimize_for_greenscreen(studiokey_uvc_t *uvc,
						 studiokey_uvc_state_t *out_state);

/* Restores Auto Exposure & Auto White Balance (handy after streaming for Zoom/calls) */
bool studiokey_uvc_restore_auto(studiokey_uvc_t *uvc,
				studiokey_uvc_state_t *out_state);

/* Live manual adjustments from the unified StudioKey Pro UI (0.0 .. 1.0 normalized) */
bool studiokey_uvc_set_exposure_norm(studiokey_uvc_t *uvc, float norm_0_1);
bool studiokey_uvc_set_wb_kelvin(studiokey_uvc_t *uvc, int32_t kelvin);
bool studiokey_uvc_set_sharpness_norm(studiokey_uvc_t *uvc, float norm_0_1);
bool studiokey_uvc_set_gain_norm(studiokey_uvc_t *uvc, float norm_0_1);

/* Helper conversions between normalized 0..1 sliders and hardware units */
float studiokey_uvc_get_exposure_norm(const studiokey_uvc_state_t *st);
float studiokey_uvc_get_sharpness_norm(const studiokey_uvc_state_t *st);
float studiokey_uvc_get_gain_norm(const studiokey_uvc_state_t *st);

#ifdef __cplusplus
}
#endif
