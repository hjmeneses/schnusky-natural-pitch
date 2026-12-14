#include "psola-shifter.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace snp {

void PsolaShifter::prepare(double sample_rate, double f0_min_hz, double f0_max_hz)
{
	sample_rate_ = sample_rate;
	max_period_ = static_cast<float>(sample_rate / f0_min_hz);
	unvoiced_hop_ = std::max(32, static_cast<int>(std::lround(sample_rate * 0.005)));

	// Lookahead: one longest period (grain start before its center) + a quarter (peak search) + margin
	latency_ = static_cast<int>(std::ceil(1.25 * max_period_)) + 16;

	yin_.prepare(sample_rate, f0_min_hz, f0_max_hz);
	ratio_.prepare(sample_rate, 40.0);
	formant_.prepare(sample_rate, 40.0);
	mix_.prepare(sample_rate, 8.0);

	for (int i = 0; i <= kHannSize + 1; ++i)
		hann_[static_cast<size_t>(i)] = static_cast<float>(
			0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * std::min(i, kHannSize) / kHannSize));

	reset();
}

void PsolaShifter::reset()
{
	ring_.fill(0.0f);
	n_ = -1;
	yin_.reset();
	marks_.fill(Mark{});
	mark_count_ = 0;
	pred_ = 0;
	was_voiced_ = false;
	grains_.fill(Grain{});
	s_next_ = 0.0;
	last_half_ = static_cast<float>(unvoiced_hop_);
	mix_target_ = 0.0f;
	ratio_.reset(ratio_.target() > 0.0f ? ratio_.target() : 1.0f);
	formant_.reset(formant_.target() > 0.0f ? formant_.target() : 1.0f);
	mix_.reset(0.0f);
}

float PsolaShifter::hann(int i, int len) const
{
	// Periodic Hann: two of them overlapping by half sum to exactly 1
	const float u = static_cast<float>(i) * kHannSize / static_cast<float>(len);
	const int k = static_cast<int>(u);
	const float f = u - static_cast<float>(k);
	return hann_[static_cast<size_t>(k)] + f * (hann_[static_cast<size_t>(k + 1)] - hann_[static_cast<size_t>(k)]);
}

float PsolaShifter::read(double pos) const
{
	// 4-point Catmull-Rom between the two samples around pos
	const int mask = kRing - 1;
	const long long i = static_cast<long long>(std::floor(pos));
	const float f = static_cast<float>(pos - static_cast<double>(i));
	const float a = ring_[static_cast<size_t>((i - 1) & mask)], b = ring_[static_cast<size_t>(i & mask)];
	const float c = ring_[static_cast<size_t>((i + 1) & mask)], d = ring_[static_cast<size_t>((i + 2) & mask)];
	return b + 0.5f * f * (c - a + f * (2.0f * a - 5.0f * b + 4.0f * c - d + f * (3.0f * (b - c) + d - a)));
}

void PsolaShifter::push_mark(long long pos, float period, bool voiced)
{
	Mark &m = marks_[static_cast<size_t>(mark_count_ % kMaxMarks)];
	m.pos = pos;
	m.period = period;
	m.voiced = voiced;
	++mark_count_;
}

void PsolaShifter::make_marks()
{
	if (!yin_.voiced()) {
		was_voiced_ = false;
		if (n_ >= pred_) {
			push_mark(pred_, static_cast<float>(unvoiced_hop_), false);
			pred_ += unvoiced_hop_;
		}
		return;
	}

	const float period = yin_.period();
	const int q = std::max(1, static_cast<int>(period * 0.25f));

	// Voicing just started: YIN saw it in the recent past, so the unvoiced grid marks that no grain has
	// used yet are redone as voiced marks. Without this every vowel would start unshifted for ~L.
	if (!was_voiced_) {
		while (mark_count_ > 0) {
			const Mark &m = marks_[static_cast<size_t>((mark_count_ - 1) % kMaxMarks)];
			if (m.voiced || static_cast<double>(m.pos) <= s_next_ + max_period_)
				break;
			--mark_count_;
		}
		pred_ = mark_count_ > 0 ? marks_[static_cast<size_t>((mark_count_ - 1) % kMaxMarks)].pos : pred_;
		was_voiced_ = true;
		choose_polarity(period);
	}
	long long last = mark_count_ > 0 ? marks_[static_cast<size_t>((mark_count_ - 1) % kMaxMarks)].pos : -1000000;
	// Catch up: after the redo above several marks may be due at once. A new mark is never closer than
	for (int guard = 0; guard < kMaxMarks / 2; ++guard) {
		pred_ = std::max(pred_, last + static_cast<long long>(std::lround(period * 0.75f)));
		if (n_ < pred_ + q)
			return;
		last = place_voiced_mark(last, period, q);
	}
}

void PsolaShifter::choose_polarity(float period)
{
	// Larger excursion over the last two periods decides which peaks are the epochs
	const int mask = kRing - 1;
	float hi = 0.0f, lo = 0.0f;
	const int span = static_cast<int>(2.0f * period);
	for (int i = 0; i < span; ++i) {
		const float x = ring_[static_cast<size_t>((n_ - i) & mask)];
		hi = std::max(hi, x);
		lo = std::min(lo, x);
	}
	polarity_ = hi >= -lo ? 1.0f : -1.0f;
}

