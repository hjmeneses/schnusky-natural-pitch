#include "voicing-detector.hpp"

#include <algorithm>
#include <cmath>

namespace snp {

namespace {

float db(float power)
{
	return 10.0f * std::log10(power + 1e-12f);
}

} // namespace

void VoicingDetector::prepare(double sample_rate)
{
	hop_ = std::max(16, static_cast<int>(std::lround(sample_rate * 0.0025)));
	frame_s_ = static_cast<float>(hop_ / sample_rate);

	hp_.set_highpass(sample_rate, 80.0, 0.7071);
	vlp_.set_lowpass(sample_rate, 400.0, 0.7071);
	band_hp_.set_highpass(sample_rate, 4000.0, 0.7071);
	band_lp_.set_lowpass(sample_rate, std::min(8000.0, sample_rate * 0.45), 0.7071);
	reset();
}

void VoicingDetector::reset()
{
	hp_.reset();
	vlp_.reset();
	band_hp_.reset();
	band_lp_.reset();
	acc_ = Frame{};
	count_ = 0;
	last_sign_ = 0.0f;
	n_ = -1;
	frames_.fill(Frame{});
	classes_.fill(Sound::Silence);
	frame_count_ = 0;
	classified_ = -1;
	current_ = Sound::Silence;
	candidate_ = Sound::Silence;
	candidate_frames_ = 0;
	plosive_hold_ = 0;
	speech_db_ = -25.0f;
}

void VoicingDetector::push(float in, bool periodic)
{
	++n_;
	periodic_ = periodic;
	const float x = hp_.process(in);
	const float hi = band_lp_.process(band_hp_.process(x));
	acc_.e_full += x * x;
	const float vlo = vlp_.process(x);
	acc_.e_vlow += vlo * vlo;
	acc_.e_high += hi * hi;

	// Zero crossings with a small dead band, so the noise floor of silence does not count
	constexpr float kDead = 3e-5f;
	if (x > kDead || x < -kDead) {
		const float sign = x > 0.0f ? 1.0f : -1.0f;
		if (last_sign_ != 0.0f && sign != last_sign_)
			++acc_.crossings;
		last_sign_ = sign;
	}

	if (++count_ >= hop_)
		end_frame();
}

void VoicingDetector::end_frame()
{
	frames_[static_cast<size_t>(frame_count_ % kHistory)] = acc_;
	++frame_count_;
	acc_ = Frame{};
	count_ = 0;

	// The frame before the newest one is decided now: its window (kWindow frames) reaches one frame past it
	if (frame_count_ < kWindow)
		return;
	const Sound s = classify();
	classified_ = frame_count_ - 2;
	classes_[static_cast<size_t>(classified_ % kHistory)] = s;
}

Sound VoicingDetector::classify()
{
	const long long newest = frame_count_ - 1;
	const long long k = newest - 1;
	auto frame = [this](long long i) -> const Frame & {
		return frames_[static_cast<size_t>(std::max(0LL, i) % kHistory)];
	};

	// Window features: frames k-2 .. k+1. Zero-crossing rate weighted by energy, so the quiet frames
	// before an onset do not dilute it.
	float e_full = 0.0f, e_vlow = 0.0f, e_high = 0.0f, zc_weighted = 0.0f;
	for (long long i = newest - kWindow + 1; i <= newest; ++i) {
		const Frame &f = frame(i);
		e_full += f.e_full;
		e_vlow += f.e_vlow;
		e_high += f.e_high;
		zc_weighted += f.e_full * static_cast<float>(f.crossings);
	}
	const float e_db = db(e_full / static_cast<float>(kWindow * hop_));
	const float high_ratio = e_high / (e_full + 1e-12f);
	const float vlow_ratio = e_vlow / (e_full + 1e-12f);
	// Crossings per second / 2 = the frequency of a sine with the same rate
	const float zc_hz = zc_weighted / (e_full + 1e-12f) / (2.0f * frame_s_);

	// Speech level: rises fast with loud frames, falls slowly (2 dB/s) through pauses
	if (e_db > speech_db_)
		speech_db_ += 0.3f * (e_db - speech_db_);
	else
		speech_db_ -= 2.0f * frame_s_;
	speech_db_ = std::max(speech_db_, -50.0f);

	const float silence_db = std::max(-65.0f, speech_db_ - 38.0f);
	const bool noisy = zc_hz > 2000.0f || high_ratio > 0.2f;
	// Breath: quiet, no pitch, and above the vowel range of crossings (vowel tails stay under ~800 Hz)
	const bool breathy = !periodic_ && zc_hz > 1000.0f && e_db < speech_db_ - 18.0f;

	// Onset: this frame much louder than the 15 ms before it (skipping the two frames right before)
	float before = 0.0f;
	for (long long i = k - 8; i <= k - 3; ++i)
		before += frame(i).e_full;
	before /= 6.0f;
	const float now = frame(k).e_full + frame(k + 1).e_full;
	const bool onset = db(now * 0.5f) - db(before) > 15.0f && db(now / (2.0f * hop_)) > silence_db + 6.0f;

	Sound c;
	if (e_db < silence_db) {
		c = Sound::Silence;
		plosive_hold_ = 0;
	} else if (onset && noisy) { // a hard vowel attack is an onset too, but not a noisy one
		c = Sound::Plosive;
		plosive_hold_ = 5;
	} else if (plosive_hold_ > 0 && noisy) {
		c = Sound::Plosive;
		--plosive_hold_;
	} else if (noisy || breathy) {
		plosive_hold_ = 0;
		c = (high_ratio > 0.2f || e_db > speech_db_ - 18.0f) ? Sound::Fricative : Sound::Breath;
	} else {
		plosive_hold_ = 0;
		// Nasal murmur: nearly all of it under 400 Hz (few crossings), a bit under the vowels around it.
		// Quieter than that it is the fading end of a word, which looks the same.
		const float rel = e_db - speech_db_;
		const bool murmur = vlow_ratio > 0.7f && zc_hz < 450.0f;
		c = (murmur && rel < -5.0f && rel > -22.0f) ? Sound::Nasal : Sound::Vowel;
	}

	// Hysteresis: a new class has to hold for two frames (5 ms); a plosive is taken at once
	if (c == current_) {
		candidate_frames_ = 0;
	} else if (c == Sound::Plosive) {
		current_ = c;
		candidate_frames_ = 0;
	} else {
		if (c != candidate_) {
			candidate_ = c;
			candidate_frames_ = 0;
		}
		if (++candidate_frames_ >= 2) {
			current_ = c;
			candidate_frames_ = 0;
		}
	}
	return current_;
}

Sound VoicingDetector::at(int delay) const
{
	const long long s = n_ - delay;
	if (s < 0)
		return Sound::Silence;
	const long long f = s / hop_;
	if (f > classified_)
		return current_;
	if (f <= classified_ - kHistory)
		return Sound::Silence;
	return classes_[static_cast<size_t>(f % kHistory)];
}

} // namespace snp
