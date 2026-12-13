#pragma once

#include "telemetry-buffer.hpp"

#include <QWidget>

#include <array>

namespace snp {

// Scrolling level history of the real input and output (one bar per OBS audio block), with the
// current peaks and gain reduction as numbers. Nothing here is decorative: no data, no bars.
class LevelMeter : public QWidget {
public:
	explicit LevelMeter(QWidget *parent = nullptr);

	void push(const TelemetryRecord &r);
	// Called every UI tick: lets the peak readouts fall back when the audio stops
	void tick();

	float gain_reduction_db() const { return gr_db_; }

	QSize sizeHint() const override { return {560, 96}; }

protected:
	void paintEvent(QPaintEvent *) override;

private:
	static constexpr int kBars = 96;
	std::array<float, kBars> in_{};  // RMS, linear
	std::array<float, kBars> out_{}; // RMS, linear
	int head_ = 0;
	int filled_ = 0;
	float in_peak_db_ = -120.0f;
	float out_peak_db_ = -120.0f;
	float gr_db_ = 0.0f;
	int idle_ticks_ = 0;
};

} // namespace snp
