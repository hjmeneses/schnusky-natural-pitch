// Schnusky Natural Pitch
// Copyright (c) 2026 hjmeneses. MIT License, see LICENSE.

#include <obs-module.h>
#include <plugin-support.h>

void natural_pitch_register(void);
void natural_pitch_unload(void);

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

const char *obs_module_description(void)
{
	return obs_module_text("Description");
}

bool obs_module_load(void)
{
	natural_pitch_register();
	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	natural_pitch_unload();
	obs_log(LOG_INFO, "plugin unloaded");
}
