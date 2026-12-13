// Schnusky Natural Pitch: OBS audio filter
// Copyright (c) 2026 hjmeneses. MIT License, see LICENSE.

#include <obs-module.h>
#include <media-io/audio-io.h>
#include <plugin-support.h>

#include "audio/presets.hpp"
#include "audio/voice-engine.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace {

constexpr const char *kFilterId = "schnusky_natural_pitch_filter";

constexpr const char *S_PRESET = "preset";
constexpr const char *S_DEPTH = "depth";
constexpr const char *S_NATURALNESS = "naturalness";
constexpr const char *S_WARMTH = "warmth";
constexpr const char *S_PRESENCE = "presence";
constexpr const char *S_LATENCY = "latency_info";
constexpr const char *S_ADVANCED = "advanced";
constexpr const char *S_SHELF_HZ = "shelf_hz";
constexpr const char *S_PRESENCE_HZ = "presence_hz";
constexpr const char *S_THRESHOLD = "comp_threshold";
constexpr const char *S_CEILING = "ceiling";
constexpr const char *S_BYPASS_HPF = "bypass_hpf";
constexpr const char *S_BYPASS_EQ = "bypass_eq";
constexpr const char *S_BYPASS_SAT = "bypass_saturation";
constexpr const char *S_BYPASS_COMP = "bypass_compressor";
constexpr const char *S_BYPASS_LIM = "bypass_limiter";

struct Filter {
	obs_source_t *context = nullptr;
	snp::VoiceEngine engine;
	size_t channels = 2;
};

int pct(float v)
{
	return static_cast<int>(std::lround(v * 100.0f));
}

// --- Presets <-> sliders -------------------------------------------------------------------------
// Choosing a preset writes its values to the sliders; moving a slider away from the preset switches the
// list to "Custom". Both checks compare values, so opening the dialog never overwrites a user's tweak.

bool matches_preset(obs_data_t *s, const snp::PresetInfo &p)
{
	return obs_data_get_int(s, S_DEPTH) == pct(p.depth) &&
	       obs_data_get_int(s, S_NATURALNESS) == pct(p.naturalness) &&
	       obs_data_get_int(s, S_WARMTH) == pct(p.warmth) && obs_data_get_int(s, S_PRESENCE) == pct(p.presence);
}

bool preset_modified(obs_properties_t *, obs_property_t *, obs_data_t *s)
{
	snp::Preset preset;
	if (!snp::preset_from_id(obs_data_get_string(s, S_PRESET), preset) || preset == snp::Preset::Custom)
		return false;
	const snp::PresetInfo *p = snp::preset_info(preset);
	if (!p || matches_preset(s, *p))
		return false;
	obs_data_set_int(s, S_DEPTH, pct(p->depth));
	obs_data_set_int(s, S_NATURALNESS, pct(p->naturalness));
	obs_data_set_int(s, S_WARMTH, pct(p->warmth));
	obs_data_set_int(s, S_PRESENCE, pct(p->presence));
	return true;
}

bool macro_modified(obs_properties_t *, obs_property_t *, obs_data_t *s)
{
	snp::Preset preset;
	if (!snp::preset_from_id(obs_data_get_string(s, S_PRESET), preset) || preset == snp::Preset::Custom)
		return false;
	const snp::PresetInfo *p = snp::preset_info(preset);
	if (!p || matches_preset(s, *p))
		return false;
	obs_data_set_string(s, S_PRESET, "custom");
	return true;
}

// --- Source callbacks ----------------------------------------------------------------------------

const char *get_name(void *)
{
	return obs_module_text("NaturalPitch");
}

void update(void *data, obs_data_t *s)
{
	auto *f = static_cast<Filter *>(data);
	snp::VoiceParams p;
	p.depth = float(obs_data_get_int(s, S_DEPTH)) / 100.0f;
	p.naturalness = float(obs_data_get_int(s, S_NATURALNESS)) / 100.0f;
	p.warmth = float(obs_data_get_int(s, S_WARMTH)) / 100.0f;
	p.presence = float(obs_data_get_int(s, S_PRESENCE)) / 100.0f;
	p.shelf_hz = float(obs_data_get_int(s, S_SHELF_HZ));
	p.presence_hz = float(obs_data_get_int(s, S_PRESENCE_HZ));
	p.comp_threshold_db = float(obs_data_get_double(s, S_THRESHOLD));
	p.ceiling_db = float(obs_data_get_double(s, S_CEILING));
	p.bypass_hpf = obs_data_get_bool(s, S_BYPASS_HPF);
	p.bypass_eq = obs_data_get_bool(s, S_BYPASS_EQ);
	p.bypass_saturation = obs_data_get_bool(s, S_BYPASS_SAT);
	p.bypass_compressor = obs_data_get_bool(s, S_BYPASS_COMP);
	p.bypass_limiter = obs_data_get_bool(s, S_BYPASS_LIM);
	f->engine.set_params(p);
}

void *create(obs_data_t *settings, obs_source_t *context)
{
	auto *f = new (std::nothrow) Filter();
	if (!f)
		return nullptr;
	f->context = context;
	audio_t *audio = obs_get_audio();
	f->channels = audio_output_get_channels(audio);
	update(f, settings);
	f->engine.prepare(double(audio_output_get_sample_rate(audio)));
	obs_log(LOG_INFO, "'%s': %zu ch, %.0f Hz, latency %d samples (%.2f ms)",
		obs_source_get_name(obs_filter_get_parent(context))
			? obs_source_get_name(obs_filter_get_parent(context))
			: obs_source_get_name(context),
		f->channels, f->engine.sample_rate(), f->engine.latency_samples(), f->engine.latency_ms());
	return f;
}

void destroy(void *data)
{
	delete static_cast<Filter *>(data);
}

