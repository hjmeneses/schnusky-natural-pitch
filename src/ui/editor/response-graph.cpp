#include "response-graph.hpp"

#include <QLinearGradient>
#include <QMouseEvent>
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
// Same ranges and steps as the OBS properties
constexpr double kBandMin[2] = {60.0, 1500.0}, kBandMax[2] = {400.0, 8000.0}, kBandStep[2] = {5.0, 50.0};

} // namespace

ResponseGraph::ResponseGraph(QWidget *parent) : QWidget(parent)
{
	setMinimumSize(280, 140);
	setMouseTracking(true);
}

QRectF ResponseGraph::plot_rect() const
{
	return QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5).adjusted(30, 14, -10, -22);
}

double ResponseGraph::hz_of(double x) const
{
	const QRectF plot = plot_rect();
	const double top = std::min(kMaxHz, sample_rate_ * 0.5);
	return kMinHz * std::pow(top / kMinHz, std::clamp((x - plot.left()) / plot.width(), 0.0, 1.0));
}

// The band whose point is under the cursor (generous: anywhere in a column around it), or -1
void ResponseGraph::set_view(View v)
{
	view_ = v;
	drag_band_ = -1;
	setCursor(Qt::ArrowCursor);
	update();
}

void ResponseGraph::set_formants(const FormantFrame &in, const FormantFrame &out, bool stale)
{
	in_ = in;
	out_ = out;
	stale_ = stale;
	if (view_ == View::Formants)
		update();
}

int ResponseGraph::band_at(QPointF pos) const
{
	if (view_ != View::Eq || params_.bypass_eq || !plot_rect().adjusted(-8, -8, 8, 8).contains(pos))
		return -1;
	const QRectF plot = plot_rect();
	const double xs[2] = {x_of(params_.shelf_hz, plot.left(), plot.width()),
			      x_of(params_.presence_hz, plot.left(), plot.width())};
	int best = -1;
	double dist = 14.0;
	for (int b = 0; b < 2; ++b) {
		if (std::fabs(pos.x() - xs[b]) < dist) {
			dist = std::fabs(pos.x() - xs[b]);
			best = b;
		}
	}
	return best;
}

void ResponseGraph::drag_to(double x, bool final)
{
	const int b = drag_band_;
	double hz = std::round(hz_of(x) / kBandStep[b]) * kBandStep[b];
	hz = std::clamp(hz, kBandMin[b], kBandMax[b]);
	if (on_band_moved)
		on_band_moved(b, hz, final);
}

void ResponseGraph::mousePressEvent(QMouseEvent *e)
{
	drag_band_ = e->button() == Qt::LeftButton ? band_at(e->position()) : -1;
	if (drag_band_ >= 0)
		drag_to(e->position().x(), false);
}

void ResponseGraph::mouseMoveEvent(QMouseEvent *e)
{
	if (drag_band_ >= 0) {
		drag_to(e->position().x(), false);
		return;
	}
	setCursor(band_at(e->position()) >= 0 ? Qt::SizeHorCursor : Qt::ArrowCursor);
}

void ResponseGraph::mouseReleaseEvent(QMouseEvent *e)
{
	if (drag_band_ >= 0 && e->button() == Qt::LeftButton) {
		drag_to(e->position().x(), true);
		drag_band_ = -1;
	}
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
	if (view_ == View::Formants) {
		paint_formants(p, frame);
		return;
	}

	const QRectF plot = plot_rect();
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
		// The frequency next to the name, since the point can be dragged
		const QString f = hz >= 1000.0
					  ? QStringLiteral("%1 kHz").arg(hz / 1000.0, 0, 'f', hz >= 10000.0 ? 0 : 1)
					  : QStringLiteral("%1 Hz").arg(hz, 0, 'f', 0);
		p.drawText(QRectF(pt.x() - 70, pt.y() - 22, 140, 16), Qt::AlignCenter,
			   QStringLiteral("%1 · %2").arg(text, f));
	};
	marker(params_.shelf_hz, body_label_);
	marker(params_.presence_hz, presence_label_);
}

