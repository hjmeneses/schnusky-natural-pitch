#pragma once

#include "voice-engine.hpp"

#include <cstring>

namespace snp {

enum class Preset { Natural, Broadcaster, Cinematic, DarkVoice, Custom };

struct PresetInfo {
	Preset preset;
	const char *id;
	float depth, resonance, naturalness, warmth, presence;
};

// Dark Voice asks for the most depth and the longest vocal tract (Resonance, Hito 4).
inline constexpr PresetInfo kPresets[] = {
	{Preset::Natural, "natural", 0.35f, 0.25f, 0.90f, 0.15f, 0.50f},
	{Preset::Broadcaster, "broadcaster", 0.50f, 0.30f, 0.70f, 0.20f, 0.65f},
	{Preset::Cinematic, "cinematic", 0.70f, 0.45f, 0.80f, 0.30f, 0.45f},
	{Preset::DarkVoice, "dark", 0.90f, 0.60f, 0.75f, 0.35f, 0.35f},
};

inline bool preset_from_id(const char *id, Preset &out)
{
	for (const auto &p : kPresets) {
		if (id && !std::strcmp(id, p.id)) {
			out = p.preset;
			return true;
		}
	}
	if (id && !std::strcmp(id, "custom")) {
		out = Preset::Custom;
		return true;
	}
	return false;
}

inline const PresetInfo *preset_info(Preset preset)
{
	for (const auto &p : kPresets)
		if (p.preset == preset)
			return &p;
	return nullptr;
}

inline VoiceParams preset_params(Preset preset)
{
	VoiceParams v;
	if (const PresetInfo *p = preset_info(preset)) {
		v.depth = p->depth;
		v.resonance = p->resonance;
		v.naturalness = p->naturalness;
		v.warmth = p->warmth;
		v.presence = p->presence;
	}
	return v;
}

} // namespace snp