// Audio thread: no allocation, no locks, no I/O
obs_audio_data *filter_audio(void *data, obs_audio_data *audio)
{
	auto *f = static_cast<Filter *>(data);
	const size_t channels = f->channels;
	float *ch[MAX_AV_PLANES] = {};
	size_t active = 0;
	for (size_t c = 0; c < channels && c < MAX_AV_PLANES; ++c) {
		ch[c] = reinterpret_cast<float *>(audio->data[c]);
		if (ch[c])
			++active;
	}
	if (!active)
		return audio;
	const float inv = 1.0f / float(active);

	// Mono downmix -> engine -> same signal on every channel
	for (uint32_t i = 0; i < audio->frames; ++i) {
		float m = 0.0f;
		for (size_t c = 0; c < channels; ++c)
			if (ch[c])
				m += ch[c][i];
		const float y = f->engine.process(m * inv);
		for (size_t c = 0; c < channels; ++c)
			if (ch[c])
				ch[c][i] = y;
	}
	return audio;
}

void get_defaults(obs_data_t *s)
{
	const snp::PresetInfo &n = snp::kPresets[0];
	obs_data_set_default_string(s, S_PRESET, n.id);
	obs_data_set_default_int(s, S_DEPTH, pct(n.depth));
	obs_data_set_default_int(s, S_NATURALNESS, pct(n.naturalness));
	obs_data_set_default_int(s, S_WARMTH, pct(n.warmth));
	obs_data_set_default_int(s, S_PRESENCE, pct(n.presence));
	obs_data_set_default_int(s, S_SHELF_HZ, 160);
	obs_data_set_default_int(s, S_PRESENCE_HZ, 3500);
	obs_data_set_default_double(s, S_THRESHOLD, -22.0);
	obs_data_set_default_double(s, S_CEILING, -1.0);
}

obs_properties_t *get_properties(void *data)
{
	auto *f = static_cast<Filter *>(data);
	obs_properties_t *props = obs_properties_create();

	obs_property_t *list = obs_properties_add_list(props, S_PRESET, obs_module_text("Preset"), OBS_COMBO_TYPE_LIST,
						       OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(list, obs_module_text("Preset.Natural"), "natural");
	obs_property_list_add_string(list, obs_module_text("Preset.Broadcaster"), "broadcaster");
	obs_property_list_add_string(list, obs_module_text("Preset.Cinematic"), "cinematic");
	obs_property_list_add_string(list, obs_module_text("Preset.Dark"), "dark");
	obs_property_list_add_string(list, obs_module_text("Preset.Custom"), "custom");
	obs_property_set_modified_callback(list, preset_modified);

	const struct {
		const char *key, *label, *tip;
	} macros[] = {
		{S_DEPTH, "Depth", "Depth.Tip"},
		{S_NATURALNESS, "Naturalness", "Naturalness.Tip"},
		{S_WARMTH, "Warmth", "Warmth.Tip"},
		{S_PRESENCE, "Presence", "Presence.Tip"},
	};
	for (const auto &m : macros) {
		obs_property_t *p = obs_properties_add_int_slider(props, m.key, obs_module_text(m.label), 0, 100, 1);
		obs_property_int_set_suffix(p, " %");
		obs_property_set_long_description(p, obs_module_text(m.tip));
		obs_property_set_modified_callback(p, macro_modified);
	}

	// Latency of the current mode, read only (OBS has no way for a filter to report it)
	char info[160];
	std::snprintf(info, sizeof info, obs_module_text("Latency.Value"), f ? f->engine.latency_ms() : 0.0);
	obs_property_t *lat = obs_properties_add_text(props, S_LATENCY, info, OBS_TEXT_INFO);
	obs_property_set_long_description(lat, obs_module_text("Latency.Tip"));

	obs_properties_t *adv = obs_properties_create();
	obs_property_t *p = obs_properties_add_int_slider(adv, S_SHELF_HZ, obs_module_text("ShelfHz"), 60, 400, 5);
	obs_property_int_set_suffix(p, " Hz");
	p = obs_properties_add_int_slider(adv, S_PRESENCE_HZ, obs_module_text("PresenceHz"), 1500, 8000, 50);
	obs_property_int_set_suffix(p, " Hz");
	p = obs_properties_add_float_slider(adv, S_THRESHOLD, obs_module_text("Threshold"), -50.0, 0.0, 0.5);
	obs_property_float_set_suffix(p, " dB");
	p = obs_properties_add_float_slider(adv, S_CEILING, obs_module_text("Ceiling"), -12.0, 0.0, 0.1);
	obs_property_float_set_suffix(p, " dBFS");
	obs_properties_add_bool(adv, S_BYPASS_HPF, obs_module_text("Bypass.Hpf"));
	obs_properties_add_bool(adv, S_BYPASS_EQ, obs_module_text("Bypass.Eq"));
	obs_properties_add_bool(adv, S_BYPASS_SAT, obs_module_text("Bypass.Saturation"));
	obs_properties_add_bool(adv, S_BYPASS_COMP, obs_module_text("Bypass.Compressor"));
	obs_properties_add_bool(adv, S_BYPASS_LIM, obs_module_text("Bypass.Limiter"));
	obs_properties_add_group(props, S_ADVANCED, obs_module_text("Advanced"), OBS_GROUP_NORMAL, adv);

	return props;
}

} // namespace

void natural_pitch_register(void)
{
	obs_source_info info = {};
	info.id = kFilterId;
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_AUDIO;
	info.get_name = get_name;
	info.create = create;
	info.destroy = destroy;
	info.update = update;
	info.filter_audio = filter_audio;
	info.get_defaults = get_defaults;
	info.get_properties = get_properties;
	obs_register_source(&info);
}
