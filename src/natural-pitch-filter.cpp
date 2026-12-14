// Schnusky Natural Pitch: OBS audio filter
// Copyright (c) 2026 hjmeneses. MIT License, see LICENSE.

#include <obs-module.h>
#include <media-io/audio-io.h>
#include <plugin-support.h>

#include "audio/voice-engine.hpp"
#include "filter-settings.hpp"
#include "ui/editor/telemetry-buffer.hpp"
#ifdef SNP_ENABLE_EDITOR
#include "ui/editor/editor.hpp"
#endif

#include <cstdio>
#include <memory>
#include <new>

namespace {

using namespace snp;

constexpr const char *S_LATENCY = "latency_info";
constexpr const char *S_ADVANCED = "advanced";

struct Filter {
	obs_source_t *context = nullptr;
	VoiceEngine engine;
	size_t channels = 2;
	// Shared with the editor, which may outlive this struct by a few UI events
	std::shared_ptr<TelemetryBuffer> telemetry = std::make_shared<TelemetryBuffer>();
	TelemetryAccumulator accumulator;
};

// --- Presets <-> sliders -------------------------------------------------------------------------
// Choosing a preset writes its values to the sliders; moving a slider away from the preset switches the
// list to "Custom". Both compare values, so opening the dialog never overwrites a user's tweak.

bool preset_modified(obs_properties_t *, obs_property_t *, obs_data_t *s)
{
	return apply_preset(s, obs_data_get_string(s, key::preset));
}

bool macro_modified(obs_properties_t *, obs_property_t *, obs_data_t *s)
{
	return mark_custom_if_changed(s);
}

// The latency line follows the engine chosen in the dialog (OBS has no way for a filter to report it)
void set_latency_text(obs_property_t *lat, const Filter *f, int mode)
{
	char info[200];
	std::snprintf(info, sizeof info, obs_module_text(mode > 0 ? "Latency.ValueCreative" : "Latency.Value"),
		      f ? f->engine.latency_ms(mode) : 0.0);
	obs_property_set_description(lat, info);
}

bool engine_modified(obs_properties_t *props, obs_property_t *, obs_data_t *s)
{
	set_latency_text(obs_properties_get(props, S_LATENCY),
			 static_cast<const Filter *>(obs_properties_get_param(props)), pitch_mode(read_params(s)));
	// The window only matters for the Creative engine (obs_properties_get also looks inside groups)
	obs_property_set_visible(obs_properties_get(props, key::creative_window), read_params(s).creative);
	return true;
}

// --- Source callbacks ----------------------------------------------------------------------------

const char *get_name(void *)
{
	return obs_module_text("NaturalPitch");
}

void update(void *data, obs_data_t *s)
{
	static_cast<Filter *>(data)->engine.set_params(read_params(s));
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
	obs_log(LOG_INFO, "'%s': %zu ch, %.0f Hz, latency %d samples (%.2f ms)", obs_source_get_name(context),
		f->channels, f->engine.sample_rate(), f->engine.latency_samples(), f->engine.latency_ms());
	return f;
}

void destroy(void *data)
{
	auto *f = static_cast<Filter *>(data);
#ifdef SNP_ENABLE_EDITOR
	editor::close(f);
#endif
	delete f;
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
	const bool listening = f->telemetry->listening();

	// Mono downmix -> engine -> same signal on every channel
	for (uint32_t i = 0; i < audio->frames; ++i) {
		float m = 0.0f;
		for (size_t c = 0; c < channels; ++c)
			if (ch[c])
				m += ch[c][i];
		m *= inv;
		const float y = f->engine.process(m);
		for (size_t c = 0; c < channels; ++c)
			if (ch[c])
				ch[c][i] = y;
		if (listening) {
			f->accumulator.add(m, y);
			f->telemetry->tap.push(m, y);
		}
	}
	if (listening)
		f->accumulator.flush(*f->telemetry, f->engine.gain_reduction_db(), f->engine.f0_hz(),
				     static_cast<int>(f->engine.sound()));
	return audio;
}

void get_defaults(obs_data_t *s)
{
	set_defaults(s);
}

#ifdef SNP_ENABLE_EDITOR
bool open_editor_clicked(obs_properties_t *, obs_property_t *, void *data)
{
	auto *f = static_cast<Filter *>(data);
	if (f)
		editor::open(f, f->context, f->telemetry);
	return false;
}
#endif

obs_properties_t *get_properties(void *data)
{
	auto *f = static_cast<Filter *>(data);
	obs_properties_t *props = obs_properties_create();
	obs_properties_set_param(props, f, nullptr); // for engine_modified

#ifdef SNP_ENABLE_EDITOR
	obs_properties_add_button2(props, "open_editor", obs_module_text("OpenEditor"), open_editor_clicked, f);
#endif

	obs_property_t *list = obs_properties_add_list(props, key::preset, obs_module_text("Preset"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(list, obs_module_text("Preset.Natural"), "natural");
	obs_property_list_add_string(list, obs_module_text("Preset.Broadcaster"), "broadcaster");
	obs_property_list_add_string(list, obs_module_text("Preset.Cinematic"), "cinematic");
	obs_property_list_add_string(list, obs_module_text("Preset.Dark"), "dark");
	obs_property_list_add_string(list, obs_module_text("Preset.Custom"), "custom");
	obs_property_set_modified_callback(list, preset_modified);

	const struct {
		const char *key, *label, *tip;
	} macros[] = {
		{key::depth, "Depth", "Depth.Tip"},
		{key::resonance, "Resonance", "Resonance.Tip"},
		{key::naturalness, "Naturalness", "Naturalness.Tip"},
		{key::warmth, "Warmth", "Warmth.Tip"},
		{key::presence, "Presence", "Presence.Tip"},
	};
	for (const auto &m : macros) {
		obs_property_t *p = obs_properties_add_int_slider(props, m.key, obs_module_text(m.label), 0, 100, 1);
		obs_property_int_set_suffix(p, " %");
		obs_property_set_long_description(p, obs_module_text(m.tip));
		obs_property_set_modified_callback(p, macro_modified);
	}

	// Latency of the current mode, read only (OBS has no way for a filter to report it)
	obs_property_t *lat = obs_properties_add_text(props, S_LATENCY, "", OBS_TEXT_INFO);
	set_latency_text(lat, f, f ? f->engine.mode() : 0);
	obs_property_set_long_description(lat, obs_module_text("Latency.Tip"));

	obs_properties_t *adv = obs_properties_create();
	obs_property_t *p = obs_properties_add_int_slider(adv, key::shelf_hz, obs_module_text("ShelfHz"), 60, 400, 5);
	obs_property_int_set_suffix(p, " Hz");
	p = obs_properties_add_int_slider(adv, key::presence_hz, obs_module_text("PresenceHz"), 1500, 8000, 50);
	obs_property_int_set_suffix(p, " Hz");
	p = obs_properties_add_float_slider(adv, key::threshold, obs_module_text("Threshold"), -50.0, 0.0, 0.5);
	obs_property_float_set_suffix(p, " dB");
	p = obs_properties_add_float_slider(adv, key::ceiling, obs_module_text("Ceiling"), -12.0, 0.0, 0.1);
	obs_property_float_set_suffix(p, " dBFS");
	p = obs_properties_add_int_slider(adv, key::breath_reduction, obs_module_text("BreathReduction"), 0, 24, 1);
	obs_property_int_set_suffix(p, " dB");
	obs_property_set_long_description(p, obs_module_text("BreathReduction.Tip"));
	p = obs_properties_add_int_slider(adv, key::silence_gate, obs_module_text("SilenceGate"), 0, 30, 1);
	obs_property_int_set_suffix(p, " dB");
	obs_property_set_long_description(p, obs_module_text("SilenceGate.Tip"));
	obs_property_t *engine = obs_properties_add_list(adv, key::pitch_engine, obs_module_text("PitchEngine"),
							 OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(engine, obs_module_text("PitchEngine.Psola"), "psola");
	obs_property_list_add_string(engine, obs_module_text("PitchEngine.Creative"), "creative");
	obs_property_set_long_description(engine, obs_module_text("PitchEngine.Tip"));
	obs_property_set_modified_callback(engine, engine_modified);
	obs_property_t *window = obs_properties_add_list(adv, key::creative_window, obs_module_text("CreativeWindow"),
							 OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(window, obs_module_text("CreativeWindow.80"), 80);
	obs_property_list_add_int(window, obs_module_text("CreativeWindow.120"), 120);
	obs_property_list_add_int(window, obs_module_text("CreativeWindow.160"), 160);
	obs_property_set_long_description(window, obs_module_text("CreativeWindow.Tip"));
	obs_property_set_modified_callback(window, engine_modified);
	p = obs_properties_add_bool(adv, key::bypass_awareness, obs_module_text("Bypass.Awareness"));
	obs_property_set_long_description(p, obs_module_text("Bypass.Awareness.Tip"));
	obs_properties_add_bool(adv, key::bypass_pitch, obs_module_text("Bypass.Pitch"));
	obs_properties_add_bool(adv, key::bypass_hpf, obs_module_text("Bypass.Hpf"));
	obs_properties_add_bool(adv, key::bypass_eq, obs_module_text("Bypass.Eq"));
	obs_properties_add_bool(adv, key::bypass_saturation, obs_module_text("Bypass.Saturation"));
	obs_properties_add_bool(adv, key::bypass_compressor, obs_module_text("Bypass.Compressor"));
	obs_properties_add_bool(adv, key::bypass_limiter, obs_module_text("Bypass.Limiter"));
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

void natural_pitch_unload(void)
{
#ifdef SNP_ENABLE_EDITOR
	editor::close_all();
#endif
}
