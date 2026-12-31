#include "studiokey-uvc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>

/* UVC Class-Specific Request Codes */
#define UVC_SET_CUR 0x01
#define UVC_GET_CUR 0x81
#define UVC_GET_MIN 0x82
#define UVC_GET_MAX 0x83
#define UVC_GET_DEF 0x87

/* UVC Camera Terminal (CT) Control Selectors */
#define UVC_CT_AE_MODE_CONTROL               0x02
#define UVC_CT_AE_PRIORITY_CONTROL           0x03
#define UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL 0x04

/* UVC Processing Unit (PU) Control Selectors */
#define UVC_PU_BACKLIGHT_COMP_CONTROL        0x01
#define UVC_PU_GAIN_CONTROL                  0x04
#define UVC_PU_SHARPNESS_CONTROL             0x08
#define UVC_PU_WB_TEMP_CONTROL               0x0A
#define UVC_PU_WB_TEMP_AUTO_CONTROL          0x0B

/* USB Video Class / Subclass */
#define USB_CLASS_VIDEO                      0x0E
#define USB_SUBCLASS_VIDEOCONTROL            0x01
#define USB_CS_INTERFACE                     0x24
#define UVC_VC_INPUT_TERMINAL                0x02
#define UVC_VC_PROCESSING_UNIT               0x05

#define LOGITECH_VENDOR_ID                   0x046D

struct studiokey_uvc {
	IOUSBDeviceInterface **dev;
	uint8_t vc_interface_num;
	uint8_t ct_unit_id;
	uint8_t pu_unit_id;
	studiokey_uvc_state_t state;
};

static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static bool uvc_ctrl_transfer(studiokey_uvc_t *uvc, uint8_t req,
			      uint8_t unit_id, uint8_t cs, void *buf,
			      uint16_t len)
{
	if (!uvc || !uvc->dev)
		return false;

	IOUSBDevRequest r;
	memset(&r, 0, sizeof(r));
	bool is_in = (req & 0x80) != 0;
	r.bmRequestType = USBmakebmRequestType(
		is_in ? kUSBIn : kUSBOut, kUSBClass, kUSBInterface);
	r.bRequest = req;
	r.wValue = (uint16_t)(cs << 8);
	r.wIndex = (uint16_t)((unit_id << 8) | uvc->vc_interface_num);
	r.wLength = len;
	r.pData = buf;

	IOReturn kr = (*uvc->dev)->DeviceRequest(uvc->dev, &r);
	return (kr == kIOReturnSuccess);
}

static bool uvc_get_u8(studiokey_uvc_t *u, uint8_t req, uint8_t unit,
		       uint8_t cs, uint8_t *out)
{
	uint8_t v = 0;
	if (!uvc_ctrl_transfer(u, req, unit, cs, &v, 1))
		return false;
	*out = v;
	return true;
}

static bool uvc_set_u8(studiokey_uvc_t *u, uint8_t unit, uint8_t cs, uint8_t v)
{
	return uvc_ctrl_transfer(u, UVC_SET_CUR, unit, cs, &v, 1);
}

