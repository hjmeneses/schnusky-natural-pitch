#include "filter-settings.hpp"

#include "audio/presets.hpp"

#include <cmath>
#include <cstring>

namespace snp {

namespace {

long long pct(float v)
{
	return std::llround(v * 100.0f);
}

bool matches(obs_data_t *s, const PresetInfo &p)
{
	return obs_data_get_int(s, key::depth) == pct(p.depth) &&
	       obs_data_get_int(s, key::resonance) == pct(p.resonance) &&
	       obs_data_get_int(s, key::naturalness) == pct(p.naturalness) &&
	       obs_data_get_int(s, key::warmth) == pct(p.warmth) &&
	       obs_data_get_int(s, key::presence) == pct(p.presence);
}

const PresetInfo *selected(const char *id)
{
	Preset preset;
	if (!preset_from_id(id, preset) || preset == Preset::Custom)
		return nullptr;
	return preset_info(preset);
}

} // namespace

VoiceParams read_params(obs_data_t *s)
{
	VoiceParams p;
	p.depth = float(obs_data_get_int(s, key::depth)) / 100.0f;
	p.resonance = float(obs_data_get_int(s, key::resonance)) / 100.0f;
	p.naturalness = float(obs_data_get_int(s, key::naturalness)) / 100.0f;
	p.warmth = float(obs_data_get_int(s, key::warmth)) / 100.0f;
	p.presence = float(obs_data_get_int(s, key::presence)) / 100.0f;
	p.shelf_hz = float(obs_data_get_int(s, key::shelf_hz));
	p.presence_hz = float(obs_data_get_int(s, key::presence_hz));
	p.comp_threshold_db = float(obs_data_get_double(s, key::threshold));
	p.ceiling_db = float(obs_data_get_double(s, key::ceiling));
	p.breath_reduction_db = float(obs_data_get_int(s, key::breath_reduction));
	p.silence_gate_db = float(obs_data_get_int(s, key::silence_gate));
	p.creative = std::strcmp(obs_data_get_string(s, key::pitch_engine), "creative") == 0;
	const long long window_ms = obs_data_get_int(s, key::creative_window);
	p.creative_window = window_ms >= 160 ? 2 : window_ms >= 120 ? 1 : 0;
	p.bypass_awareness = obs_data_get_bool(s, key::bypass_awareness);
	p.bypass_pitch = obs_data_get_bool(s, key::bypass_pitch);
	p.bypass_hpf = obs_data_get_bool(s, key::bypass_hpf);
	p.bypass_eq = obs_data_get_bool(s, key::bypass_eq);
	p.bypass_saturation = obs_data_get_bool(s, key::bypass_saturation);
	p.bypass_compressor = obs_data_get_bool(s, key::bypass_compressor);
	p.bypass_limiter = obs_data_get_bool(s, key::bypass_limiter);
	return p;
}

void set_defaults(obs_data_t *s)
{
	const PresetInfo &n = kPresets[0];
	obs_data_set_default_string(s, key::preset, n.id);
	obs_data_set_default_int(s, key::depth, pct(n.depth));
	obs_data_set_default_int(s, key::resonance, pct(n.resonance));
	obs_data_set_default_int(s, key::naturalness, pct(n.naturalness));
	obs_data_set_default_int(s, key::warmth, pct(n.warmth));
	obs_data_set_default_int(s, key::presence, pct(n.presence));
	obs_data_set_default_int(s, key::shelf_hz, 160);
	obs_data_set_default_int(s, key::presence_hz, 3500);
	obs_data_set_default_double(s, key::threshold, -22.0);
	obs_data_set_default_double(s, key::ceiling, -1.0);
	obs_data_set_default_int(s, key::breath_reduction, 0);
	obs_data_set_default_int(s, key::silence_gate, 0);
	obs_data_set_default_string(s, key::pitch_engine, "psola");
	obs_data_set_default_int(s, key::creative_window, 80);
}

void write_default_values(obs_data_t *s)
{
	obs_data_t *d = obs_data_create();
	set_defaults(d);
	obs_data_set_string(s, key::preset, obs_data_get_default_string(d, key::preset));
	obs_data_set_string(s, key::pitch_engine, obs_data_get_default_string(d, key::pitch_engine));
	obs_data_set_int(s, key::creative_window, obs_data_get_default_int(d, key::creative_window));
	for (const char *k : {key::depth, key::resonance, key::naturalness, key::warmth, key::presence, key::shelf_hz,
			      key::presence_hz, key::breath_reduction, key::silence_gate})
		obs_data_set_int(s, k, obs_data_get_default_int(d, k));
	for (const char *k : {key::threshold, key::ceiling})
		obs_data_set_double(s, k, obs_data_get_default_double(d, k));
	for (const char *k : {key::bypass_awareness, key::bypass_pitch, key::bypass_hpf, key::bypass_eq,
			      key::bypass_saturation, key::bypass_compressor, key::bypass_limiter})
		obs_data_set_bool(s, k, false);
	obs_data_release(d);
}

bool apply_preset(obs_data_t *s, const char *preset_id)
{
	const PresetInfo *p = selected(preset_id);
	if (!p || matches(s, *p))
		return false;
	obs_data_set_int(s, key::depth, pct(p->depth));
	obs_data_set_int(s, key::resonance, pct(p->resonance));
	obs_data_set_int(s, key::naturalness, pct(p->naturalness));
	obs_data_set_int(s, key::warmth, pct(p->warmth));
	obs_data_set_int(s, key::presence, pct(p->presence));
	return true;
}

bool mark_custom_if_changed(obs_data_t *s)
{
	const PresetInfo *p = selected(obs_data_get_string(s, key::preset));
	if (!p || matches(s, *p))
		return false;
	obs_data_set_string(s, key::preset, "custom");
	return true;
}

} // namespace snp
