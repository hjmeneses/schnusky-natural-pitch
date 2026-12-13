#include "response-graph.hpp"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace snp {

namespace {

constexpr double kMinHz = 20.0;
constexpr double kMaxHz = 20000.0;
constexpr double kRangeDb = 12.0; // +-12 dB
constexpr int kPoints = 240;

} // namespace

ResponseGraph::ResponseGraph(QWidget *parent) : QWidget(parent)
{
	setMinimumSize(280, 140);
}

void ResponseGraph::set_params(const VoiceParams &p, double sample_rate)
{
	params_ = p;
	sample_rate_ = sample_rate;
	curve_db_.resize(kPoints);
	const double top = std::min(kMaxHz, sample_rate * 0.5);
	for (int i = 0; i < kPoints; ++i) {
		const double hz = kMinHz * std::pow(top / kMinHz, double(i) / (kPoints - 1));
		curve_db_[i] = VoiceEngine::eq_response_db(p, sample_rate, hz);
	}
	update();
}

double ResponseGraph::x_of(double hz, double left, double width) const
{
	const double top = std::min(kMaxHz, sample_rate_ * 0.5);
	return left + width * std::log(hz / kMinHz) / std::log(top / kMinHz);
}

void ResponseGraph::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);

	const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QColor(0x1f, 0x2a, 0x2f));
	p.setBrush(QColor(0x0b, 0x11, 0x13));
	p.drawRoundedRect(frame, 8, 8);

	const QRectF plot = frame.adjusted(30, 14, -10, -22);
	auto y_of = [&](double db) {
		return plot.center().y() - std::clamp(db, -kRangeDb, kRangeDb) / kRangeDb * plot.height() / 2.0;
	};

	// Grid
	QFont small = font();
	small.setPointSizeF(small.pointSizeF() * 0.82);
	p.setFont(small);
	const QColor grid(0x1c, 0x27, 0x2b), label(0x6d, 0x84, 0x7d);
	for (double hz : {50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0}) {
		const double x = x_of(hz, plot.left(), plot.width());
		p.setPen(grid);
		p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
		if (hz == 100.0 || hz == 1000.0 || hz == 10000.0) {
			p.setPen(label);
			const QString t = hz >= 1000 ? QStringLiteral("%1 kHz").arg(hz / 1000)
						     : QStringLiteral("100 Hz");
			p.drawText(QRectF(x - 30, plot.bottom() + 4, 60, 14), Qt::AlignCenter, t);
		}
	}
	for (double db : {-6.0, 0.0, 6.0}) {
		const double y = y_of(db);
		p.setPen(db == 0.0 ? QColor(0x2a, 0x38, 0x3d) : grid);
		p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
		p.setPen(label);
		p.drawText(QRectF(frame.left() + 2, y - 7, 26, 14), Qt::AlignRight | Qt::AlignVCenter,
			   db > 0 ? QStringLiteral("+%1").arg(db) : QString::number(db));
	}

	if (curve_db_.empty())
		return;

	// Curve, filled down to 0 dB
	QPainterPath line;
	for (int i = 0; i < kPoints; ++i) {
		const double x = plot.left() + plot.width() * i / (kPoints - 1);
		const QPointF pt(x, y_of(curve_db_[i]));
		if (i == 0)
			line.moveTo(pt);
		else
			line.lineTo(pt);
	}
	QPainterPath fill = line;
	fill.lineTo(plot.right(), y_of(0));
	fill.lineTo(plot.left(), y_of(0));
	fill.closeSubpath();

	QLinearGradient g(0, plot.top(), 0, plot.bottom());
	g.setColorAt(0.0, QColor(0x34, 0xe0, 0xa1, 150));
	g.setColorAt(1.0, QColor(0x34, 0xe0, 0xa1, 20));
	p.setPen(Qt::NoPen);
	p.setBrush(g);
	p.save();
	p.setClipRect(plot);
	p.drawPath(fill);
	p.restore();

	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(0x5f, 0xf5, 0xc0), 2.0));
	p.drawPath(line);

	// Markers on the two bands the user moves
	auto marker = [&](double hz, const QString &text) {
		if (params_.bypass_eq)
			return;
		const double x = x_of(hz, plot.left(), plot.width());
		const double db = VoiceEngine::eq_response_db(params_, sample_rate_, hz);
		const QPointF pt(x, y_of(db));
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xd8, 0xff, 0xf1));
		p.drawEllipse(pt, 3.5, 3.5);
		p.setPen(QColor(0xe6, 0xf1, 0xee));
		p.drawText(QRectF(pt.x() - 50, pt.y() - 22, 100, 16), Qt::AlignCenter, text);
	};
	marker(params_.shelf_hz, body_label_);
	marker(params_.presence_hz, presence_label_);
}

} // namespace snp
