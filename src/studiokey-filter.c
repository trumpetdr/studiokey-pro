#include <obs-module.h>
#include <graphics/graphics.h>
#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <util/dstr.h>
#include <util/platform.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "studiokey-analyzer.h"
#include "studiokey-uvc.h"

/* Setting keys */
#define S_CAMERA_PROFILE      "camera_profile"
#define S_STATUS_TEXT         "status_text"
#define S_AUTO_KEY_BTN        "auto_key_btn"
#define S_CLEAN_PLATE_BTN     "clean_plate_btn"
#define S_CLEAR_PLATE_BTN     "clear_plate_btn"
#define S_RESTORE_CAM_BTN     "restore_cam_btn"
#define S_VIEW_MODE           "view_mode"

/* Live Hardware Camera Control keys */
#define S_CAM_GROUP           "cam_group"
#define S_CAM_LOCK_ENABLED    "cam_lock_enabled"
#define S_CAM_EXPOSURE        "cam_exposure"
#define S_CAM_WB_KELVIN       "cam_wb_kelvin"
#define S_CAM_SHARPNESS       "cam_sharpness"
#define S_CAM_GAIN            "cam_gain"

/* Keying & Matte keys */
#define S_KEY_GROUP           "key_group"
#define S_SCREEN_R            "screen_r"
#define S_SCREEN_G            "screen_g"
#define S_SCREEN_B            "screen_b"
#define S_SCREEN_BALANCE      "screen_balance"
#define S_CLIP_BLACK          "clip_black"
#define S_CLIP_WHITE          "clip_white"
#define S_CORE_CHOKE          "core_choke"
#define S_CORE_SOFTNESS       "core_softness"
#define S_EDGE_GAMMA          "edge_gamma"

#define S_CHROMA_SMOOTH       "chroma_smooth"
#define S_EDGE_DEFRINGE       "edge_defringe"
#define S_ALPHA_FEATHER       "alpha_feather"

#define S_DESPILL_STRENGTH    "despill_strength"
#define S_DESPILL_BALANCE     "despill_balance"
#define S_DESPILL_LUMA        "despill_luma"

/* Light Wrap keys */
#define S_WRAP_GROUP          "wrap_group"
#define S_LIGHT_WRAP_SOURCE   "light_wrap_source"
#define S_LIGHT_WRAP_STRENGTH "light_wrap_strength"
#define S_LIGHT_WRAP_RADIUS   "light_wrap_radius"

#define S_USE_POLY_MODEL      "use_poly_model"
#define S_POLY_R_FMT          "poly_r_%d"
#define S_POLY_G_FMT          "poly_g_%d"
#define S_POLY_B_FMT          "poly_b_%d"

/* Clean plate disk format magic */
#define SKCP_MAGIC 0x50434B53 /* 'SKCP' */

typedef struct {
	uint32_t magic;
	uint32_t width;
	uint32_t height;
} skcp_header_t;

struct studiokey_data {
	obs_source_t *context;

	gs_effect_t *effect;
	gs_eparam_t *ep_image;
	gs_eparam_t *ep_clean_plate;
	gs_eparam_t *ep_bg_image;
	gs_eparam_t *ep_texel_size;
	gs_eparam_t *ep_screen_color;
	gs_eparam_t *ep_poly_r0;
	gs_eparam_t *ep_poly_r1;
	gs_eparam_t *ep_poly_g0;
	gs_eparam_t *ep_poly_g1;
	gs_eparam_t *ep_poly_b0;
	gs_eparam_t *ep_poly_b1;
	gs_eparam_t *ep_flags;
	gs_eparam_t *ep_matte_params;
	gs_eparam_t *ep_core_params;
	gs_eparam_t *ep_webcam_params;
	gs_eparam_t *ep_despill_params;
	gs_eparam_t *ep_wrap_params;
	gs_eparam_t *ep_view_mode;

	/* Hardware UVC camera controller (no Logi Tune required) */
	studiokey_uvc_t *uvc;
	studiokey_uvc_state_t uvc_state;
	bool cam_lock_enabled;
	float last_cam_exposure;
	int32_t last_cam_wb;
	float last_cam_sharpness;
	float last_cam_gain;
	bool suppress_uvc_write;

	/* Offscreen capture resources (only used on button click) */
	gs_texrender_t *capture_render;
	gs_stagesurf_t *stage_surf;
	uint32_t stage_w;
	uint32_t stage_h;

	/* Per-pixel Clean Plate GPU texture + 1x1 Metal-safe fallback */
	gs_texture_t *clean_plate_tex;
	gs_texture_t *dummy_tex;
	bool has_clean_plate;

	/* Downsampled background texture for real-time Light Wrap */
	gs_texrender_t *bg_render;
	char *bg_source_name;
	float light_wrap_strength;
	float light_wrap_radius;

	/* One-shot action flags & camera settle countdown */
	volatile bool pending_auto_analyze;
	volatile bool pending_clean_plate;
	volatile bool pending_clear_plate;
	int settle_frames_remaining;

	/* Active keying parameters */
	studiokey_camera_profile_t camera_profile;
	int view_mode;
	float screen_r, screen_g, screen_b;
	float screen_balance;
	float clip_black, clip_white;
	float core_choke, core_softness, edge_gamma;
	float chroma_smooth, edge_defringe, alpha_feather;
	float despill_strength, despill_balance, despill_luma;
	bool use_poly_model;
	float poly_r[6], poly_g[6], poly_b[6];
	char status_msg[256];
};