long long PsolaShifter::place_voiced_mark(long long last, float period, int q)
{
	// Peak of the stronger polarity around the prediction, gently weighted towards it so the marks do not
	// wander. A fixed polarity keeps the marks from alternating between the + and - peaks of a period.
	const long long lo = std::max(pred_ - q, last + static_cast<long long>(period * 0.5f));
	const long long hi = pred_ + q;
	long long best = pred_;
	float best_score = -1e30f;
	const int mask = kRing - 1;
	for (long long i = lo; i <= hi; ++i) {
		const float x = ring_[static_cast<size_t>(i & mask)] * polarity_;
		const float dist = std::fabs(static_cast<float>(i - pred_)) / static_cast<float>(q);
		const float score = x - 0.3f * std::fabs(x) * dist;
		if (score > best_score) {
			best_score = score;
			best = i;
		}
	}
	// The period of this mark: the real distance to the previous voiced mark when it is plausible. YIN's
	// estimate covers the last ~2 longest periods, so on a gliding voice it lags; the peaks do not.
	// Averaged over two periods: a mark that alternates early/late (two peaks competing inside one period)
	// cancels out instead of turning into a subharmonic.
	// The previous mark now has a neighbour on each side, so its period is re-centred on it (no lag);
	// the new mark keeps the backward estimate until its own next neighbour arrives.
	float local = period;
	if (mark_count_ > 1) {
		Mark &p1 = marks_[static_cast<size_t>((mark_count_ - 1) % kMaxMarks)];
		const Mark &p2 = marks_[static_cast<size_t>((mark_count_ - 2) % kMaxMarks)];
		const float dist = 0.5f * static_cast<float>(best - p2.pos);
		if (p1.voiced && p2.voiced && dist > 0.8f * period && dist < 1.25f * period) {
			local = dist;
			p1.period = dist;
		}
	}
	push_mark(best, local, true);
	pred_ = best + static_cast<long long>(std::lround(local));
	return best;
}

const PsolaShifter::Mark *PsolaShifter::nearest_mark(double s) const
{
	const Mark *best = nullptr;
	double best_dist = 0.0;
	const long long first = std::max(0LL, mark_count_ - kMaxMarks);
	for (long long k = mark_count_ - 1; k >= first; --k) {
		const Mark &m = marks_[static_cast<size_t>(k % kMaxMarks)];
		const double dist = std::fabs(static_cast<double>(m.pos) - s);
		if (!best || dist < best_dist) {
			best = &m;
			best_dist = dist;
		} else if (static_cast<double>(m.pos) < s) {
			break; // marks only get further away from here on
		}
	}
	return best;
}

void PsolaShifter::schedule(long long t)
{
	// A grain is decided when the output reaches its start (center - half period)
	for (int guard = 0; guard < kMaxGrains && static_cast<double>(t) >= s_next_ - last_half_; ++guard) {
		const double s_prev = s_next_;
		const Mark *m = nearest_mark(s_next_);
		if (!m) {
			s_next_ += unvoiced_hop_;
			continue;
		}
		// Far behind the analysis (after a long gap): resynchronize instead of reading stale input
		if (std::fabs(static_cast<double>(m->pos) - s_next_) > 4.0 * max_period_) {
			s_next_ = static_cast<double>(m->pos);
		}

		const float ratio = ratio_.value();
		const float formant = formant_.value();
		const bool reformant = m->voiced && std::fabs(formant - 1.0f) > 1e-3f;
		const bool shifting = std::fabs(ratio - 1.0f) > 1e-3f || reformant;

		const int half = std::max(1, static_cast<int>(std::lround(m->period)));
		const long long center = std::llround(s_next_);
		for (Grain &g : grains_) {
			if (!g.active) {
				g.out_start = center - half;
				g.in_center = m->pos;
				g.rate = reformant ? formant : 1.0f;
				g.len = 2 * half;
				g.active = true;
				break;
			}
		}
		last_half_ = static_cast<float>(half);
		mix_target_ = (m->voiced && shifting) ? 1.0f : 0.0f;

		if (m->voiced && shifting) {
			s_next_ += static_cast<double>(m->period) / ratio;
		} else {
			// Ratio 1: the synthesis grid is the analysis grid, an exact overlap-add of the input
			s_next_ = static_cast<double>(m->pos) + m->period;
		}
		// Always move forward
		s_next_ = std::max(s_next_, s_prev + 0.5 * m->period);
	}
}

float PsolaShifter::process(float in)
{
	++n_;
	const int mask = kRing - 1;
	ring_[static_cast<size_t>(n_ & mask)] = in;
	yin_.push(in, ring_.data(), mask, n_);
	make_marks();

	ratio_.next();
	formant_.next();
	const long long t = n_ - latency_;
	const float dry = ring_[static_cast<size_t>(t & mask)]; // zeros before the start

	schedule(t);

	float wet = 0.0f;
	for (Grain &g : grains_) {
		if (!g.active)
			continue;
		const long long i = t - g.out_start;
		if (i < 0)
			continue;
		if (i >= g.len) {
			g.active = false;
			continue;
		}
		const long long off = i - g.len / 2;
		if (g.rate == 1.0f) {
			const long long src = g.in_center + off;
			if (src <= n_ && src > n_ - kRing)
				wet += hann(static_cast<int>(i), g.len) * ring_[static_cast<size_t>(src & mask)];
		} else {
			// Compressed read: the source span is rate x the grain, centred on the mark
			const double src = static_cast<double>(g.in_center) + static_cast<double>(off) * g.rate;
			if (src + 2.0 <= static_cast<double>(n_) && src - 1.0 > static_cast<double>(n_ - kRing))
				wet += hann(static_cast<int>(i), g.len) * read(src);
		}
		if (i == g.len - 1)
			g.active = false;
	}

	mix_.set_target(allowed_ ? mix_target_ : 0.0f);
	const float k = mix_.next();
	return dry + k * (wet - dry);
}

} // namespace snp
