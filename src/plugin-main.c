#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("studiokey-pro", "en-US")

extern struct obs_source_info studiokey_filter_info;

const char *obs_module_name(void)
{
	return "StudioKey Pro (Broadcast Auto Chroma Key)";
}

const char *obs_module_description(void)
{
	return "Broadcast-grade automatic chroma keyer with 2D virtual clean plate, "
	       "per-pixel IBK clean plate capture, webcam MJPEG/4:2:0 chroma "
	       "reconstruction, Ultimatte-style despill, and live background light wrap.";
}

bool obs_module_load(void)
{
	obs_register_source(&studiokey_filter_info);
	blog(LOG_INFO, "[StudioKey Pro] Loaded successfully.");
	return true;
}

void obs_module_unload(void)
{
	blog(LOG_INFO, "[StudioKey Pro] Unloaded.");
}