static void ensure_uvc_open(struct studiokey_data *ctx)
{
	if (!ctx->uvc) {
		ctx->uvc = studiokey_uvc_open();
		if (ctx->uvc) {
			studiokey_uvc_read_state(ctx->uvc, &ctx->uvc_state);
			blog(LOG_INFO,
			     "[StudioKey Pro] Connected to UVC camera: %s (%04X:%04X)",
			     ctx->uvc_state.device_name,
			     ctx->uvc_state.vendor_id,
			     ctx->uvc_state.product_id);
		}
	}
}

static void sync_uvc_state_to_settings(struct studiokey_data *ctx,
				       const studiokey_uvc_state_t *st,
				       const char *status_override)
{
	obs_data_t *s = obs_source_get_settings(ctx->context);
	if (!s)
		return;

	ctx->suppress_uvc_write = true;

	if (st && st->available) {
		float exp_n = studiokey_uvc_get_exposure_norm(st);
		float sh_n = studiokey_uvc_get_sharpness_norm(st);
		float g_n = studiokey_uvc_get_gain_norm(st);

		obs_data_set_double(s, S_CAM_EXPOSURE, exp_n);
		obs_data_set_int(s, S_CAM_WB_KELVIN, st->wb_cur);
		obs_data_set_double(s, S_CAM_SHARPNESS, sh_n);
		obs_data_set_double(s, S_CAM_GAIN, g_n);

		ctx->last_cam_exposure = exp_n;
		ctx->last_cam_wb = st->wb_cur;
		ctx->last_cam_sharpness = sh_n;
		ctx->last_cam_gain = g_n;
	}

	if (status_override && *status_override)
		obs_data_set_string(s, S_STATUS_TEXT, status_override);

	obs_source_update(ctx->context, s);
	obs_data_release(s);
	ctx->suppress_uvc_write = false;
	obs_source_update_properties(ctx->context);
}

static void save_clean_plate_to_disk(const uint8_t *rgba, uint32_t w,
				     uint32_t h, uint32_t linesize)
{
	char *dir = obs_module_config_path("");
	if (!dir)
		return;
	os_mkdirs(dir);
	bfree(dir);

	char *path = obs_module_config_path("clean_plate.skcp");
	if (!path)
		return;

	FILE *fp = os_fopen(path, "wb");
	if (fp) {
		skcp_header_t hdr = {SKCP_MAGIC, w, h};
		fwrite(&hdr, sizeof(hdr), 1, fp);
		for (uint32_t y = 0; y < h; y++) {
			fwrite(rgba + (size_t)y * linesize, 1, (size_t)w * 4, fp);
		}
		fclose(fp);
		blog(LOG_INFO, "[StudioKey Pro] Saved clean plate (%ux%u) to %s",
		     w, h, path);
	}
	bfree(path);
}

static void load_clean_plate_from_disk(struct studiokey_data *ctx)
{
	char *path = obs_module_config_path("clean_plate.skcp");
	if (!path)
		return;

	FILE *fp = os_fopen(path, "rb");
	if (!fp) {
		bfree(path);
		return;
	}

	skcp_header_t hdr;
	if (fread(&hdr, sizeof(hdr), 1, fp) == 1 && hdr.magic == SKCP_MAGIC &&
	    hdr.width >= 16 && hdr.width <= 7680 && hdr.height >= 16 &&
	    hdr.height <= 4320) {
		size_t sz = (size_t)hdr.width * hdr.height * 4;
		uint8_t *buf = (uint8_t *)malloc(sz);
		if (buf && fread(buf, 1, sz, fp) == sz) {
			const uint8_t *planes[1] = {buf};
			obs_enter_graphics();
			if (ctx->clean_plate_tex)
				gs_texture_destroy(ctx->clean_plate_tex);
			ctx->clean_plate_tex = gs_texture_create(
				hdr.width, hdr.height, GS_RGBA, 1, planes, 0);
			obs_leave_graphics();
			ctx->has_clean_plate = (ctx->clean_plate_tex != NULL);
			blog(LOG_INFO,
			     "[StudioKey Pro] Restored saved clean plate (%ux%u)",
			     hdr.width, hdr.height);
		}
		free(buf);
	}

	fclose(fp);
	bfree(path);
}

static void delete_clean_plate_on_disk(void)
{
	char *path = obs_module_config_path("clean_plate.skcp");
	if (path) {
		os_unlink(path);
		bfree(path);
	}
}

