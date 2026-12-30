#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	STUDIOKEY_CAMERA_AUTO = 0,
	STUDIOKEY_CAMERA_LOGITECH_BRIO_100 = 1,
	STUDIOKEY_CAMERA_LOGITECH_C920_BRIO = 2,
	STUDIOKEY_CAMERA_ELGATO_FACECAM = 3,
	STUDIOKEY_CAMERA_DSLR_CLEAN_HDMI = 4,
} studiokey_camera_profile_t;

typedef struct {
	/* Screen color (linear-ish normalized 0..1 RGB) */
	float screen_r;
	float screen_g;
	float screen_b;

	/*
	 * 2D Quadratic Virtual Clean Plate coefficients:
	 *   val(u, v) = c[0] + c[1]*u + c[2]*v + c[3]*u*u + c[4]*u*v + c[5]*v*v
	 * where u = x - 0.5, v = y - 0.5 in [-0.5, 0.5].
	 * Models lens vignetting + uneven green screen lighting per channel.
	 */
	float poly_r[6];
	float poly_g[6];
	float poly_b[6];
	bool has_poly_model;

	/* Keying & Matte parameters */
	float screen_balance;      /* 0..1: R vs B weighting in screen difference */
	float clip_black;          /* 0..1: Pure background cutoff (edge matte floor) */
	float clip_white;          /* 0..1: Solid foreground cutoff (edge matte ceiling) */
	float core_choke;          /* 0..1: Core matte tightening for solid interior */
	float core_softness;       /* 0..1: Core-to-edge matte blend smoothness */
	float edge_gamma;          /* 0.3..2.5: Fine hair & semi-transparent edge curve */

	/* Webcam / Logitech Brio 100 MJPEG & 4:2:0/4:2:2 Chroma Compensation */
	float chroma_smooth;       /* 0..1: Luma-guided bilateral chroma reconstruction */
	float edge_defringe;       /* 0..1: Inward color pull to kill 1px green/dark halo */
	float alpha_feather;       /* 0..3: Sub-pixel edge anti-aliasing */

	/* Broadcast Despill (Ultimatte / Keylight color-difference) */
	float despill_strength;    /* 0..1.5 */
	float despill_balance;     /* 0..1: Red vs Blue limit bias (preserves skin warmth) */
	float despill_luma_restore;/* 0..1: Restores brightness lost when clamping green */

	/* Diagnostics reported back to user */
	float green_coverage_pct;  /* % of frame detected as green screen */
	float lighting_evenness;   /* 0..100 score of screen lighting uniformity */
	float measured_noise;      /* Estimated chroma noise / MJPEG blockiness */
	bool success;
	char status_msg[256];
} studiokey_analysis_result_t;

/*
 * Analyzes an RGBA8 frame (width x height, stride in bytes) to automatically
 * detect the green screen, fit a 2D quadratic lighting/vignetting model,
 * estimate webcam chroma compression noise, and compute optimal broadcast
 * keying parameters.
 */
void studiokey_analyze_frame(const uint8_t *rgba, uint32_t width,
			     uint32_t height, uint32_t linesize,
			     studiokey_camera_profile_t camera_profile,
			     bool is_clean_plate_only,
			     studiokey_analysis_result_t *out);

/*
 * Applies a fast 3x3 edge-preserving denoise to a captured RGBA8 clean plate
 * in-place so webcam sensor grain is not baked into the per-pixel IBK reference.
 */
void studiokey_denoise_clean_plate(uint8_t *rgba, uint32_t width,
				   uint32_t height, uint32_t linesize);

#ifdef __cplusplus
}
#endif
