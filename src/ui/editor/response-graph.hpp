#pragma once

#include "../../audio/voice-engine.hpp"

#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

namespace snp {

// Milestone 1: the EQ curve (subsonic HPF + body shelf + presence bell) the engine settles to.
// Milestone 4 will draw the LPC envelope with F1-F3 here instead.
class ResponseGraph : public QWidget {
public:
	explicit ResponseGraph(QWidget *parent = nullptr);

	void set_params(const VoiceParams &p, double sample_rate);
	void set_labels(const QString &body, const QString &presence)
	{
		body_label_ = body;
		presence_label_ = presence;
	}

	// The Body and Presence points can be dragged sideways: band 0 = body shelf, 1 = presence bell.
	// final is true on release (the place to rebuild OBS's properties panel).
	std::function<void(int band, double hz, bool final)> on_band_moved;

	QSize sizeHint() const override { return {360, 170}; }

protected:
	void paintEvent(QPaintEvent *) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;

private:
	double x_of(double hz, double left, double width) const;
	double hz_of(double x) const;
	QRectF plot_rect() const;
	int band_at(QPointF pos) const;
	void drag_to(double x, bool final);

	int drag_band_ = -1;

	VoiceParams params_;
	double sample_rate_ = 48000.0;
	std::vector<double> curve_db_;
	QString body_label_, presence_label_;
};

} // namespace snp