static void apply_analysis_to_settings(struct studiokey_data *ctx,
				       const studiokey_analysis_result_t *res)
{
	obs_data_t *s = obs_source_get_settings(ctx->context);
	if (!s)
		return;

	ctx->suppress_uvc_write = true;

	char full_status[256];
	if (res->success && ctx->uvc_state.available) {
		snprintf(full_status, sizeof(full_status),
			 "%s | Cam Locked (%s, %dK)",
			 res->status_msg, ctx->uvc_state.device_name,
			 ctx->uvc_state.wb_cur);
	} else {
		snprintf(full_status, sizeof(full_status), "%s",
			 res->status_msg);
	}
	obs_data_set_string(s, S_STATUS_TEXT, full_status);

	if (res->success) {
		obs_data_set_double(s, S_SCREEN_R, res->screen_r);
		obs_data_set_double(s, S_SCREEN_G, res->screen_g);
		obs_data_set_double(s, S_SCREEN_B, res->screen_b);
		obs_data_set_double(s, S_SCREEN_BALANCE, res->screen_balance);
		obs_data_set_double(s, S_CLIP_BLACK, res->clip_black);
		obs_data_set_double(s, S_CLIP_WHITE, res->clip_white);
		obs_data_set_double(s, S_CORE_CHOKE, res->core_choke);
		obs_data_set_double(s, S_CORE_SOFTNESS, res->core_softness);
		obs_data_set_double(s, S_EDGE_GAMMA, res->edge_gamma);
		obs_data_set_double(s, S_CHROMA_SMOOTH, res->chroma_smooth);
		obs_data_set_double(s, S_EDGE_DEFRINGE, res->edge_defringe);
		obs_data_set_double(s, S_ALPHA_FEATHER, res->alpha_feather);
		obs_data_set_double(s, S_DESPILL_STRENGTH, res->despill_strength);
		obs_data_set_double(s, S_DESPILL_BALANCE, res->despill_balance);
		obs_data_set_double(s, S_DESPILL_LUMA, res->despill_luma_restore);
		obs_data_set_bool(s, S_USE_POLY_MODEL, res->has_poly_model);

		char key[32];
		for (int i = 0; i < 6; i++) {
			snprintf(key, sizeof(key), S_POLY_R_FMT, i);
			obs_data_set_double(s, key, res->poly_r[i]);
			snprintf(key, sizeof(key), S_POLY_G_FMT, i);
			obs_data_set_double(s, key, res->poly_g[i]);
			snprintf(key, sizeof(key), S_POLY_B_FMT, i);
			obs_data_set_double(s, key, res->poly_b[i]);
		}
	}

	obs_source_update(ctx->context, s);
	obs_data_release(s);
	ctx->suppress_uvc_write = false;
	obs_source_update_properties(ctx->context);
}

static const char *studiokey_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("StudioKeyPro");
}

static void studiokey_update(void *data, obs_data_t *s)
{
	struct studiokey_data *ctx = data;

	ctx->camera_profile =
		(studiokey_camera_profile_t)obs_data_get_int(s, S_CAMERA_PROFILE);
	ctx->view_mode = (int)obs_data_get_int(s, S_VIEW_MODE);
	ctx->cam_lock_enabled = obs_data_get_bool(s, S_CAM_LOCK_ENABLED);

	/* Apply live hardware camera slider adjustments when user drags them */
	float new_exp = (float)obs_data_get_double(s, S_CAM_EXPOSURE);
	int32_t new_wb = (int32_t)obs_data_get_int(s, S_CAM_WB_KELVIN);
	float new_sh = (float)obs_data_get_double(s, S_CAM_SHARPNESS);
	float new_gain = (float)obs_data_get_double(s, S_CAM_GAIN);

	if (!ctx->suppress_uvc_write && ctx->cam_lock_enabled) {
		ensure_uvc_open(ctx);
		if (ctx->uvc) {
			if (fabsf(new_exp - ctx->last_cam_exposure) > 0.003f) {
				studiokey_uvc_set_exposure_norm(ctx->uvc, new_exp);
				ctx->last_cam_exposure = new_exp;
			}
			if (abs(new_wb - ctx->last_cam_wb) >= 25) {
				studiokey_uvc_set_wb_kelvin(ctx->uvc, new_wb);
				ctx->last_cam_wb = new_wb;
			}
			if (fabsf(new_sh - ctx->last_cam_sharpness) > 0.003f) {
				studiokey_uvc_set_sharpness_norm(ctx->uvc, new_sh);
				ctx->last_cam_sharpness = new_sh;
			}
			if (fabsf(new_gain - ctx->last_cam_gain) > 0.003f) {
				studiokey_uvc_set_gain_norm(ctx->uvc, new_gain);
				ctx->last_cam_gain = new_gain;
			}
		}
	}

	ctx->screen_r = (float)obs_data_get_double(s, S_SCREEN_R);
	ctx->screen_g = (float)obs_data_get_double(s, S_SCREEN_G);
	ctx->screen_b = (float)obs_data_get_double(s, S_SCREEN_B);
	ctx->screen_balance = (float)obs_data_get_double(s, S_SCREEN_BALANCE);
	ctx->clip_black = (float)obs_data_get_double(s, S_CLIP_BLACK);
	ctx->clip_white = (float)obs_data_get_double(s, S_CLIP_WHITE);
	ctx->core_choke = (float)obs_data_get_double(s, S_CORE_CHOKE);
	ctx->core_softness = (float)obs_data_get_double(s, S_CORE_SOFTNESS);
	ctx->edge_gamma = (float)obs_data_get_double(s, S_EDGE_GAMMA);

	ctx->chroma_smooth = (float)obs_data_get_double(s, S_CHROMA_SMOOTH);
	ctx->edge_defringe = (float)obs_data_get_double(s, S_EDGE_DEFRINGE);
	ctx->alpha_feather = (float)obs_data_get_double(s, S_ALPHA_FEATHER);

	ctx->despill_strength = (float)obs_data_get_double(s, S_DESPILL_STRENGTH);
	ctx->despill_balance = (float)obs_data_get_double(s, S_DESPILL_BALANCE);
	ctx->despill_luma = (float)obs_data_get_double(s, S_DESPILL_LUMA);

	ctx->use_poly_model = obs_data_get_bool(s, S_USE_POLY_MODEL);
	char key[32];
	for (int i = 0; i < 6; i++) {
		snprintf(key, sizeof(key), S_POLY_R_FMT, i);
		ctx->poly_r[i] = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof(key), S_POLY_G_FMT, i);
		ctx->poly_g[i] = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof(key), S_POLY_B_FMT, i);
		ctx->poly_b[i] = (float)obs_data_get_double(s, key);
	}

	const char *bg = obs_data_get_string(s, S_LIGHT_WRAP_SOURCE);
	bfree(ctx->bg_source_name);
	ctx->bg_source_name = (bg && *bg) ? bstrdup(bg) : NULL;
	ctx->light_wrap_strength =
		(float)obs_data_get_double(s, S_LIGHT_WRAP_STRENGTH);
	ctx->light_wrap_radius =
		(float)obs_data_get_double(s, S_LIGHT_WRAP_RADIUS);

	const char *st = obs_data_get_string(s, S_STATUS_TEXT);
	if (st && *st)
		snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s", st);
}

