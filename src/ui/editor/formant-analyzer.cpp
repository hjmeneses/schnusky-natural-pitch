#include "formant-analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace snp {

namespace {

constexpr double kTargetRate = 11025.0; // enough for F1-F3 (below ~3.5 kHz) and the 5 kHz view
constexpr double kWindowSeconds = 0.04;
constexpr int kLowpassTaps = 63;
constexpr double kPreEmphasis = 0.97;
constexpr double kMinFormantHz = 220.0; // below: F0 and the glottal tilt, not a formant (lowest F1 ~250 Hz)
constexpr double kPeakStepHz = 5.0;

} // namespace

int FormantAnalyzer::window_samples(double sample_rate)
{
	return static_cast<int>(std::lround(sample_rate * kWindowSeconds));
}

void FormantAnalyzer::prepare(double sample_rate)
{
	sample_rate_ = sample_rate;
	decimation_ = std::max(1, static_cast<int>(std::floor(sample_rate / kTargetRate)));
	rate_ = sample_rate / decimation_;
	// Rule of thumb for LPC on speech: 2 poles per kHz of bandwidth, plus a few for the source
	order_ = std::clamp(static_cast<int>(rate_ / 1000.0) + 2, 8, 16);

	// Windowed-sinc low-pass at 90 % of the new Nyquist
	lowpass_.assign(kLowpassTaps, 0.0);
	const double fc = 0.45 / decimation_;
	const int mid = kLowpassTaps / 2;
	double sum = 0.0;
	for (int i = 0; i < kLowpassTaps; ++i) {
		const int k = i - mid;
		const double sinc = k == 0 ? 2.0 * fc
					   : std::sin(2.0 * std::numbers::pi * fc * k) / (std::numbers::pi * k);
		const double w = 0.54 - 0.46 * std::cos(2.0 * std::numbers::pi * i / (kLowpassTaps - 1));
		lowpass_[size_t(i)] = sinc * w;
		sum += lowpass_[size_t(i)];
	}
	for (double &c : lowpass_)
		c /= sum;
}

FormantFrame FormantAnalyzer::analyze(const float *x, int n, double sample_rate)
{
	FormantFrame out;
	if (sample_rate != sample_rate_)
		prepare(sample_rate);
	if (n < kLowpassTaps * 2)
		return out;

	// Low-pass and decimate
	work_.clear();
	for (int i = kLowpassTaps - 1; i < n; i += decimation_) {
		double s = 0.0;
		for (int k = 0; k < kLowpassTaps; ++k)
			s += lowpass_[size_t(k)] * x[i - k];
		work_.push_back(s);
	}
	const size_t m = work_.size();
	if (m <= size_t(order_) * 2)
		return out;

	// Pre-emphasis (flattens the glottal tilt so the formants stand out), then a Hamming window
	for (size_t i = m - 1; i > 0; --i)
		work_[i] -= kPreEmphasis * work_[i - 1];
	for (size_t i = 0; i < m; ++i)
		work_[i] *= 0.54 - 0.46 * std::cos(2.0 * std::numbers::pi * double(i) / double(m - 1));

	// Autocorrelation and Levinson-Durbin
	const int p = order_;
	std::vector<double> r(size_t(p) + 1, 0.0), a(size_t(p) + 1, 0.0), prev(size_t(p) + 1, 0.0);
	for (int k = 0; k <= p; ++k)
		for (size_t i = size_t(k); i < m; ++i)
			r[size_t(k)] += work_[i] * work_[i - size_t(k)];
	if (r[0] < 1e-9) // silence
		return out;
	r[0] *= 1.0 + 1e-9; // tiny white-noise floor keeps the recursion stable
	a[0] = 1.0;
	double err = r[0];
	for (int i = 1; i <= p; ++i) {
		double acc = r[size_t(i)];
		for (int j = 1; j < i; ++j)
			acc += a[size_t(j)] * r[size_t(i - j)];
		const double k = -acc / err;
		prev = a;
		for (int j = 1; j < i; ++j)
			a[size_t(j)] = prev[size_t(j)] + k * prev[size_t(i - j)];
		a[size_t(i)] = k;
		err *= 1.0 - k * k;
		if (err <= 0.0)
			return out;
	}

	// |1 / A(e^jw)| in dB
	auto envelope_db = [&](double hz) {
		const double w = 2.0 * std::numbers::pi * hz / rate_;
		std::complex<double> sum = 0.0;
		for (int k = 0; k <= p; ++k)
			sum += a[size_t(k)] * std::polar(1.0, -w * k);
		return -20.0 * std::log10(std::max(std::abs(sum), 1e-12));
	};

	const double top = std::min(FormantFrame::kMaxHz, rate_ * 0.5);
	float peak = -1e9f;
	for (int i = 0; i < FormantFrame::kBins; ++i) {
		const double hz = i * FormantFrame::kMaxHz / (FormantFrame::kBins - 1);
		const float db = hz <= top ? float(envelope_db(hz)) : -120.0f;
		out.envelope_db[size_t(i)] = db;
		peak = std::max(peak, db);
	}
	for (float &v : out.envelope_db)
		v -= peak;

	// Formants: the first three local maxima of the envelope above the F0 region, refined by a parabola
	int found = 0;
	double y0 = envelope_db(kMinFormantHz - kPeakStepHz), y1 = envelope_db(kMinFormantHz);
	for (double hz = kMinFormantHz + kPeakStepHz; hz < top && found < 3; hz += kPeakStepHz) {
		const double y2 = envelope_db(hz);
		if (y1 > y0 && y1 >= y2) {
			const double den = y0 - 2.0 * y1 + y2;
			const double shift = den != 0.0 ? 0.5 * (y0 - y2) / den : 0.0;
			out.formant_hz[size_t(found++)] = float(hz - kPeakStepHz + shift * kPeakStepHz);
		}
		y0 = y1;
		y1 = y2;
	}
	out.valid = found > 0;
	return out;
}

} // namespace snp