static bool uvc_get_u16(studiokey_uvc_t *u, uint8_t req, uint8_t unit,
			uint8_t cs, uint16_t *out)
{
	uint8_t b[2] = {0, 0};
	if (!uvc_ctrl_transfer(u, req, unit, cs, b, 2))
		return false;
	*out = (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
	return true;
}

static bool uvc_set_u16(studiokey_uvc_t *u, uint8_t unit, uint8_t cs,
			uint16_t v)
{
	uint8_t b[2] = {(uint8_t)(v & 0xFF), (uint8_t)((v >> 8) & 0xFF)};
	return uvc_ctrl_transfer(u, UVC_SET_CUR, unit, cs, b, 2);
}

static bool uvc_get_u32(studiokey_uvc_t *u, uint8_t req, uint8_t unit,
			uint8_t cs, uint32_t *out)
{
	uint8_t b[4] = {0, 0, 0, 0};
	if (!uvc_ctrl_transfer(u, req, unit, cs, b, 4))
		return false;
	*out = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
	       ((uint32_t)b[3] << 24);
	return true;
}

static bool uvc_set_u32(studiokey_uvc_t *u, uint8_t unit, uint8_t cs,
			uint32_t v)
{
	uint8_t b[4] = {
		(uint8_t)(v & 0xFF),
		(uint8_t)((v >> 8) & 0xFF),
		(uint8_t)((v >> 16) & 0xFF),
		(uint8_t)((v >> 24) & 0xFF),
	};
	return uvc_ctrl_transfer(u, UVC_SET_CUR, unit, cs, b, 4);
}

/*
 * Parses the USB Configuration Descriptor to discover the exact VideoControl
 * interface number, Camera Terminal ID, and Processing Unit ID.
 */
static bool parse_uvc_descriptors(IOUSBDeviceInterface **dev,
				  uint8_t *out_vc_iface, uint8_t *out_ct_id,
				  uint8_t *out_pu_id)
{
	IOUSBConfigurationDescriptorPtr cfg = NULL;
	if ((*dev)->GetConfigurationDescriptorPtr(dev, 0, &cfg) !=
		    kIOReturnSuccess ||
	    !cfg)
		return false;

	const uint8_t *p = (const uint8_t *)cfg;
	const uint8_t *end = p + cfg->wTotalLength;

	bool in_vc_iface = false;
	bool found_vc = false;
	uint8_t vc_num = 0;
	uint8_t ct_id = 1;
	uint8_t pu_id = 2;

	while (p + 2 <= end) {
		uint8_t len = p[0];
		uint8_t dtype = p[1];
		if (len < 2 || p + len > end)
			break;

		if (dtype == kUSBInterfaceDesc && len >= 9) {
			uint8_t iface_num = p[2];
			uint8_t cls = p[5];
			uint8_t sub = p[6];
			if (cls == USB_CLASS_VIDEO &&
			    sub == USB_SUBCLASS_VIDEOCONTROL) {
				in_vc_iface = true;
				found_vc = true;
				vc_num = iface_num;
			} else {
				in_vc_iface = false;
			}
		} else if (in_vc_iface && dtype == USB_CS_INTERFACE &&
			   len >= 5) {
			uint8_t subtype = p[2];
			if (subtype == UVC_VC_INPUT_TERMINAL && len >= 6) {
				uint16_t term_type =
					(uint16_t)(p[4] | ((uint16_t)p[5] << 8));
				/* 0x0201 = ITT_CAMERA */
				if (term_type == 0x0201)
					ct_id = p[3];
			} else if (subtype == UVC_VC_PROCESSING_UNIT) {
				pu_id = p[3];
			}
		}
		p += len;
	}

	if (!found_vc)
		return false;

	*out_vc_iface = vc_num;
	*out_ct_id = ct_id;
	*out_pu_id = pu_id;
	return true;
}

static void get_io_string_prop(io_service_t svc, CFStringRef key, char *buf,
			       size_t buf_sz)
{
	buf[0] = '\0';
	CFTypeRef ref = IORegistryEntryCreateCFProperty(svc, key,
							kCFAllocatorDefault, 0);
	if (ref) {
		if (CFGetTypeID(ref) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)ref, buf,
					   (CFIndex)buf_sz,
					   kCFStringEncodingUTF8);
		}
		CFRelease(ref);
	}
}

