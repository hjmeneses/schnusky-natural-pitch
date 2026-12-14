#pragma once

// Settings of the filter: the single source of truth shared by the OBS properties and the editor.

#include <obs-module.h>

#include "audio/voice-engine.hpp"

namespace snp {

inline constexpr const char *kFilterId = "schnusky_natural_pitch_filter";

namespace key {
inline constexpr const char *preset = "preset";
inline constexpr const char *depth = "depth";
inline constexpr const char *resonance = "resonance";
inline constexpr const char *naturalness = "naturalness";
inline constexpr const char *warmth = "warmth";
inline constexpr const char *presence = "presence";
inline constexpr const char *shelf_hz = "shelf_hz";
inline constexpr const char *presence_hz = "presence_hz";
inline constexpr const char *threshold = "comp_threshold";
inline constexpr const char *ceiling = "ceiling";
inline constexpr const char *breath_reduction = "breath_reduction";
inline constexpr const char *silence_gate = "silence_gate";
inline constexpr const char *pitch_engine = "pitch_engine";       // "psola" or "creative"
inline constexpr const char *creative_window = "creative_window"; // Stretch window in ms: 80, 120 or 160
inline constexpr const char *bypass_awareness = "bypass_awareness";
inline constexpr const char *bypass_pitch = "bypass_pitch";
inline constexpr const char *bypass_hpf = "bypass_hpf";
inline constexpr const char *bypass_eq = "bypass_eq";
inline constexpr const char *bypass_saturation = "bypass_saturation";
inline constexpr const char *bypass_compressor = "bypass_compressor";
inline constexpr const char *bypass_limiter = "bypass_limiter";
} // namespace key

// The five macro sliders, in the order both UIs show them
inline constexpr const char *kMacroKeys[] = {key::depth, key::resonance, key::naturalness, key::warmth, key::presence};

VoiceParams read_params(obs_data_t *s);
void set_defaults(obs_data_t *s);
// Writes the default values themselves (for a "reset" button: obs_source_update only applies values)
void write_default_values(obs_data_t *s);

// Writes the preset's slider values into s. Returns false (and changes nothing) for "custom", unknown ids
// or when the sliders already match.
bool apply_preset(obs_data_t *s, const char *preset_id);

// When the sliders no longer match the selected preset, switches it to "custom". Returns true if it did.
bool mark_custom_if_changed(obs_data_t *s);

} // namespace snp
