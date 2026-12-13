#include "level-meter.hpp"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace snp {

namespace {

constexpr float kFloorDb = -60.0f;

float to_db(float lin)
{
	return lin > 1e-6f ? 20.0f * std::log10(lin) : -120.0f;
}

// 0..1 on a dB scale from the floor to 0 dBFS
float norm(float lin)
{
	return std::clamp((to_db(lin) - kFloorDb) / -kFloorDb, 0.0f, 1.0f);
}

QString db_text(float db)
{
	return db <= -119.0f ? QStringLiteral("-inf") : QString::number(double(db), 'f', 1);
}

} // namespace

LevelMeter::LevelMeter(QWidget *parent) : QWidget(parent)
{
	setMinimumHeight(84);
	setAttribute(Qt::WA_OpaquePaintEvent, false);
}

void LevelMeter::push(const TelemetryRecord &r)
{
	in_[head_] = r.in_rms;
	out_[head_] = r.out_rms;
	head_ = (head_ + 1) % kBars;
	filled_ = std::min(filled_ + 1, kBars);

	// Peak readouts: instant rise, slow fall
	in_peak_db_ = std::max(to_db(r.in_peak), in_peak_db_ - 0.6f);
	out_peak_db_ = std::max(to_db(r.out_peak), out_peak_db_ - 0.6f);
	gr_db_ = r.gain_reduction_db;
	idle_ticks_ = 0;
}

void LevelMeter::tick()
{
	if (++idle_ticks_ > 3) {
		in_peak_db_ = std::max(-120.0f, in_peak_db_ - 1.5f);
		out_peak_db_ = std::max(-120.0f, out_peak_db_ - 1.5f);
	}
	update();
}

void LevelMeter::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);

	const QRectF area = QRectF(rect()).adjusted(2, 2, -2, -22);
	const double mid = area.center().y();
	const double half = area.height() / 2.0;
	const double step = area.width() / kBars;
	const double bar_w = std::max(2.0, step * 0.55);

	QLinearGradient mint(0, area.top(), 0, area.bottom());
	mint.setColorAt(0.0, QColor(0x5f, 0xf5, 0xc0));
	mint.setColorAt(0.5, QColor(0x2a, 0xd8, 0x98));
	mint.setColorAt(1.0, QColor(0x5f, 0xf5, 0xc0));

	// Oldest on the left, newest on the right
	for (int i = 0; i < filled_; ++i) {
		const int idx = (head_ - filled_ + i + kBars) % kBars;
		const double x = area.right() - (filled_ - i) * step + (step - bar_w) / 2.0;

		const double hi = std::max(1.5, norm(in_[idx]) * half);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(255, 255, 255, 28));
		p.drawRoundedRect(QRectF(x - 1, mid - hi, bar_w + 2, hi * 2), bar_w / 2 + 1, bar_w / 2 + 1);

		const double ho = std::max(1.5, norm(out_[idx]) * half);
		p.setBrush(mint);
		p.drawRoundedRect(QRectF(x, mid - ho, bar_w, ho * 2), bar_w / 2, bar_w / 2);
	}

	// Readouts
	QFont f = font();
	f.setPointSizeF(f.pointSizeF() * 0.9);
	p.setFont(f);
	const QRectF text(area.left(), area.bottom() + 4, area.width(), 18);
	p.setPen(QColor(0x8a, 0xa2, 0x9b));
	p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("IN  %1 dBFS").arg(db_text(in_peak_db_)));
	p.setPen(QColor(0x5f, 0xf5, 0xc0));
	p.drawText(text, Qt::AlignHCenter | Qt::AlignVCenter,
		   QStringLiteral("OUT  %1 dBFS").arg(db_text(out_peak_db_)));
	p.setPen(QColor(0x8a, 0xa2, 0x9b));
	p.drawText(text, Qt::AlignRight | Qt::AlignVCenter,
		   QStringLiteral("GR  %1 dB").arg(QString::number(double(gr_db_), 'f', 1)));
}

} // namespace snp
