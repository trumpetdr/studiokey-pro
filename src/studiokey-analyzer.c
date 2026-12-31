#include "studiokey-analyzer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline float maxf(float a, float b)
{
	return a > b ? a : b;
}

static inline float minf(float a, float b)
{
	return a < b ? a : b;
}

/* Solve a 6x6 linear system A*x = b using Gaussian elimination with partial pivoting */
static bool solve_6x6(double A[6][6], double b[6], double x[6])
{
	double M[6][7];
	for (int i = 0; i < 6; i++) {
		for (int j = 0; j < 6; j++)
			M[i][j] = A[i][j];
		M[i][6] = b[i];
	}

	for (int col = 0; col < 6; col++) {
		int pivot = col;
		double max_val = fabs(M[col][col]);
		for (int row = col + 1; row < 6; row++) {
			double v = fabs(M[row][col]);
			if (v > max_val) {
				max_val = v;
				pivot = row;
			}
		}
		if (max_val < 1e-12)
			return false;

		if (pivot != col) {
			for (int j = col; j < 7; j++) {
				double tmp = M[col][j];
				M[col][j] = M[pivot][j];
				M[pivot][j] = tmp;
			}
		}

		double div = M[col][col];
		for (int j = col; j < 7; j++)
			M[col][j] /= div;

		for (int row = 0; row < 6; row++) {
			if (row == col)
				continue;
			double factor = M[row][col];
			for (int j = col; j < 7; j++)
				M[row][j] -= factor * M[col][j];
		}
	}

	for (int i = 0; i < 6; i++)
		x[i] = M[i][6];
	return true;
}

static void rgb_to_hsv(float r, float g, float b, float *h, float *s, float *v)
{
	float mx = maxf(r, maxf(g, b));
	float mn = minf(r, minf(g, b));
	float d = mx - mn;

	*v = mx;
	*s = (mx > 1e-5f) ? (d / mx) : 0.0f;

	if (d < 1e-5f) {
		*h = 0.0f;
	} else if (mx == r) {
		*h = 60.0f * fmodf(((g - b) / d), 6.0f);
		if (*h < 0.0f)
			*h += 360.0f;
	} else if (mx == g) {
		*h = 60.0f * (((b - r) / d) + 2.0f);
	} else {
		*h = 60.0f * (((r - g) / d) + 4.0f);
	}
}

/*
 * Check if a pixel is a strong green screen candidate.
 * Uses both HSV hue/saturation gates and green-excess dominance to exclude
 * skin tones, warm studio lighting, and dark clothing.
 */
static inline bool is_green_candidate(float r, float g, float b,
				      float *out_green_excess)
{
	float h, s, v;
	rgb_to_hsv(r, g, b, &h, &s, &v);

	/* Studio green screens sit between ~65 deg (yellow-green) and ~175 deg (cyan-green) */
	if (h < 65.0f || h > 175.0f)
		return false;
	if (s < 0.14f || v < 0.08f || v > 0.99f)
		return false;

	float rb_max = maxf(r, b);
	float excess = g - rb_max;
	if (excess < 0.035f)
		return false;

	if (out_green_excess)
		*out_green_excess = excess;
	return true;
}

