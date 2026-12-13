// offline-render: WAV in -> WAV out through the same engine OBS runs, to iterate on the DSP and make
// A/B files without opening OBS.
//
//   offline-render in.wav out.wav [--preset natural|broadcaster|cinematic|dark]
//                  [--depth 0..100] [--warmth 0..100] [--presence 0..100] [--naturalness 0..100]
//                  [--bypass]   (only the engine's delay, to line up an A/B pair)

#include "../../src/audio/presets.hpp"
#include "../../src/audio/voice-engine.hpp"
#include "wav.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

int main(int argc, char **argv)
{
	if (argc < 3) {
		std::fprintf(stderr, "usage: offline-render in.wav out.wav [--preset name] [--depth N] [--warmth N] "
				     "[--presence N] [--naturalness N] [--bypass]\n");
		return 2;
	}

	snp::VoiceParams p = snp::preset_params(snp::Preset::Natural);
	bool bypass = false;
	for (int i = 3; i < argc; ++i) {
		const std::string a = argv[i];
		auto next = [&]() -> float {
			return i + 1 < argc ? std::strtof(argv[++i], nullptr) / 100.0f : 0.0f;
		};
		if (a == "--preset" && i + 1 < argc) {
			snp::Preset pr;
			if (!snp::preset_from_id(argv[++i], pr)) {
				std::fprintf(stderr, "unknown preset %s\n", argv[i]);
				return 2;
			}
			p = snp::preset_params(pr);
		} else if (a == "--depth")
			p.depth = next();
		else if (a == "--warmth")
			p.warmth = next();
		else if (a == "--presence")
			p.presence = next();
		else if (a == "--naturalness")
			p.naturalness = next();
		else if (a == "--bypass")
			bypass = true;
		else {
			std::fprintf(stderr, "unknown option %s\n", a.c_str());
			return 2;
		}
	}
	if (bypass) {
		p.bypass_hpf = p.bypass_eq = p.bypass_saturation = p.bypass_compressor = p.bypass_limiter = true;
	}

	wav::Audio in;
	std::string err;
	if (!wav::read(argv[1], in, err)) {
		std::fprintf(stderr, "%s\n", err.c_str());
		return 1;
	}

	snp::VoiceEngine engine;
	engine.set_params(p);
	engine.prepare(in.sample_rate);

	// Same as the plugin: downmix to mono, process, duplicate. The engine's delay is removed at the end so
	// the output lines up with the input sample for sample.
	const int lat = engine.latency_samples();
	const size_t frames = in.frames();
	wav::Audio out;
	out.sample_rate = in.sample_rate;
	out.channels = in.channels;
	out.data.assign(in.channels, std::vector<float>(frames));

	const auto t0 = std::chrono::steady_clock::now();
	float peak = 0.0f;
	for (size_t i = 0; i < frames + lat; ++i) {
		float m = 0.0f;
		if (i < frames) {
			for (int c = 0; c < in.channels; ++c)
				m += in.data[c][i];
			m /= in.channels;
		}
		const float y = engine.process(m);
		if (i >= size_t(lat)) {
			for (int c = 0; c < in.channels; ++c)
				out.data[c][i - lat] = y;
			peak = std::max(peak, std::fabs(y));
		}
	}
	const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

	if (!wav::write(argv[2], out)) {
		std::fprintf(stderr, "cannot write %s\n", argv[2]);
		return 1;
	}
	const double dur = double(frames) / in.sample_rate;
	std::printf("%s: %.2f s, %d Hz, %d ch | latency %d samples (%.2f ms) | peak %.2f dBFS | %.0fx real time\n",
		    argv[2], dur, in.sample_rate, in.channels, lat, engine.latency_ms(),
		    20.0 * std::log10(peak + 1e-12), secs > 0 ? dur / secs : 0.0);
	return 0;
}
