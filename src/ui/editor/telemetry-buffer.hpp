#pragma once

// Audio -> UI telemetry. Single producer (filter_audio), single consumer (the editor's QTimer).
// Lock-free and allocation-free on the audio side: the audio thread never waits for the UI. If the UI
// falls behind, new records are dropped instead of blocking.
// No Qt or OBS here, so the DSP tests can exercise it.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace snp {

struct TelemetryRecord {
	float in_peak = 0.0f;  // linear
	float in_rms = 0.0f;   // linear
	float out_peak = 0.0f; // linear
	float out_rms = 0.0f;  // linear
	float gain_reduction_db = 0.0f;
	float f0_hz = 0.0f; // detected F0 at the end of the block, 0 = unvoiced
	int sound = -1;     // snp::Sound at the end of the block, -1 = unknown
};

// The newest input and output samples, for the editor's formant graph. The audio thread writes one slot
// per sample (relaxed atomics: plain stores on common CPUs, no waiting); the UI copies the latest window
// at its own pace. A copy racing a write may mix a few samples of two blocks; for a display that is fine.
class SampleTap {
public:
	static constexpr uint32_t kSize = 8192; // power of two, ~170 ms at 48 kHz

	// Producer (audio thread)
	void push(float in, float out)
	{
		const uint32_t w = write_.load(std::memory_order_relaxed);
		in_[w & (kSize - 1)].store(in, std::memory_order_relaxed);
		out_[w & (kSize - 1)].store(out, std::memory_order_relaxed);
		write_.store(w + 1, std::memory_order_release);
	}

	// Consumer (UI thread): the newest n samples, oldest first. Returns how many were copied (fewer
	// than n until enough audio has passed).
	uint32_t copy_latest(float *in, float *out, uint32_t n) const
	{
		const uint32_t w = write_.load(std::memory_order_acquire);
		n = std::min({n, kSize, w});
		for (uint32_t i = 0; i < n; ++i) {
			const uint32_t s = (w - n + i) & (kSize - 1);
			in[i] = in_[s].load(std::memory_order_relaxed);
			out[i] = out_[s].load(std::memory_order_relaxed);
		}
		return n;
	}

	// Total samples written so far (wraps): lets the UI skip analysis when nothing new arrived
	uint32_t written() const { return write_.load(std::memory_order_acquire); }

private:
	std::array<std::atomic<float>, kSize> in_{}, out_{};
	std::atomic<uint32_t> write_{0};
};

class TelemetryBuffer {
public:
	SampleTap tap; // only fed while listening()

	static constexpr uint32_t kCapacity = 128; // power of two; ~2.7 s of 1024-frame blocks at 48 kHz

	// The audio thread computes levels only while an editor is listening
	void set_listening(bool on) { listening_.store(on, std::memory_order_relaxed); }
	bool listening() const { return listening_.load(std::memory_order_relaxed); }

	// Producer (audio thread). Returns false when full (record dropped).
	bool push(const TelemetryRecord &r)
	{
		const uint32_t head = head_.load(std::memory_order_relaxed);
		const uint32_t tail = tail_.load(std::memory_order_acquire);
		if (head - tail >= kCapacity)
			return false;
		slots_[head & (kCapacity - 1)] = r;
		head_.store(head + 1, std::memory_order_release);
		return true;
	}

	// Consumer (UI thread)
	bool pop(TelemetryRecord &out)
	{
		const uint32_t tail = tail_.load(std::memory_order_relaxed);
		const uint32_t head = head_.load(std::memory_order_acquire);
		if (tail == head)
			return false;
		out = slots_[tail & (kCapacity - 1)];
		tail_.store(tail + 1, std::memory_order_release);
		return true;
	}

private:
	std::array<TelemetryRecord, kCapacity> slots_{};
	std::atomic<uint32_t> head_{0};
	std::atomic<uint32_t> tail_{0};
	std::atomic<bool> listening_{false};
};

// Accumulates one OBS block on the audio thread, then pushes a single record
class TelemetryAccumulator {
public:
	void add(float in, float out)
	{
		const float ai = in < 0 ? -in : in, ao = out < 0 ? -out : out;
		if (ai > in_peak_)
			in_peak_ = ai;
		if (ao > out_peak_)
			out_peak_ = ao;
		in_sq_ += double(in) * in;
		out_sq_ += double(out) * out;
		++n_;
	}

	void flush(TelemetryBuffer &buf, float gain_reduction_db, float f0_hz = 0.0f, int sound = -1)
	{
		if (n_ == 0)
			return;
		TelemetryRecord r;
		r.in_peak = in_peak_;
		r.out_peak = out_peak_;
		r.in_rms = float(std::sqrt(in_sq_ / n_));
		r.out_rms = float(std::sqrt(out_sq_ / n_));
		r.gain_reduction_db = gain_reduction_db;
		r.f0_hz = f0_hz;
		r.sound = sound;
		buf.push(r);
		*this = TelemetryAccumulator();
	}

private:
	float in_peak_ = 0.0f, out_peak_ = 0.0f;
	double in_sq_ = 0.0, out_sq_ = 0.0;
	uint32_t n_ = 0;
};

} // namespace snp