void studiokey_analyze_frame(const uint8_t *rgba, uint32_t width,
			     uint32_t height, uint32_t linesize,
			     studiokey_camera_profile_t camera_profile,
			     bool is_clean_plate_only,
			     studiokey_analysis_result_t *out)
{
	memset(out, 0, sizeof(*out));

	if (!rgba || width < 16 || height < 16) {
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "Invalid frame buffer");
		return;
	}

	/* Subsample stride so analysis runs in < 10ms even on 4K frames */
	uint32_t step = (width >= 1920) ? 4 : 2;

	/*
	 * PASS 1: Build a weighted hue histogram of green-screen pixels.
	 * Border pixels get higher weight because the green screen surrounds
	 * the presenter around the left, right, and top edges of the frame.
	 */
	double hue_hist[36] = {0}; /* 5-degree bins covering 60..240 deg */
	double total_samples = 0.0;
	double green_samples = 0.0;

	for (uint32_t y = 0; y < height; y += step) {
		const uint8_t *row = rgba + (size_t)y * linesize;
		float yn = (float)y / (float)height;
		for (uint32_t x = 0; x < width; x += step) {
			total_samples += 1.0;
			const uint8_t *px = row + (size_t)x * 4;
			float r = px[0] * (1.0f / 255.0f);
			float g = px[1] * (1.0f / 255.0f);
			float b = px[2] * (1.0f / 255.0f);

			float excess = 0.0f;
			if (!is_green_candidate(r, g, b, &excess))
				continue;

			float h, s, v;
			rgb_to_hsv(r, g, b, &h, &s, &v);
			int bin = (int)((h - 60.0f) / 5.0f);
			if (bin < 0 || bin >= 36)
				continue;

			float xn = (float)x / (float)width;
			/* Weight border regions 2.5x higher when presenter is in frame */
			float edge_w = 1.0f;
			if (!is_clean_plate_only) {
				if (xn < 0.25f || xn > 0.75f || yn < 0.25f)
					edge_w = 2.5f;
			}

			hue_hist[bin] += (double)(excess * s * edge_w);
			green_samples += 1.0;
		}
	}

	out->green_coverage_pct =
		(float)(100.0 * green_samples / maxf((float)total_samples, 1.0f));

	if (green_samples < 30.0) {
		/* Realistic indoor studio webcam defaults */
		out->screen_r = 0.14f;
		out->screen_g = 0.48f;
		out->screen_b = 0.16f;
		out->screen_balance = 0.5f;
		out->clip_black = 0.28f;
		out->clip_white = 0.72f;
		out->core_choke = 0.20f;
		out->core_softness = 0.30f;
		out->edge_gamma = 1.0f;
		out->chroma_smooth = 0.55f;
		out->edge_defringe = 0.45f;
		out->alpha_feather = 0.65f;
		out->despill_strength = 0.85f;
		out->despill_balance = 0.58f;
		out->despill_luma_restore = 0.75f;
		out->success = false;
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "No green screen detected (%.1f%% green). Check lighting/framing.",
			 out->green_coverage_pct);
		return;
	}

	/* Find dominant hue peak */
	int best_bin = 0;
	double best_val = -1.0;
	for (int i = 0; i < 36; i++) {
		/* 3-bin smoothed peak */
		double v = hue_hist[i];
		if (i > 0)
			v += 0.5 * hue_hist[i - 1];
		if (i < 35)
			v += 0.5 * hue_hist[i + 1];
		if (v > best_val) {
			best_val = v;
			best_bin = i;
		}
	}
	float dominant_hue = 60.0f + (best_bin + 0.5f) * 5.0f;

	/*
	 * PASS 2: Gather refined screen pixels within +/- 22 deg of dominant hue,
	 * compute mean RGB, variance, local neighbor noise (MJPEG blockiness),
	 * and accumulate normal equations for the 2D quadratic lighting surface.
	 */
	double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0;
	double sum_luma = 0.0, sum_luma_sq = 0.0;
	double sum_diff_sq = 0.0;
	double count = 0.0;
	double noise_count = 0.0;

	/* Normal equations for 6-term 2D quadratic fit: A * poly = rhs */
	double AtA[6][6] = {{0}};
	double Atb_r[6] = {0}, Atb_g[6] = {0}, Atb_b[6] = {0};

	for (uint32_t y = step; y + step < height; y += step) {
		const uint8_t *row = rgba + (size_t)y * linesize;
		const uint8_t *row_n = rgba + (size_t)(y + step) * linesize;
		double v = (double)y / (double)height - 0.5;

		for (uint32_t x = step; x + step < width; x += step) {
			const uint8_t *px = row + (size_t)x * 4;
			float r = px[0] * (1.0f / 255.0f);
			float g = px[1] * (1.0f / 255.0f);
			float b = px[2] * (1.0f / 255.0f);

			float excess = 0.0f;
			if (!is_green_candidate(r, g, b, &excess))
				continue;

			float h, s, val;
			rgb_to_hsv(r, g, b, &h, &s, &val);
			if (fabsf(h - dominant_hue) > 22.0f)
				continue;

			/* Reject near-edge contaminated pixels by checking 4-neighbors */
			const uint8_t *px_r = row + (size_t)(x + step) * 4;
			const uint8_t *px_d = row_n + (size_t)x * 4;
			float rr = px_r[0] * (1.0f / 255.0f);
			float rg = px_r[1] * (1.0f / 255.0f);
			float rb = px_r[2] * (1.0f / 255.0f);
			float dr = px_d[0] * (1.0f / 255.0f);
			float dg = px_d[1] * (1.0f / 255.0f);
			float db = px_d[2] * (1.0f / 255.0f);

			if (!is_green_candidate(rr, rg, rb, NULL) ||
			    !is_green_candidate(dr, dg, db, NULL))
				continue;

			/* Measure high-frequency chroma/luma noise on flat green regions */
			float dc_x = fabsf((g - r) - (rg - rr)) + fabsf((g - b) - (rg - rb));
			float dc_y = fabsf((g - r) - (dg - dr)) + fabsf((g - b) - (dg - db));
			sum_diff_sq += (double)(dc_x * dc_x + dc_y * dc_y);
			noise_count += 1.0;

			sum_r += r;
			sum_g += g;
			sum_b += b;
			double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
			sum_luma += luma;
			sum_luma_sq += luma * luma;
			count += 1.0;

			double u = (double)x / (double)width - 0.5;
			double basis[6] = {1.0, u, v, u * u, u * v, v * v};
			for (int i = 0; i < 6; i++) {
				Atb_r[i] += basis[i] * r;
				Atb_g[i] += basis[i] * g;
				Atb_b[i] += basis[i] * b;
				for (int j = i; j < 6; j++)
					AtA[i][j] += basis[i] * basis[j];
			}
		}
	}

	if (count < 25.0) {
		out->success = false;
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "Not enough clean green screen area to lock key.");
		return;
	}

	/* Symmetrize AtA and add tiny Tikhonov regularization for numerical stability */
	for (int i = 0; i < 6; i++) {
		AtA[i][i] += 1e-3;
		for (int j = 0; j < i; j++)
			AtA[i][j] = AtA[j][i];
	}

	float mean_r = (float)(sum_r / count);
	float mean_g = (float)(sum_g / count);
	float mean_b = (float)(sum_b / count);

	out->screen_r = mean_r;
	out->screen_g = mean_g;
	out->screen_b = mean_b;

	double sol_r[6], sol_g[6], sol_b[6];
	if (solve_6x6(AtA, Atb_r, sol_r) &&
	    solve_6x6(AtA, Atb_g, sol_g) &&
	    solve_6x6(AtA, Atb_b, sol_b)) {
		for (int i = 0; i < 6; i++) {
			out->poly_r[i] = (float)sol_r[i];
			out->poly_g[i] = (float)sol_g[i];
			out->poly_b[i] = (float)sol_b[i];
		}
		out->has_poly_model = true;
	} else {
		out->poly_r[0] = mean_r;
		out->poly_g[0] = mean_g;
		out->poly_b[0] = mean_b;
		out->has_poly_model = false;
	}

	/* Lighting uniformity & chroma noise metrics */
	double mean_luma = sum_luma / count;
	double luma_var = maxf(0.0f, (float)(sum_luma_sq / count - mean_luma * mean_luma));
	float luma_std = sqrtf((float)luma_var);
	out->lighting_evenness = clampf(100.0f * (1.0f - luma_std * 3.8f), 10.0f, 100.0f);

	float noise_rms = (noise_count > 10.0)
				  ? sqrtf((float)(sum_diff_sq / (noise_count * 2.0)))
				  : 0.025f;
	out->measured_noise = noise_rms;

	/*
	 * PASS 3: Compute optimal Ultimatte / IBK parameters tailored to BOTH
	 * the measured green screen AND the camera's chroma/MJPEG characteristics.
	 */
	/* Screen balance: optimal R/B weighting for this exact green screen hue */
	float rb_sum = mean_r + mean_b;
	float raw_balance = (rb_sum > 0.02f) ? (mean_r / rb_sum) : 0.5f;
	out->screen_balance = clampf(raw_balance, 0.25f, 0.75f);

	/* Screen green separation strength */
	float screen_ref = mean_g - (out->screen_balance * mean_r +
				     (1.0f - out->screen_balance) * mean_b);
	screen_ref = maxf(screen_ref, 0.12f);

	/*
	 * Compute normalized matte clips:
	 * With a real webcam green screen, background pixels have raw_fg in ~0.00..0.28.
	 * Setting clip_black slightly above the measured noise + unevenness margin
	 * ensures 100% clean transparent background immediately on AUTO KEY.
	 */
	float noise_margin = clampf((noise_rms / screen_ref) * 2.4f, 0.10f, 0.32f);
	float uneven_margin = clampf(luma_std * 0.75f, 0.0f, 0.20f);

	/* If we have a 2D polynomial model or clean plate, uneven lighting is already compensated */
	if (out->has_poly_model)
		uneven_margin *= 0.45f;
	if (is_clean_plate_only)
		uneven_margin *= 0.20f;

	out->clip_black = clampf(0.18f + noise_margin + uneven_margin, 0.20f, 0.48f);
	out->clip_white = clampf(0.76f - noise_margin * 0.30f, 0.58f, 0.86f);
	if (out->clip_white < out->clip_black + 0.18f)
		out->clip_white = clampf(out->clip_black + 0.18f, 0.45f, 0.92f);

	out->core_choke = clampf(0.20f + noise_margin * 0.4f, 0.15f, 0.45f);
	out->core_softness = 0.32f;
	out->edge_gamma = 1.05f;

	/*
	 * Camera-aware chroma reconstruction & defringing:
	 * Logitech Brio 100 / C920 use USB 2.0 MJPEG 4:2:0/4:2:2 with in-camera
	 * sharpening, which creates stair-stepped chroma edges and 1-2px green halos.
	 */
	switch (camera_profile) {
	case STUDIOKEY_CAMERA_LOGITECH_BRIO_100:
		out->chroma_smooth = clampf(0.68f + noise_rms * 2.5f, 0.62f, 0.92f);
		out->edge_defringe = 0.58f;
		out->alpha_feather = 0.75f;
		break;
	case STUDIOKEY_CAMERA_LOGITECH_C920_BRIO:
		out->chroma_smooth = clampf(0.58f + noise_rms * 2.0f, 0.50f, 0.85f);
		out->edge_defringe = 0.50f;
		out->alpha_feather = 0.65f;
		break;
	case STUDIOKEY_CAMERA_ELGATO_FACECAM:
		out->chroma_smooth = clampf(0.32f + noise_rms * 1.5f, 0.25f, 0.65f);
		out->edge_defringe = 0.35f;
		out->alpha_feather = 0.45f;
		break;
	case STUDIOKEY_CAMERA_DSLR_CLEAN_HDMI:
		out->chroma_smooth = clampf(0.15f + noise_rms * 1.2f, 0.10f, 0.40f);
		out->edge_defringe = 0.25f;
		out->alpha_feather = 0.30f;
		break;
	case STUDIOKEY_CAMERA_AUTO:
	default:
		/* Auto-detect compression level from measured chroma noise */
		out->chroma_smooth = clampf(0.35f + noise_rms * 6.5f, 0.30f, 0.90f);
		out->edge_defringe = clampf(0.35f + noise_rms * 4.0f, 0.32f, 0.72f);
		out->alpha_feather = clampf(0.45f + noise_rms * 3.5f, 0.40f, 0.90f);
		break;
	}

	/*
	 * Ultimatte-style Color-Difference Despill:
	 * Slightly red-biased balance (0.58) preserves natural skin warmth and
	 * prevents faces/hair from turning magenta or gray.
	 */
	out->despill_strength = clampf(0.88f + (mean_g - 0.55f) * 0.35f, 0.75f, 1.15f);
	out->despill_balance = 0.58f;
	out->despill_luma_restore = 0.78f;

	out->success = true;
	snprintf(out->status_msg, sizeof(out->status_msg),
		 "Auto-Key Locked! Screen %.0f%% | Evenness %.0f/100 | Noise %.3f | RGB(%.0f,%.0f,%.0f)",
		 out->green_coverage_pct, out->lighting_evenness,
		 out->measured_noise, mean_r * 255.0f, mean_g * 255.0f,
		 mean_b * 255.0f);
}

