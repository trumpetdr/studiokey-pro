#include <obs-module.h>

/*
 * Declare OBS module explicitly with API version 30.0.0 so a single binary
 * loads cleanly on OBS Studio 30, 31, 32, and 33+ (we only use core libobs
 * C APIs that have been ABI-stable since OBS 28).
 */
static obs_module_t *obs_module_pointer = NULL;

MODULE_EXPORT void obs_module_set_pointer(obs_module_t *module)
{
	obs_module_pointer = module;
}

obs_module_t *obs_current_module(void)
{
	return obs_module_pointer;
}

MODULE_EXPORT uint32_t obs_module_ver(void)
{
	return MAKE_SEMANTIC_VERSION(30, 0, 0);
}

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