studiokey_uvc_t *studiokey_uvc_open(void)
{
	CFMutableDictionaryRef match =
		IOServiceMatching(kIOUSBDeviceClassName);
	if (!match)
		return NULL;

	io_iterator_t iter = 0;
	if (IOServiceGetMatchingServices(0, match, &iter) != kIOReturnSuccess)
		return NULL;

	studiokey_uvc_t *best = NULL;
	io_service_t usb_dev = 0;

	while ((usb_dev = IOIteratorNext(iter)) != 0) {
		IOCFPlugInInterface **plugin = NULL;
		SInt32 score = 0;
		if (IOCreatePlugInInterfaceForService(
			    usb_dev, kIOUSBDeviceUserClientTypeID,
			    kIOCFPlugInInterfaceID, &plugin,
			    &score) != kIOReturnSuccess ||
		    !plugin) {
			IOObjectRelease(usb_dev);
			continue;
		}

		IOUSBDeviceInterface **dev = NULL;
		HRESULT hr = (*plugin)->QueryInterface(
			plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID),
			(LPVOID *)&dev);
		(*plugin)->Release(plugin);

		if (hr != S_OK || !dev) {
			IOObjectRelease(usb_dev);
			continue;
		}

		uint8_t vc_iface = 0, ct_id = 1, pu_id = 2;
		if (!parse_uvc_descriptors(dev, &vc_iface, &ct_id, &pu_id)) {
			(*dev)->Release(dev);
			IOObjectRelease(usb_dev);
			continue;
		}

		UInt16 vid = 0, pid = 0;
		(*dev)->GetDeviceVendor(dev, &vid);
		(*dev)->GetDeviceProduct(dev, &pid);

		char name[128];
		get_io_string_prop(usb_dev, CFSTR("USB Product Name"), name,
				   sizeof(name));
		if (!name[0])
			snprintf(name, sizeof(name), "UVC Camera (%04X:%04X)",
				 vid, pid);

		IOObjectRelease(usb_dev);

		/* Prefer Logitech cameras (e.g. Brio 100) over built-in/other webcams */
		bool is_logitech = (vid == LOGITECH_VENDOR_ID);
		if (!best || is_logitech) {
			if (best)
				studiokey_uvc_close(best);
			best = (studiokey_uvc_t *)calloc(1, sizeof(*best));
			best->dev = dev;
			best->vc_interface_num = vc_iface;
			best->ct_unit_id = ct_id;
			best->pu_unit_id = pu_id;
			best->state.available = true;
			best->state.vendor_id = vid;
			best->state.product_id = pid;
			snprintf(best->state.device_name,
				 sizeof(best->state.device_name), "%s", name);
			studiokey_uvc_read_state(best, NULL);
			if (is_logitech)
				break;
		} else {
			(*dev)->Release(dev);
		}
	}

	IOObjectRelease(iter);
	return best;
}

void studiokey_uvc_close(studiokey_uvc_t *uvc)
{
	if (!uvc)
		return;
	if (uvc->dev)
		(*uvc->dev)->Release(uvc->dev);
	free(uvc);
}