// Linear 0-5 kHz (formants are evenly spread there), 0 to -50 dB from the strongest point
void ResponseGraph::paint_formants(QPainter &p, const QRectF &frame)
{
	constexpr double kFloorDb = -50.0;
	const QRectF plot = plot_rect();
	auto x_of_hz = [&](double hz) {
		return plot.left() + plot.width() * hz / FormantFrame::kMaxHz;
	};
	auto y_of_db = [&](double db) {
		return plot.top() + plot.height() * std::clamp(db, kFloorDb, 0.0) / kFloorDb;
	};

	QFont small = font();
	small.setPointSizeF(small.pointSizeF() * 0.82);
	p.setFont(small);
	const QColor grid(0x1c, 0x27, 0x2b), label(0x6d, 0x84, 0x7d);
	for (int k = 0; k <= 5; ++k) {
		const double x = x_of_hz(k * 1000.0);
		p.setPen(grid);
		p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
		if (k % 2 == 1 || k == 0) {
			p.setPen(label);
			// The last label ends at the plot edge instead of spilling over it
			const QRectF box = k == 5 ? QRectF(plot.right() - 60, plot.bottom() + 4, 60, 14)
						  : QRectF(x - 30, plot.bottom() + 4, 60, 14);
			p.drawText(box, k == 5 ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignCenter,
				   k == 0 ? QStringLiteral("0") : QStringLiteral("%1 kHz").arg(k));
		}
	}
	for (double db : {0.0, -20.0, -40.0}) {
		const double y = y_of_db(db);
		p.setPen(grid);
		p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
		p.setPen(label);
		p.drawText(QRectF(frame.left() + 2, y - 7, 26, 14), Qt::AlignRight | Qt::AlignVCenter,
			   QString::number(db));
	}

	if (!out_.valid) {
		p.setPen(label);
		p.drawText(plot, Qt::AlignCenter, empty_text_);
		return;
	}

	auto path_of = [&](const FormantFrame &f) {
		QPainterPath path;
		for (int i = 0; i < FormantFrame::kBins; ++i) {
			const QPointF pt(x_of_hz(i * FormantFrame::kMaxHz / (FormantFrame::kBins - 1)),
					 y_of_db(f.envelope_db[size_t(i)]));
			if (i == 0)
				path.moveTo(pt);
			else
				path.lineTo(pt);
		}
		return path;
	};
	const int alpha = stale_ ? 110 : 255;

	// Input: thin and grey, for comparison
	if (in_.valid) {
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(0x8a, 0xa2, 0x9b, alpha * 2 / 3), 1.2, Qt::DashLine));
		p.drawPath(path_of(in_));
	}

	// Output: filled, like the EQ curve
	const QPainterPath line = path_of(out_);
	QPainterPath fill = line;
	fill.lineTo(plot.right(), plot.bottom());
	fill.lineTo(plot.left(), plot.bottom());
	fill.closeSubpath();
	QLinearGradient g(0, plot.top(), 0, plot.bottom());
	g.setColorAt(0.0, QColor(0x34, 0xe0, 0xa1, alpha * 140 / 255));
	g.setColorAt(1.0, QColor(0x34, 0xe0, 0xa1, 10));
	p.setPen(Qt::NoPen);
	p.setBrush(g);
	p.save();
	p.setClipRect(plot);
	p.drawPath(fill);
	p.restore();
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(0x5f, 0xf5, 0xc0, alpha), 2.0));
	p.drawPath(line);

	// F1-F3 of the output: a dot on the curve and the value above it. Close formants (F2 and F3 of an
	// /i/) would print over each other: a label that would touch the previous one moves up a line.
	QRectF prev_label;
	for (int k = 0; k < 3; ++k) {
		const double hz = out_.formant_hz[size_t(k)];
		if (hz <= 0.0 || hz >= FormantFrame::kMaxHz)
			continue;
		const int bin = std::clamp(int(std::lround(hz / FormantFrame::kMaxHz * (FormantFrame::kBins - 1))), 0,
					   FormantFrame::kBins - 1);
		const QPointF pt(x_of_hz(hz), y_of_db(out_.envelope_db[size_t(bin)]));
		p.setPen(QPen(QColor(0xd8, 0xff, 0xf1, alpha / 3), 1.0, Qt::DotLine));
		p.drawLine(QPointF(pt.x(), pt.y()), QPointF(pt.x(), plot.bottom()));
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xd8, 0xff, 0xf1, alpha));
		p.drawEllipse(pt, 3.5, 3.5);
		p.setPen(QColor(0xe6, 0xf1, 0xee, alpha));
		const QString text = QStringLiteral("F%1 · %2").arg(k + 1).arg(hz, 0, 'f', 0);
		const double w = p.fontMetrics().horizontalAdvance(text) + 6.0;
		QRectF box(std::clamp(pt.x() - w / 2, plot.left(), plot.right() - w), pt.y() - 22, w, 16);
		while (!prev_label.isNull() && box.intersects(prev_label))
			box.moveTop(box.top() - 15);
		box.moveTop(std::max(box.top(), frame.top() + 1));
		p.drawText(box, Qt::AlignCenter, text);
		prev_label = box;
	}
}

} // namespace snp
