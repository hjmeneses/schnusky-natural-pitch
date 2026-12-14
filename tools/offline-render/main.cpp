// offline-render: WAV in -> WAV out through the same engine OBS runs, to iterate on the DSP and make
// A/B files without opening OBS.
//
//   offline-render in.wav out.wav [--preset natural|broadcaster|cinematic|dark]
//                  [--depth 0..100] [--resonance 0..100] [--warmth 0..100] [--presence 0..100] [--naturalness 0..100]
//                  [--creative] (Stretch engine: Depth reaches -12 st, high latency) [--window 80|120|160]
//                  [--no-pitch] (Natural Depth only)
//                  [--bypass]   (only the engine's delay, to line up an A/B pair)
//                  [--breath dB] [--gate dB] (breath reduction, silence gate)
//                  [--no-aware] (no voice awareness: every sound treated as a vowel)
//                  [--classes file.txt] (the sound class of every run of the output, for checking by ear)
//
// Prints the median F0 that YIN finds in the input and in the output, to check the pitch shift.

#include "../../src/audio/pitch-detector-yin.hpp"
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
		std::fprintf(
			stderr,
			"usage: offline-render in.wav out.wav [--preset name] [--depth N] [--resonance N] [--warmth N] "
			"[--presence N] [--naturalness N] [--creative] [--window ms] [--no-pitch] [--bypass] [--breath dB] [--gate dB] "
			"[--no-aware] [--classes file.txt]\n");
		return 2;
	}

	snp::VoiceParams p = snp::preset_params(snp::Preset::Natural);
	bool bypass = false;
	std::string classes_path;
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
		else if (a == "--resonance")
			p.resonance = next();
		else if (a == "--warmth")
			p.warmth = next();
		else if (a == "--presence")
			p.presence = next();
		else if (a == "--naturalness")
			p.naturalness = next();
		else if (a == "--creative")
			p.creative = true;
		else if (a == "--window") {
			const float ms = next() * 100.0f; // next() reads percentages
			p.creative_window = ms >= 160 ? 2 : ms >= 120 ? 1 : 0;
		} else if (a == "--no-pitch")
			p.bypass_pitch = true;
		else if (a == "--bypass")
			bypass = true;
		else if (a == "--breath")
			p.breath_reduction_db = next() * 100.0f;
		else if (a == "--gate")
			p.silence_gate_db = next() * 100.0f;
		else if (a == "--no-aware")
			p.bypass_awareness = true;
		else if (a == "--classes" && i + 1 < argc)
			classes_path = argv[++i];
		else {
			std::fprintf(stderr, "unknown option %s\n", a.c_str());
			return 2;
		}
	}
	if (bypass) {
		p.bypass_awareness = true;
		p.bypass_pitch = p.bypass_hpf = p.bypass_eq = p.bypass_saturation = p.bypass_compressor =
			p.bypass_limiter = true;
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

	// F0 of the input and of the output, with two identical detectors (same window, so the same lag).
	// Their floor is 40 Hz: the output can go below the engine's 70 Hz.
	snp::PitchDetectorYin in_yin, out_yin;
	in_yin.prepare(in.sample_rate, 40.0, 400.0);
	out_yin.prepare(in.sample_rate, 40.0, 400.0);
	std::vector<float> in_ring(8192, 0.0f), out_ring(8192, 0.0f);
	// One slot per 256 samples of the input timeline; the output is compared at the same content
	std::vector<float> f0_in((frames + lat) / 256 + 1, 0.0f), f0_out((frames + lat) / 256 + 1, 0.0f);
	std::vector<float> wet(f0_in.size(), 0.0f);
	std::vector<snp::Sound> sound(f0_in.size(), snp::Sound::Silence);
	long long out_pos = -1;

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
		if (i < frames) {
			in_ring[i & 8191] = m;
			in_yin.push(m, in_ring.data(), 8191, (long long)i);
		}
		if (i % 256 == 0)
			f0_in[i / 256] = in_yin.f0_hz();
		if (i >= size_t(lat)) {
			++out_pos;
			out_ring[size_t(out_pos & 8191)] = y;
			out_yin.push(y, out_ring.data(), 8191, out_pos);
			if (out_pos % 256 == 0) {
				f0_out[size_t(out_pos / 256)] = out_yin.f0_hz();
				wet[size_t(out_pos / 256)] = engine.pitch_wet();
				sound[size_t(out_pos / 256)] = engine.sound();
			}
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

	// Pitch shift where both input and output are voiced, frame by frame
	std::vector<float> shift, in_hz;
	int voiced_in = 0;
	for (size_t k = 0; k < f0_in.size(); ++k) {
		if (f0_in[k] > 0)
			++voiced_in;
		if (f0_in[k] > 0 && f0_out[k] > 0) {
			shift.push_back(12.0f * std::log2(f0_out[k] / f0_in[k]));

			in_hz.push_back(f0_in[k]);
		}
	}

	auto pct = [](std::vector<float> v, double q) {
		if (v.empty())
			return 0.0f;
		std::sort(v.begin(), v.end());
		return v[size_t(q * double(v.size() - 1))];
	};

	// Steady frames: fully wet for the whole analysis window (~30 ms), so onsets do not count
	std::vector<float> steady;
	for (size_t k = 6; k < f0_in.size(); ++k) {
		bool ok = f0_in[k] > 0 && f0_out[k] > 0;
		for (size_t j = k - 6; ok && j <= k; ++j)
			ok = wet[j] > 0.99f && f0_in[j] > 0;
		if (ok)
			steady.push_back(12.0f * std::log2(f0_out[k] / f0_in[k]));
	}
	std::printf(
		"F0 in: median %.1f Hz | shift (both voiced, %d of %d frames): median %+.2f st, p10 %+.2f, p90 %+.2f\n",
		pct(in_hz, 0.5), int(shift.size()), voiced_in, pct(shift, 0.5), pct(shift, 0.1), pct(shift, 0.9));
	std::printf("steady voiced frames (%d): median %+.2f st, p10 %+.2f, p90 %+.2f\n", int(steady.size()),
		    pct(steady, 0.5), pct(steady, 0.1), pct(steady, 0.9));

	// Voice awareness: time per sound, and how much pitch shift leaked into the sounds that must not get it
	static const char *const kNames[snp::kSoundCount] = {"silence", "breath", "fricative",
							     "plosive", "nasal",  "vowel"};
	int count[snp::kSoundCount] = {}, leaked = 0, unpitched = 0;
	const size_t used = std::min(sound.size(), frames / 256);
	for (size_t k = 0; k < used; ++k) {
		++count[int(sound[k])];
		if (sound[k] == snp::Sound::Fricative || sound[k] == snp::Sound::Plosive ||
		    sound[k] == snp::Sound::Breath) {
			++unpitched;
			leaked += wet[k] > 0.5f ? 1 : 0;
		}
	}
	std::printf("sounds:");
	for (int s = 0; s < snp::kSoundCount; ++s)
		std::printf(" %s %.0f%%", kNames[s], 100.0 * count[s] / double(std::max<size_t>(1, used)));
	std::printf(" | shifted (wet > 50 %%) in fricative/plosive/breath frames: %d of %d\n", leaked, unpitched);

	if (!classes_path.empty()) {
		if (FILE *f = std::fopen(classes_path.c_str(), "w")) {
			size_t start = 0;
			for (size_t k = 1; k <= used; ++k) {
				if (k == used || sound[k] != sound[start]) {
					std::fprintf(f, "%8.3f %8.3f %s\n", start * 256.0 / in.sample_rate,
						     k * 256.0 / in.sample_rate, kNames[int(sound[start])]);
					start = k;
				}
			}
			std::fclose(f);
		}
	}
	return 0;
}