bool studiokey_uvc_read_state(studiokey_uvc_t *uvc, studiokey_uvc_state_t *out)
{
	if (!uvc || !uvc->dev)
		return false;

	studiokey_uvc_state_t *st = &uvc->state;

	uint8_t ae_mode = 8;
	if (uvc_get_u8(uvc, UVC_GET_CUR, uvc->ct_unit_id,
		       UVC_CT_AE_MODE_CONTROL, &ae_mode)) {
		st->auto_exposure = (ae_mode != 1);
	}

	uint32_t exp_min = 3, exp_max = 2047, exp_cur = 166;
	uvc_get_u32(uvc, UVC_GET_MIN, uvc->ct_unit_id,
		    UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL, &exp_min);
	uvc_get_u32(uvc, UVC_GET_MAX, uvc->ct_unit_id,
		    UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL, &exp_max);
	uvc_get_u32(uvc, UVC_GET_CUR, uvc->ct_unit_id,
		    UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL, &exp_cur);
	st->exposure_min = (int32_t)exp_min;
	st->exposure_max = (int32_t)(exp_max > exp_min ? exp_max : exp_min + 1);
	st->exposure_cur = clampi((int32_t)exp_cur, st->exposure_min,
				  st->exposure_max);

	uint8_t wb_auto = 1;
	if (uvc_get_u8(uvc, UVC_GET_CUR, uvc->pu_unit_id,
		       UVC_PU_WB_TEMP_AUTO_CONTROL, &wb_auto)) {
		st->auto_wb = (wb_auto != 0);
	}

	uint16_t wb_min = 2800, wb_max = 6500, wb_cur = 4600;
	uvc_get_u16(uvc, UVC_GET_MIN, uvc->pu_unit_id, UVC_PU_WB_TEMP_CONTROL,
		    &wb_min);
	uvc_get_u16(uvc, UVC_GET_MAX, uvc->pu_unit_id, UVC_PU_WB_TEMP_CONTROL,
		    &wb_max);
	uvc_get_u16(uvc, UVC_GET_CUR, uvc->pu_unit_id, UVC_PU_WB_TEMP_CONTROL,
		    &wb_cur);
	st->wb_min = (int32_t)wb_min;
	st->wb_max = (int32_t)(wb_max > wb_min ? wb_max : 6500);
	st->wb_cur = clampi((int32_t)wb_cur, st->wb_min, st->wb_max);

	uint16_t sh_min = 0, sh_max = 255, sh_cur = 128;
	uvc_get_u16(uvc, UVC_GET_MIN, uvc->pu_unit_id, UVC_PU_SHARPNESS_CONTROL,
		    &sh_min);
	uvc_get_u16(uvc, UVC_GET_MAX, uvc->pu_unit_id, UVC_PU_SHARPNESS_CONTROL,
		    &sh_max);
	uvc_get_u16(uvc, UVC_GET_CUR, uvc->pu_unit_id, UVC_PU_SHARPNESS_CONTROL,
		    &sh_cur);
	st->sharpness_min = (int32_t)sh_min;
	st->sharpness_max = (int32_t)(sh_max > sh_min ? sh_max : 255);
	st->sharpness_cur = clampi((int32_t)sh_cur, st->sharpness_min,
				   st->sharpness_max);

	uint16_t g_min = 0, g_max = 255, g_cur = 64;
	uvc_get_u16(uvc, UVC_GET_MIN, uvc->pu_unit_id, UVC_PU_GAIN_CONTROL,
		    &g_min);
	uvc_get_u16(uvc, UVC_GET_MAX, uvc->pu_unit_id, UVC_PU_GAIN_CONTROL,
		    &g_max);
	uvc_get_u16(uvc, UVC_GET_CUR, uvc->pu_unit_id, UVC_PU_GAIN_CONTROL,
		    &g_cur);
	st->gain_min = (int32_t)g_min;
	st->gain_max = (int32_t)(g_max > g_min ? g_max : 255);
	st->gain_cur = clampi((int32_t)g_cur, st->gain_min, st->gain_max);

	if (out)
		*out = *st;
	return true;
}

bool studiokey_uvc_auto_optimize_for_greenscreen(studiokey_uvc_t *uvc,
						 studiokey_uvc_state_t *out_state)
{
	if (!uvc || !uvc->dev)
		return false;

	/* 1. Snapshot the camera's current live auto values first */
	studiokey_uvc_read_state(uvc, NULL);

	/* 2. Disable Low-Light FPS drop & Backlight Compensation */
	uvc_set_u8(uvc, uvc->ct_unit_id, UVC_CT_AE_PRIORITY_CONTROL, 0);
	uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_BACKLIGHT_COMP_CONTROL, 0);

	/* 3. Switch to Manual Exposure and lock at current exposure */
	uvc_set_u8(uvc, uvc->ct_unit_id, UVC_CT_AE_MODE_CONTROL, 1);
	uvc_set_u32(uvc, uvc->ct_unit_id, UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL,
		    (uint32_t)uvc->state.exposure_cur);
	uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_GAIN_CONTROL,
		    (uint16_t)uvc->state.gain_cur);

	/* 4. Lock White Balance at current temperature so green never drifts */
	uvc_set_u8(uvc, uvc->pu_unit_id, UVC_PU_WB_TEMP_AUTO_CONTROL, 0);
	uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_WB_TEMP_CONTROL,
		    (uint16_t)uvc->state.wb_cur);

	/* 5. Dial Sharpness down to 20% to kill artificial black/green hair halos */
	int32_t ideal_sharp =
		uvc->state.sharpness_min +
		(int32_t)((uvc->state.sharpness_max - uvc->state.sharpness_min) *
			  0.20f);
	uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_SHARPNESS_CONTROL,
		    (uint16_t)ideal_sharp);

	return studiokey_uvc_read_state(uvc, out_state);
}