static void *studiokey_create(obs_data_t *settings, obs_source_t *source)
{
	struct studiokey_data *ctx = bzalloc(sizeof(*ctx));
	ctx->context = source;

	char *effect_path = obs_module_file("studiokey.effect");
	obs_enter_graphics();

	if (effect_path) {
		ctx->effect = gs_effect_create_from_file(effect_path, NULL);
		bfree(effect_path);
	}

	if (ctx->effect) {
		ctx->ep_image = gs_effect_get_param_by_name(ctx->effect, "image");
		ctx->ep_clean_plate =
			gs_effect_get_param_by_name(ctx->effect, "clean_plate");
		ctx->ep_bg_image =
			gs_effect_get_param_by_name(ctx->effect, "bg_image");
		ctx->ep_texel_size =
			gs_effect_get_param_by_name(ctx->effect, "texel_size");
		ctx->ep_screen_color =
			gs_effect_get_param_by_name(ctx->effect, "screen_color");
		ctx->ep_poly_r0 =
			gs_effect_get_param_by_name(ctx->effect, "poly_r0");
		ctx->ep_poly_r1 =
			gs_effect_get_param_by_name(ctx->effect, "poly_r1");
		ctx->ep_poly_g0 =
			gs_effect_get_param_by_name(ctx->effect, "poly_g0");
		ctx->ep_poly_g1 =
			gs_effect_get_param_by_name(ctx->effect, "poly_g1");
		ctx->ep_poly_b0 =
			gs_effect_get_param_by_name(ctx->effect, "poly_b0");
		ctx->ep_poly_b1 =
			gs_effect_get_param_by_name(ctx->effect, "poly_b1");
		ctx->ep_flags = gs_effect_get_param_by_name(ctx->effect, "flags");
		ctx->ep_matte_params =
			gs_effect_get_param_by_name(ctx->effect, "matte_params");
		ctx->ep_core_params =
			gs_effect_get_param_by_name(ctx->effect, "core_params");
		ctx->ep_webcam_params =
			gs_effect_get_param_by_name(ctx->effect, "webcam_params");
		ctx->ep_despill_params =
			gs_effect_get_param_by_name(ctx->effect, "despill_params");
		ctx->ep_wrap_params =
			gs_effect_get_param_by_name(ctx->effect, "wrap_params");
		ctx->ep_view_mode =
			gs_effect_get_param_by_name(ctx->effect, "view_mode");
	} else {
		blog(LOG_ERROR, "[StudioKey Pro] Failed to compile studiokey.effect");
	}

	/* 1x1 neutral green fallback texture so Metal never sees a NULL sampler */
	const uint8_t dummy_px[4] = {20, 184, 36, 255};
	const uint8_t *planes[1] = {dummy_px};
	ctx->dummy_tex = gs_texture_create(1, 1, GS_RGBA, 1, planes, 0);

	ctx->capture_render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	ctx->bg_render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);

	obs_leave_graphics();

	/* Discover connected Logitech / UVC webcam automatically */
	ensure_uvc_open(ctx);
	ctx->suppress_uvc_write = true;
	load_clean_plate_from_disk(ctx);
	studiokey_update(ctx, settings);
	if (ctx->uvc_state.available) {
		ctx->last_cam_exposure =
			studiokey_uvc_get_exposure_norm(&ctx->uvc_state);
		ctx->last_cam_wb = ctx->uvc_state.wb_cur;
		ctx->last_cam_sharpness =
			studiokey_uvc_get_sharpness_norm(&ctx->uvc_state);
		ctx->last_cam_gain =
			studiokey_uvc_get_gain_norm(&ctx->uvc_state);
	}
	ctx->suppress_uvc_write = false;

	return ctx;
}

static void studiokey_destroy(void *data)
{
	struct studiokey_data *ctx = data;
	obs_enter_graphics();
	if (ctx->effect)
		gs_effect_destroy(ctx->effect);
	if (ctx->capture_render)
		gs_texrender_destroy(ctx->capture_render);
	if (ctx->bg_render)
		gs_texrender_destroy(ctx->bg_render);
	if (ctx->stage_surf)
		gs_stagesurface_destroy(ctx->stage_surf);
	if (ctx->clean_plate_tex)
		gs_texture_destroy(ctx->clean_plate_tex);
	if (ctx->dummy_tex)
		gs_texture_destroy(ctx->dummy_tex);
	obs_leave_graphics();

	studiokey_uvc_close(ctx->uvc);
	bfree(ctx->bg_source_name);
	bfree(ctx);
}