void studiokey_denoise_clean_plate(uint8_t *rgba, uint32_t width,
				   uint32_t height, uint32_t linesize)
{
	if (!rgba || width < 4 || height < 4)
		return;

	size_t buf_size = (size_t)height * linesize;
	uint8_t *tmp = (uint8_t *)malloc(buf_size);
	if (!tmp)
		return;

	memcpy(tmp, rgba, buf_size);

	/* Fast 3x3 Gaussian blur on the clean plate to eliminate webcam sensor grain */
	static const int k[3][3] = {
		{1, 2, 1},
		{2, 4, 2},
		{1, 2, 1},
	};

	for (uint32_t y = 1; y + 1 < height; y++) {
		uint8_t *dst_row = rgba + (size_t)y * linesize;
		for (uint32_t x = 1; x + 1 < width; x++) {
			int sr = 0, sg = 0, sb = 0;
			for (int dy = -1; dy <= 1; dy++) {
				const uint8_t *srow = tmp + (size_t)(y + dy) * linesize;
				for (int dx = -1; dx <= 1; dx++) {
					const uint8_t *p = srow + (size_t)(x + dx) * 4;
					int w = k[dy + 1][dx + 1];
					sr += p[0] * w;
					sg += p[1] * w;
					sb += p[2] * w;
				}
			}
			uint8_t *d = dst_row + (size_t)x * 4;
			d[0] = (uint8_t)((sr + 8) >> 4);
			d[1] = (uint8_t)((sg + 8) >> 4);
			d[2] = (uint8_t)((sb + 8) >> 4);
			d[3] = 255;
		}
	}

	free(tmp);
}