bool studiokey_uvc_restore_auto(studiokey_uvc_t *uvc,
				studiokey_uvc_state_t *out_state)
{
	if (!uvc || !uvc->dev)
		return false;

	/* Restore Aperture Priority Auto Exposure (0x08), AE Priority, & Auto White Balance */
	uvc_set_u8(uvc, uvc->ct_unit_id, UVC_CT_AE_MODE_CONTROL, 8);
	uvc_set_u8(uvc, uvc->ct_unit_id, UVC_CT_AE_PRIORITY_CONTROL, 1);
	uvc_set_u8(uvc, uvc->pu_unit_id, UVC_PU_WB_TEMP_AUTO_CONTROL, 1);

	/* Restore factory defaults for sharpness, gain, and backlight comp if supported */
	uint16_t def_val = 0;
	if (uvc_get_u16(uvc, UVC_GET_DEF, uvc->pu_unit_id,
			UVC_PU_SHARPNESS_CONTROL, &def_val)) {
		uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_SHARPNESS_CONTROL,
			    def_val);
	}
	if (uvc_get_u16(uvc, UVC_GET_DEF, uvc->pu_unit_id,
			UVC_PU_GAIN_CONTROL, &def_val)) {
		uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_GAIN_CONTROL,
			    def_val);
	}
	if (uvc_get_u16(uvc, UVC_GET_DEF, uvc->pu_unit_id,
			UVC_PU_BACKLIGHT_COMP_CONTROL, &def_val)) {
		uvc_set_u16(uvc, uvc->pu_unit_id,
			    UVC_PU_BACKLIGHT_COMP_CONTROL, def_val);
	}

	return studiokey_uvc_read_state(uvc, out_state);
}

bool studiokey_uvc_set_exposure_norm(studiokey_uvc_t *uvc, float norm_0_1)
{
	if (!uvc || !uvc->dev)
		return false;
	if (norm_0_1 < 0.0f)
		norm_0_1 = 0.0f;
	if (norm_0_1 > 1.0f)
		norm_0_1 = 1.0f;

	/* Logarithmic mapping feels natural for camera shutter/exposure */
	float lo = logf((float)(uvc->state.exposure_min > 0 ? uvc->state.exposure_min : 1));
	float hi = logf((float)(uvc->state.exposure_max > 1 ? uvc->state.exposure_max : 2047));
	int32_t val = (int32_t)roundf(expf(lo + norm_0_1 * (hi - lo)));
	val = clampi(val, uvc->state.exposure_min, uvc->state.exposure_max);

	uvc_set_u8(uvc, uvc->ct_unit_id, UVC_CT_AE_MODE_CONTROL, 1);
	bool ok = uvc_set_u32(uvc, uvc->ct_unit_id,
			      UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL,
			      (uint32_t)val);
	if (ok) {
		uvc->state.auto_exposure = false;
		uvc->state.exposure_cur = val;
	}
	return ok;
}

bool studiokey_uvc_set_wb_kelvin(studiokey_uvc_t *uvc, int32_t kelvin)
{
	if (!uvc || !uvc->dev)
		return false;
	int32_t val = clampi(kelvin, uvc->state.wb_min, uvc->state.wb_max);
	uvc_set_u8(uvc, uvc->pu_unit_id, UVC_PU_WB_TEMP_AUTO_CONTROL, 0);
	bool ok = uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_WB_TEMP_CONTROL,
			      (uint16_t)val);
	if (ok) {
		uvc->state.auto_wb = false;
		uvc->state.wb_cur = val;
	}
	return ok;
}

bool studiokey_uvc_set_sharpness_norm(studiokey_uvc_t *uvc, float norm_0_1)
{
	if (!uvc || !uvc->dev)
		return false;
	if (norm_0_1 < 0.0f)
		norm_0_1 = 0.0f;
	if (norm_0_1 > 1.0f)
		norm_0_1 = 1.0f;

	int32_t val = uvc->state.sharpness_min +
		      (int32_t)roundf(norm_0_1 * (float)(uvc->state.sharpness_max -
							 uvc->state.sharpness_min));
	bool ok = uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_SHARPNESS_CONTROL,
			      (uint16_t)val);
	if (ok)
		uvc->state.sharpness_cur = val;
	return ok;
}