static void studiokey_get_defaults(obs_data_t *s)
{
	obs_data_set_default_int(s, S_CAMERA_PROFILE,
				 STUDIOKEY_CAMERA_LOGITECH_BRIO_100);
	obs_data_set_default_int(s, S_VIEW_MODE, 0);
	obs_data_set_default_string(
		s, S_STATUS_TEXT,
		"Ready! Click 'AUTO' to lock camera hardware + build perfect key.");

	obs_data_set_default_bool(s, S_CAM_LOCK_ENABLED, true);
	obs_data_set_default_double(s, S_CAM_EXPOSURE, 0.50);
	obs_data_set_default_int(s, S_CAM_WB_KELVIN, 4600);
	obs_data_set_default_double(s, S_CAM_SHARPNESS, 0.20);
	obs_data_set_default_double(s, S_CAM_GAIN, 0.25);

	obs_data_set_default_double(s, S_SCREEN_R, 0.08);
	obs_data_set_default_double(s, S_SCREEN_G, 0.72);
	obs_data_set_default_double(s, S_SCREEN_B, 0.14);
	obs_data_set_default_double(s, S_SCREEN_BALANCE, 0.50);
	obs_data_set_default_double(s, S_CLIP_BLACK, 0.14);
	obs_data_set_default_double(s, S_CLIP_WHITE, 0.74);
	obs_data_set_default_double(s, S_CORE_CHOKE, 0.24);
	obs_data_set_default_double(s, S_CORE_SOFTNESS, 0.32);
	obs_data_set_default_double(s, S_EDGE_GAMMA, 1.05);

	obs_data_set_default_double(s, S_CHROMA_SMOOTH, 0.70);
	obs_data_set_default_double(s, S_EDGE_DEFRINGE, 0.55);
	obs_data_set_default_double(s, S_ALPHA_FEATHER, 0.75);

	obs_data_set_default_double(s, S_DESPILL_STRENGTH, 0.92);
	obs_data_set_default_double(s, S_DESPILL_BALANCE, 0.58);
	obs_data_set_default_double(s, S_DESPILL_LUMA, 0.78);

	obs_data_set_default_string(s, S_LIGHT_WRAP_SOURCE, "");
	obs_data_set_default_double(s, S_LIGHT_WRAP_STRENGTH, 0.35);
	obs_data_set_default_double(s, S_LIGHT_WRAP_RADIUS, 6.0);

	obs_data_set_default_bool(s, S_USE_POLY_MODEL, false);
}

static bool on_auto_key_clicked(obs_properties_t *props, obs_property_t *p,
				void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);
	struct studiokey_data *ctx = data;

	/* Step 1: Automatically lock & optimize webcam hardware over USB UVC */
	if (ctx->cam_lock_enabled) {
		ensure_uvc_open(ctx);
		if (ctx->uvc &&
		    studiokey_uvc_auto_optimize_for_greenscreen(
			    ctx->uvc, &ctx->uvc_state)) {
			sync_uvc_state_to_settings(
				ctx, &ctx->uvc_state,
				"Camera locked! Analyzing green screen...");
			/* Wait 10 frames (~330ms) for locked camera exposure/sharpness to settle */
			ctx->settle_frames_remaining = 10;
		}
	}

	/* Step 2: Queue automatic GPU frame analysis & keying */
	ctx->pending_auto_analyze = true;
	return false;
}

static bool on_clean_plate_clicked(obs_properties_t *props, obs_property_t *p,
				   void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);
	struct studiokey_data *ctx = data;

	if (ctx->cam_lock_enabled) {
		ensure_uvc_open(ctx);
		if (ctx->uvc && ctx->uvc_state.auto_exposure) {
			studiokey_uvc_auto_optimize_for_greenscreen(
				ctx->uvc, &ctx->uvc_state);
			sync_uvc_state_to_settings(
				ctx, &ctx->uvc_state,
				"Camera locked! Capturing clean plate...");
			ctx->settle_frames_remaining = 10;
		}
	}

	ctx->pending_clean_plate = true;
	return false;
}

static bool on_clear_plate_clicked(obs_properties_t *props, obs_property_t *p,
				   void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);
	struct studiokey_data *ctx = data;
	ctx->pending_clear_plate = true;
	return false;
}

static bool on_restore_cam_clicked(obs_properties_t *props, obs_property_t *p,
				   void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);
	struct studiokey_data *ctx = data;

	ensure_uvc_open(ctx);
	if (ctx->uvc && studiokey_uvc_restore_auto(ctx->uvc, &ctx->uvc_state)) {
		sync_uvc_state_to_settings(
			ctx, &ctx->uvc_state,
			"Camera restored to factory Auto mode (ready for Zoom/calls).");
	}
	return false;
}

static bool enum_bg_sources_cb(void *param, obs_source_t *src)
{
	obs_property_t *list = param;
	uint32_t flags = obs_source_get_output_flags(src);
	if ((flags & OBS_SOURCE_VIDEO) != 0) {
		const char *name = obs_source_get_name(src);
		if (name && *name)
			obs_property_list_add_string(list, name, name);
	}
	return true;
}

