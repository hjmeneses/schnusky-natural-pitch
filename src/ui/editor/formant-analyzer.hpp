#pragma once

// LPC spectral envelope and formants F1-F3 for the editor's graph (milestone 4). UI thread only: it may
// allocate. No Qt or OBS, so the DSP tests can check it on synthetic vowels.

#include <array>
#include <vector>

namespace snp {

struct FormantFrame {
	static constexpr int kBins = 200;
	static constexpr double kMaxHz = 5000.0;
	std::array<float, kBins> envelope_db{}; // bin i covers i * kMaxHz / (kBins - 1) Hz
	std::array<float, 3> formant_hz{};      // F1, F2, F3; 0 = not found
	bool valid = false;
};

class FormantAnalyzer {
public:
	// Analysis window, in samples at the input rate (about 40 ms)
	static int window_samples(double sample_rate);

	// x: the newest window_samples() samples. Envelope in dB, the strongest bin at 0 dB.
	FormantFrame analyze(const float *x, int n, double sample_rate);

private:
	void prepare(double sample_rate);

	double sample_rate_ = 0.0;
	int decimation_ = 1;
	double rate_ = 0.0; // after decimation
	int order_ = 12;
	std::vector<double> lowpass_; // anti-alias filter before decimation
	std::vector<double> work_;
};

} // namespace snp