bool studiokey_uvc_set_gain_norm(studiokey_uvc_t *uvc, float norm_0_1)
{
	if (!uvc || !uvc->dev)
		return false;
	if (norm_0_1 < 0.0f)
		norm_0_1 = 0.0f;
	if (norm_0_1 > 1.0f)
		norm_0_1 = 1.0f;

	int32_t val = uvc->state.gain_min +
		      (int32_t)roundf(norm_0_1 * (float)(uvc->state.gain_max -
							 uvc->state.gain_min));
	bool ok = uvc_set_u16(uvc, uvc->pu_unit_id, UVC_PU_GAIN_CONTROL,
			      (uint16_t)val);
	if (ok)
		uvc->state.gain_cur = val;
	return ok;
}

#else

/* Non-macOS stub */
studiokey_uvc_t *studiokey_uvc_open(void) { return NULL; }
void studiokey_uvc_close(studiokey_uvc_t *uvc) { (void)uvc; }
bool studiokey_uvc_read_state(studiokey_uvc_t *uvc, studiokey_uvc_state_t *out)
{
	(void)uvc;
	if (out)
		memset(out, 0, sizeof(*out));
	return false;
}
bool studiokey_uvc_auto_optimize_for_greenscreen(studiokey_uvc_t *uvc,
						 studiokey_uvc_state_t *out_state)
{
	(void)uvc;
	(void)out_state;
	return false;
}
bool studiokey_uvc_restore_auto(studiokey_uvc_t *uvc,
				studiokey_uvc_state_t *out_state)
{
	(void)uvc;
	(void)out_state;
	return false;
}
bool studiokey_uvc_set_exposure_norm(studiokey_uvc_t *uvc, float norm_0_1)
{
	(void)uvc;
	(void)norm_0_1;
	return false;
}
bool studiokey_uvc_set_wb_kelvin(studiokey_uvc_t *uvc, int32_t kelvin)
{
	(void)uvc;
	(void)kelvin;
	return false;
}
bool studiokey_uvc_set_sharpness_norm(studiokey_uvc_t *uvc, float norm_0_1)
{
	(void)uvc;
	(void)norm_0_1;
	return false;
}
bool studiokey_uvc_set_gain_norm(studiokey_uvc_t *uvc, float norm_0_1)
{
	(void)uvc;
	(void)norm_0_1;
	return false;
}

#endif

float studiokey_uvc_get_exposure_norm(const studiokey_uvc_state_t *st)
{
	if (!st || !st->available)
		return 0.5f;
	float lo = logf((float)(st->exposure_min > 0 ? st->exposure_min : 1));
	float hi = logf((float)(st->exposure_max > 1 ? st->exposure_max : 2047));
	float cur = logf((float)(st->exposure_cur > 0 ? st->exposure_cur : 1));
	if (hi <= lo)
		return 0.5f;
	float n = (cur - lo) / (hi - lo);
	return n < 0.0f ? 0.0f : (n > 1.0f ? 1.0f : n);
}

float studiokey_uvc_get_sharpness_norm(const studiokey_uvc_state_t *st)
{
	if (!st || !st->available || st->sharpness_max <= st->sharpness_min)
		return 0.2f;
	float n = (float)(st->sharpness_cur - st->sharpness_min) /
		  (float)(st->sharpness_max - st->sharpness_min);
	return n < 0.0f ? 0.0f : (n > 1.0f ? 1.0f : n);
}

float studiokey_uvc_get_gain_norm(const studiokey_uvc_state_t *st)
{
	if (!st || !st->available || st->gain_max <= st->gain_min)
		return 0.25f;
	float n = (float)(st->gain_cur - st->gain_min) /
		  (float)(st->gain_max - st->gain_min);
	return n < 0.0f ? 0.0f : (n > 1.0f ? 1.0f : n);
}