static obs_properties_t *studiokey_get_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *p = obs_properties_create();

	/* === TOP ONE-CLICK CONTROL BAR === */
	obs_properties_add_button(p, S_AUTO_KEY_BTN,
				  obs_module_text("AutoKeyButton"),
				  on_auto_key_clicked);

	obs_properties_add_button(p, S_CLEAN_PLATE_BTN,
				  obs_module_text("CaptureCleanPlateButton"),
				  on_clean_plate_clicked);

	obs_property_t *st = obs_properties_add_text(
		p, S_STATUS_TEXT, obs_module_text("EngineStatus"),
		OBS_TEXT_DEFAULT);
	obs_property_set_enabled(st, false);

	/* === GROUP 1: LIVE CAMERA HARDWARE CONTROLS (NO LOGI TUNE NEEDED) === */
	obs_properties_t *cam_grp = obs_properties_create();
	obs_properties_add_bool(cam_grp, S_CAM_LOCK_ENABLED,
				obs_module_text("CamLockEnabled"));
	obs_properties_add_float_slider(cam_grp, S_CAM_EXPOSURE,
					obs_module_text("CamExposure"),
					0.0, 1.0, 0.01);
	obs_properties_add_int_slider(cam_grp, S_CAM_WB_KELVIN,
				      obs_module_text("CamWhiteBalance"),
				      2800, 6500, 50);
	obs_properties_add_float_slider(cam_grp, S_CAM_SHARPNESS,
					obs_module_text("CamSharpness"),
					0.0, 1.0, 0.01);
	obs_properties_add_float_slider(cam_grp, S_CAM_GAIN,
					obs_module_text("CamGain"),
					0.0, 1.0, 0.01);
	obs_properties_add_button(cam_grp, S_RESTORE_CAM_BTN,
				  obs_module_text("RestoreCamButton"),
				  on_restore_cam_clicked);
	obs_properties_add_group(p, S_CAM_GROUP, obs_module_text("CamGroup"),
				 OBS_GROUP_NORMAL, cam_grp);

	/* === GROUP 2: REAL-TIME BACKGROUND LIGHT WRAP === */
	obs_properties_t *wrap_grp = obs_properties_create();
	obs_property_t *bg = obs_properties_add_list(
		wrap_grp, S_LIGHT_WRAP_SOURCE, obs_module_text("LightWrapSource"),
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(bg, "(None - Disabled)", "");
	obs_enum_sources(enum_bg_sources_cb, bg);

	obs_properties_add_float_slider(wrap_grp, S_LIGHT_WRAP_STRENGTH,
					obs_module_text("LightWrapStrength"),
					0.0, 1.0, 0.01);
	obs_properties_add_float_slider(wrap_grp, S_LIGHT_WRAP_RADIUS,
					obs_module_text("LightWrapRadius"),
					1.0, 16.0, 0.5);
	obs_properties_add_group(p, S_WRAP_GROUP, obs_module_text("WrapGroup"),
				 OBS_GROUP_NORMAL, wrap_grp);

	/* === GROUP 3: OPTIONAL FINE-TUNE (AUTO-SET BY AUTO BUTTON) === */
	obs_properties_t *key_grp = obs_properties_create();

	obs_property_t *cam = obs_properties_add_list(
		key_grp, S_CAMERA_PROFILE, obs_module_text("CameraProfile"),
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(cam, "Logitech Brio 100 / 101 / 105 (MJPEG 1080p)",
				  STUDIOKEY_CAMERA_LOGITECH_BRIO_100);
	obs_property_list_add_int(cam, "Logitech C920 / C922 / Brio 4K",
				  STUDIOKEY_CAMERA_LOGITECH_C920_BRIO);
	obs_property_list_add_int(cam, "Elgato Facecam / MK.2 / Pro",
				  STUDIOKEY_CAMERA_ELGATO_FACECAM);
	obs_property_list_add_int(cam, "DSLR / Mirrorless (Clean HDMI)",
				  STUDIOKEY_CAMERA_DSLR_CLEAN_HDMI);
	obs_property_list_add_int(cam, "Auto-Detect From Signal",
				  STUDIOKEY_CAMERA_AUTO);

	obs_property_t *vm = obs_properties_add_list(
		key_grp, S_VIEW_MODE, obs_module_text("ViewMode"),
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(vm, "Final Composite (Broadcast Output)", 0);
	obs_property_list_add_int(vm, "Alpha Matte (Black & White Check)", 1);
	obs_property_list_add_int(vm, "Status Overlay (Red=Core / Blue=Edge / Green=Screen)", 2);
	obs_property_list_add_int(vm, "Despill Only (No Alpha Cut)", 3);

	obs_properties_add_float_slider(key_grp, S_CLIP_BLACK,
					obs_module_text("ClipBlack"),
					0.0, 0.8, 0.005);
	obs_properties_add_float_slider(key_grp, S_CLIP_WHITE,
					obs_module_text("ClipWhite"),
					0.1, 1.0, 0.005);
	obs_properties_add_float_slider(key_grp, S_CORE_CHOKE,
					obs_module_text("CoreChoke"),
					0.0, 0.8, 0.01);
	obs_properties_add_float_slider(key_grp, S_CORE_SOFTNESS,
					obs_module_text("CoreSoftness"),
					0.05, 1.0, 0.01);
	obs_properties_add_float_slider(key_grp, S_EDGE_GAMMA,
					obs_module_text("EdgeGamma"),
					0.3, 2.5, 0.02);
	obs_properties_add_float_slider(key_grp, S_SCREEN_BALANCE,
					obs_module_text("ScreenBalance"),
					0.0, 1.0, 0.01);
	obs_properties_add_float_slider(key_grp, S_CHROMA_SMOOTH,
					obs_module_text("ChromaSmooth"),
					0.0, 1.0, 0.01);
	obs_properties_add_float_slider(key_grp, S_EDGE_DEFRINGE,
					obs_module_text("EdgeDefringe"),
					0.0, 1.0, 0.01);
	obs_properties_add_float_slider(key_grp, S_ALPHA_FEATHER,
					obs_module_text("AlphaFeather"),
					0.0, 2.5, 0.05);
	obs_properties_add_float_slider(key_grp, S_DESPILL_STRENGTH,
					obs_module_text("DespillStrength"),
					0.0, 1.5, 0.01);
	obs_properties_add_float_slider(key_grp, S_DESPILL_BALANCE,
					obs_module_text("DespillBalance"),
					0.0, 1.0, 0.01);
	obs_properties_add_float_slider(key_grp, S_DESPILL_LUMA,
					obs_module_text("DespillLumaRestore"),
					0.0, 1.0, 0.01);
	obs_properties_add_button(key_grp, S_CLEAR_PLATE_BTN,
				  obs_module_text("ClearCleanPlateButton"),
				  on_clear_plate_clicked);

	obs_properties_add_group(p, S_KEY_GROUP, obs_module_text("KeyGroup"),
				 OBS_GROUP_NORMAL, key_grp);

	return p;
}

static void capture_and_process_frame(struct studiokey_data *ctx,
				      obs_source_t *target, uint32_t w,
				      uint32_t h, bool as_clean_plate)
{
	if (!ctx->capture_render || w < 16 || h < 16)
		return;

	gs_texrender_reset(ctx->capture_render);
	if (!gs_texrender_begin(ctx->capture_render, w, h))
		return;

	struct vec4 clear_color;
	vec4_zero(&clear_color);
	gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
	gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);

	obs_source_video_render(target);
	gs_texrender_end(ctx->capture_render);

	gs_texture_t *tex = gs_texrender_get_texture(ctx->capture_render);
	if (!tex)
		return;

	if (!ctx->stage_surf || ctx->stage_w != w || ctx->stage_h != h) {
		if (ctx->stage_surf)
			gs_stagesurface_destroy(ctx->stage_surf);
		ctx->stage_surf = gs_stagesurface_create(w, h, GS_RGBA);
		ctx->stage_w = w;
		ctx->stage_h = h;
	}
	if (!ctx->stage_surf)
		return;

	gs_stage_texture(ctx->stage_surf, tex);

	uint8_t *ptr = NULL;
	uint32_t linesize = 0;
	if (!gs_stagesurface_map(ctx->stage_surf, &ptr, &linesize))
		return;

	studiokey_analysis_result_t res;
	studiokey_analyze_frame(ptr, w, h, linesize, ctx->camera_profile,
				as_clean_plate, &res);

	if (as_clean_plate && res.success) {
		size_t packed_sz = (size_t)w * h * 4;
		uint8_t *plate = (uint8_t *)malloc(packed_sz);
		if (plate) {
			for (uint32_t y = 0; y < h; y++) {
				memcpy(plate + (size_t)y * w * 4,
				       ptr + (size_t)y * linesize,
				       (size_t)w * 4);
			}
			studiokey_denoise_clean_plate(plate, w, h, w * 4);
			const uint8_t *planes[1] = {plate};
			if (ctx->clean_plate_tex)
				gs_texture_destroy(ctx->clean_plate_tex);
			ctx->clean_plate_tex = gs_texture_create(
				w, h, GS_RGBA, 1, planes, 0);
			ctx->has_clean_plate = (ctx->clean_plate_tex != NULL);
			save_clean_plate_to_disk(plate, w, h, w * 4);
			free(plate);

			snprintf(res.status_msg, sizeof(res.status_msg),
				 "Clean Plate (%ux%u) + IBK Locked! Evenness %.0f/100",
				 w, h, res.lighting_evenness);
		}
	}

	gs_stagesurface_unmap(ctx->stage_surf);

	apply_analysis_to_settings(ctx, &res);
}

static gs_texture_t *render_light_wrap_bg(struct studiokey_data *ctx)
{
	if (!ctx->bg_source_name || ctx->light_wrap_strength <= 0.001f ||
	    !ctx->bg_render)
		return NULL;

	obs_source_t *bg = obs_get_source_by_name(ctx->bg_source_name);
	if (!bg)
		return NULL;

	obs_source_t *parent = obs_filter_get_parent(ctx->context);
	if (bg == parent || bg == ctx->context) {
		obs_source_release(bg);
		return NULL;
	}

	uint32_t bw = obs_source_get_width(bg);
	uint32_t bh = obs_source_get_height(bg);
	if (bw < 2 || bh < 2) {
		obs_source_release(bg);
		return NULL;
	}

	const uint32_t rw = 256;
	const uint32_t rh = 144;
	gs_texrender_reset(ctx->bg_render);
	if (gs_texrender_begin(ctx->bg_render, rw, rh)) {
		struct vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
		gs_ortho(0.0f, (float)bw, 0.0f, (float)bh, -100.0f, 100.0f);
		obs_source_video_render(bg);
		gs_texrender_end(ctx->bg_render);
	}

	obs_source_release(bg);
	return gs_texrender_get_texture(ctx->bg_render);
}

static void studiokey_video_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);
	struct studiokey_data *ctx = data;
	obs_source_t *target = obs_filter_get_target(ctx->context);

	if (!target || !ctx->effect) {
		obs_source_skip_video_filter(ctx->context);
		return;
	}

	uint32_t w = obs_source_get_base_width(target);
	uint32_t h = obs_source_get_base_height(target);
	if (w < 2 || h < 2) {
		obs_source_skip_video_filter(ctx->context);
		return;
	}

	/* Handle clear clean plate */
	if (ctx->pending_clear_plate) {
		ctx->pending_clear_plate = false;
		if (ctx->clean_plate_tex) {
			gs_texture_destroy(ctx->clean_plate_tex);
			ctx->clean_plate_tex = NULL;
		}
		ctx->has_clean_plate = false;
		delete_clean_plate_on_disk();

		obs_data_t *s = obs_source_get_settings(ctx->context);
		if (s) {
			obs_data_set_string(
				s, S_STATUS_TEXT,
				"Clean Plate cleared. Using 2D Virtual Clean Plate model.");
			obs_source_update(ctx->context, s);
			obs_data_release(s);
			obs_source_update_properties(ctx->context);
		}
	}

	/* Wait for camera UVC exposure/sharpness changes to settle before capturing */
	if (ctx->settle_frames_remaining > 0) {
		ctx->settle_frames_remaining--;
	} else if (ctx->pending_clean_plate) {
		ctx->pending_clean_plate = false;
		capture_and_process_frame(ctx, target, w, h, true);
	} else if (ctx->pending_auto_analyze) {
		ctx->pending_auto_analyze = false;
		capture_and_process_frame(ctx, target, w, h, false);
	}

	gs_texture_t *bg_tex = render_light_wrap_bg(ctx);
	bool use_wrap = (bg_tex != NULL && ctx->light_wrap_strength > 0.001f);

	if (!obs_source_process_filter_begin(ctx->context, GS_RGBA,
					     OBS_ALLOW_DIRECT_RENDERING))
		return;

	struct vec2 texel = {1.0f / (float)w, 1.0f / (float)h};
	struct vec3 screen_col = {ctx->screen_r, ctx->screen_g, ctx->screen_b};
	struct vec4 poly_r0 = {ctx->poly_r[0], ctx->poly_r[1], ctx->poly_r[2],
			       ctx->poly_r[3]};
	struct vec2 poly_r1 = {ctx->poly_r[4], ctx->poly_r[5]};
	struct vec4 poly_g0 = {ctx->poly_g[0], ctx->poly_g[1], ctx->poly_g[2],
			       ctx->poly_g[3]};
	struct vec2 poly_g1 = {ctx->poly_g[4], ctx->poly_g[5]};
	struct vec4 poly_b0 = {ctx->poly_b[0], ctx->poly_b[1], ctx->poly_b[2],
			       ctx->poly_b[3]};
	struct vec2 poly_b1 = {ctx->poly_b[4], ctx->poly_b[5]};

	struct vec4 flags = {
		ctx->has_clean_plate ? 1.0f : 0.0f,
		ctx->use_poly_model ? 1.0f : 0.0f,
		use_wrap ? 1.0f : 0.0f,
		0.0f,
	};
	struct vec4 matte_params = {ctx->screen_balance, ctx->clip_black,
				    ctx->clip_white, ctx->edge_gamma};
	struct vec4 core_params = {ctx->core_choke, ctx->core_softness, 0.0f,
				   0.0f};
	struct vec4 webcam_params = {ctx->chroma_smooth, ctx->edge_defringe,
				     ctx->alpha_feather, 0.0f};
	struct vec4 despill_params = {ctx->despill_strength,
				      ctx->despill_balance, ctx->despill_luma,
				      0.0f};
	struct vec4 wrap_params = {ctx->light_wrap_strength,
				   ctx->light_wrap_radius, 0.0f, 0.0f};

	gs_effect_set_texture(ctx->ep_clean_plate,
			      ctx->has_clean_plate ? ctx->clean_plate_tex
						   : ctx->dummy_tex);
	gs_effect_set_texture(ctx->ep_bg_image,
			      use_wrap ? bg_tex : ctx->dummy_tex);
	gs_effect_set_vec2(ctx->ep_texel_size, &texel);
	gs_effect_set_vec3(ctx->ep_screen_color, &screen_col);
	gs_effect_set_vec4(ctx->ep_poly_r0, &poly_r0);
	gs_effect_set_vec2(ctx->ep_poly_r1, &poly_r1);
	gs_effect_set_vec4(ctx->ep_poly_g0, &poly_g0);
	gs_effect_set_vec2(ctx->ep_poly_g1, &poly_g1);
	gs_effect_set_vec4(ctx->ep_poly_b0, &poly_b0);
	gs_effect_set_vec2(ctx->ep_poly_b1, &poly_b1);
	gs_effect_set_vec4(ctx->ep_flags, &flags);
	gs_effect_set_vec4(ctx->ep_matte_params, &matte_params);
	gs_effect_set_vec4(ctx->ep_core_params, &core_params);
	gs_effect_set_vec4(ctx->ep_webcam_params, &webcam_params);
	gs_effect_set_vec4(ctx->ep_despill_params, &despill_params);
	gs_effect_set_vec4(ctx->ep_wrap_params, &wrap_params);
	gs_effect_set_int(ctx->ep_view_mode, ctx->view_mode);

	obs_source_process_filter_end(ctx->context, ctx->effect, 0, 0);
}

struct obs_source_info studiokey_filter_info = {
	.id = "studiokey_pro_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = studiokey_get_name,
	.create = studiokey_create,
	.destroy = studiokey_destroy,
	.update = studiokey_update,
	.get_defaults = studiokey_get_defaults,
	.get_properties = studiokey_get_properties,
	.video_render = studiokey_video_render,
};
