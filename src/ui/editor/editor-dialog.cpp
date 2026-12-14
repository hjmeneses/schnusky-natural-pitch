// Schnusky Natural Pitch: visual editor
// Copyright (c) 2026 hjmeneses. MIT License, see LICENSE.

#include "editor-dialog.hpp"

#include "../../audio/presets.hpp"
#include "../../filter-settings.hpp"
#include "editor.hpp"
#include "level-meter.hpp"
#include "response-graph.hpp"

#include <media-io/audio-io.h>
#include <obs-frontend-api.h>

#include <QApplication>
#include <QButtonGroup>
#include <QFile>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <tuple>
#include <utility>
#include <unordered_map>

namespace snp {

namespace {

QString tr_(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

const QColor kMint(0x34, 0xe0, 0xa1);
const QColor kIcon(0xc9, 0xd8, 0xd4);

// --- Small painted glyphs (no icon fonts: they differ per platform) -----------------------------

enum class Glyph { Logo, Depth, Resonance, Naturalness, Warmth, Presence, Gear };

class GlyphWidget : public QWidget {
public:
	GlyphWidget(Glyph g, int size, QWidget *parent = nullptr) : QWidget(parent), glyph_(g)
	{
		setFixedSize(size, size);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const double w = width(), h = height();
		if (glyph_ != Glyph::Logo) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x1a, 0x23, 0x27));
			p.drawRoundedRect(QRectF(0, 0, w, h), 8, 8);
		}
		QPen pen(glyph_ == Glyph::Logo ? kMint : kIcon, glyph_ == Glyph::Logo ? w * 0.075 : 1.8, Qt::SolidLine,
			 Qt::RoundCap, Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		const double cx = w / 2, cy = h / 2, u = w / 36.0;

		switch (glyph_) {
		case Glyph::Logo: {
			const double hs[] = {0.25, 0.5, 0.85, 0.55, 0.3};
			for (int i = 0; i < 5; ++i) {
				const double x = w * (0.18 + 0.16 * i), hh = h * hs[i] / 2;
				p.drawLine(QPointF(x, cy - hh), QPointF(x, cy + hh));
			}
			break;
		}
		case Glyph::Depth:
			p.drawLine(QPointF(cx, cy - 9 * u), QPointF(cx, cy + 5 * u));
			p.drawLine(QPointF(cx - 5 * u, cy), QPointF(cx, cy + 5 * u));
			p.drawLine(QPointF(cx + 5 * u, cy), QPointF(cx, cy + 5 * u));
			p.drawLine(QPointF(cx - 8 * u, cy + 9 * u), QPointF(cx + 8 * u, cy + 9 * u));
			break;
		case Glyph::Resonance: // a longer tube: nested arcs opening downwards
			for (int i = 0; i < 3; ++i) {
				const double r = (4 + 3 * i) * u;
				p.drawArc(QRectF(cx - r, cy - r - 2 * u, 2 * r, 2 * r), 200 * 16, 140 * 16);
			}
			p.drawLine(QPointF(cx, cy - 2 * u), QPointF(cx, cy + 9 * u));
			break;
		case Glyph::Naturalness: {
			QPainterPath s;
			s.moveTo(cx, cy - 10 * u);
			s.lineTo(cx + 8 * u, cy - 7 * u);
			s.cubicTo(cx + 8 * u, cy + 3 * u, cx + 4 * u, cy + 8 * u, cx, cy + 10 * u);
			s.cubicTo(cx - 4 * u, cy + 8 * u, cx - 8 * u, cy + 3 * u, cx - 8 * u, cy - 7 * u);
			s.closeSubpath();
			p.drawPath(s);
			break;
		}
		case Glyph::Warmth:
			for (int i = -1; i <= 1; ++i) {
				QPainterPath s;
				const double x = cx + i * 6 * u;
				s.moveTo(x, cy - 9 * u);
				s.cubicTo(x - 4 * u, cy - 4 * u, x + 4 * u, cy + 1 * u, x, cy + 4 * u);
				s.cubicTo(x - 3 * u, cy + 6 * u, x + 2 * u, cy + 8 * u, x, cy + 9 * u);
				p.drawPath(s);
			}
			break;
		case Glyph::Presence:
			for (int i = 0; i < 4; ++i) {
				const double x = cx - 7.5 * u + i * 5 * u;
				p.drawLine(QPointF(x, cy + 8 * u), QPointF(x, cy + 8 * u - (4 + 4 * i) * u));
			}
			break;
		case Glyph::Gear:
			p.drawEllipse(QPointF(cx, cy), 4 * u, 4 * u);
			for (int i = 0; i < 8; ++i) {
				const double a = i * std::numbers::pi / 4.0;
				p.drawLine(QPointF(cx + std::cos(a) * 7 * u, cy + std::sin(a) * 7 * u),
					   QPointF(cx + std::cos(a) * 10 * u, cy + std::sin(a) * 10 * u));
			}
			break;
		}
	}

private:
	Glyph glyph_;
};

// --- Registry: one editor per filter instance ---------------------------------------------------

std::unordered_map<const void *, QPointer<EditorDialog>> &registry()
{
	static std::unordered_map<const void *, QPointer<EditorDialog>> map;
	return map;
}

QString parent_name(obs_source_t *filter)
{
	obs_source_t *parent = obs_filter_get_parent(filter);
	return QString::fromUtf8(obs_source_get_name(parent ? parent : filter));
}

} // namespace

// =================================================================================================

EditorDialog::EditorDialog(obs_source_t *filter, std::shared_ptr<TelemetryBuffer> telemetry, QWidget *parent)
	: QDialog(parent, Qt::Window | Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint),
	  weak_(obs_source_get_weak_source(filter)),
	  telemetry_(std::move(telemetry))
{
	setObjectName("snpEditor");
	setAttribute(Qt::WA_DeleteOnClose);
	setWindowTitle(QStringLiteral("%1 — %2").arg(tr_("NaturalPitch"), parent_name(filter)));
	sample_rate_ = double(audio_output_get_sample_rate(obs_get_audio()));

	QFile qss(QStringLiteral(":/snp/style.qss"));
	if (qss.open(QIODevice::ReadOnly))
		setStyleSheet(QString::fromUtf8(qss.readAll()));

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(14, 14, 14, 14);
	outer->setSpacing(12);

	auto *card = new QWidget(this);
	card->setObjectName("card");
	auto *col = new QVBoxLayout(card);
	col->setContentsMargins(22, 18, 22, 18);
	col->setSpacing(14);
	col->addWidget(build_header());
	meter_ = new LevelMeter(card);
	col->addWidget(meter_);
	col->addWidget(build_presets());
	col->addWidget(build_macros());
	col->addWidget(build_advanced());
	outer->addWidget(card);
	outer->addWidget(build_footer());

	// Latency depends only on the sample rate and the pitch engine: the same engine, prepared once
	VoiceEngine probe;
	probe.prepare(sample_rate_);
	for (int m = 0; m <= kCreativeWindows; ++m)
		latency_ms_[m] = probe.latency_ms(m);

	sync_from_settings();

	timer_ = new QTimer(this);
	timer_->setInterval(33); // ~30 fps
	connect(timer_, &QTimer::timeout, this, [this] { on_tick(); });

	resize(640, sizeHint().height());
}

EditorDialog::~EditorDialog()
{
	if (telemetry_)
		telemetry_->set_listening(false);
	obs_weak_source_release(weak_);
}

void EditorDialog::fit_height()
{
	// The size hint is only right once the style sheet is applied (first show). After the advanced body is
	// shown or hidden, the card's own hint changes but the outer layout keeps the cached one until the card
	// asks for a new geometry.
	if (auto *card = findChild<QWidget *>(QStringLiteral("card"), Qt::FindDirectChildrenOnly)) {
		card->layout()->invalidate();
		card->updateGeometry();
	}
	layout()->invalidate();
	layout()->activate();
	resize(width(), sizeHint().height());
}

void EditorDialog::showEvent(QShowEvent *e)
{
	QDialog::showEvent(e);
	if (!fitted_) {
		fitted_ = true;
		QTimer::singleShot(0, this, [this] { fit_height(); });
	}
	telemetry_->set_listening(true);
	timer_->start();
}

void EditorDialog::hideEvent(QHideEvent *e)
{
	// Minimized or closed: stop the audio thread's metering
	telemetry_->set_listening(false);
	timer_->stop();
	QDialog::hideEvent(e);
}

QWidget *EditorDialog::build_header()
{
	auto *w = new QWidget(this);
	auto *row = new QHBoxLayout(w);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(14);
	row->addWidget(new GlyphWidget(Glyph::Logo, 52, w));

	auto *titles = new QVBoxLayout();
	titles->setSpacing(0);
	auto *title = new QLabel(QStringLiteral("NATURAL PITCH"), w);
	title->setObjectName("title");
	auto *sub = new QLabel(QStringLiteral("SCHNUSKY · Voice Engine"), w);
	sub->setObjectName("subtitle");
	titles->addWidget(title);
	titles->addWidget(sub);
	row->addLayout(titles, 1);

	power_ = new QPushButton(QStringLiteral("ON"), w);
	power_->setObjectName("power");
	power_->setCheckable(true);
	power_->setCursor(Qt::PointingHandCursor);
	power_->setToolTip(tr_("Editor.Power.Tip"));
	connect(power_, &QPushButton::toggled, this, [this](bool on) {
		power_->setText(on ? QStringLiteral("ON") : QStringLiteral("OFF"));
		if (obs_source_t *src = obs_weak_source_get_source(weak_)) {
			if (obs_source_enabled(src) != on)
				obs_source_set_enabled(src, on);
			obs_source_release(src);
		}
	});
	row->addWidget(power_, 0, Qt::AlignTop);
	return w;
}

QWidget *EditorDialog::build_presets()
{
	auto *w = new QWidget(this);
	auto *row = new QHBoxLayout(w);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(10);
	presets_ = new QButtonGroup(w);
	presets_->setExclusive(true);
	const struct {
		const char *id, *label;
	} items[] = {
		{"natural", "Preset.Natural"},
		{"broadcaster", "Preset.Broadcaster"},
		{"cinematic", "Preset.Cinematic"},
		{"dark", "Preset.Dark"},
	};
	for (const auto &it : items) {
		auto *b = new QPushButton(tr_(it.label), w);
		b->setObjectName("preset");
		b->setCheckable(true);
		b->setCursor(Qt::PointingHandCursor);
		b->setProperty("presetId", QString::fromLatin1(it.id));
		presets_->addButton(b);
		row->addWidget(b, 1);
		const QByteArray id(it.id);
		connect(b, &QPushButton::clicked, this, [this, id] {
			write(
				[&](obs_data_t *s) {
					obs_data_set_string(s, key::preset, id.constData());
					apply_preset(s, id.constData());
				},
				true);
		});
	}
	return w;
}

QWidget *EditorDialog::build_macros()
{
	auto *w = new QWidget(this);
	auto *grid = new QGridLayout(w);
	grid->setContentsMargins(0, 0, 0, 0);
	grid->setHorizontalSpacing(14);
	grid->setVerticalSpacing(10);

	const struct {
		const char *key, *label, *sub;
		Glyph glyph;
	} items[] = {
		{key::depth, "Depth", "Editor.Depth.Sub", Glyph::Depth},
		{key::resonance, "Resonance", "Editor.Resonance.Sub", Glyph::Resonance},
		{key::naturalness, "Naturalness", "Editor.Naturalness.Sub", Glyph::Naturalness},
		{key::warmth, "Warmth", "Editor.Warmth.Sub", Glyph::Warmth},
		{key::presence, "Presence", "Editor.Presence.Sub", Glyph::Presence},
	};
	static_assert(std::size(items) == std::size(kMacroKeys), "one editor row per macro slider");
	int r = 0;
	for (const auto &it : items) {
		grid->addWidget(new GlyphWidget(it.glyph, 36, w), r, 0);
		auto *names = new QVBoxLayout();
		names->setSpacing(0);
		auto *name = new QLabel(tr_(it.label), w);
		name->setObjectName("macroName");
		auto *sub = new QLabel(tr_(it.sub), w);
		sub->setObjectName("macroSub");
		names->addWidget(name);
		names->addWidget(sub);
		grid->addLayout(names, r, 1);

		auto *slider = new QSlider(Qt::Horizontal, w);
		slider->setRange(0, 100);
		slider->setMinimumWidth(220);
		auto *spin = new QSpinBox(w);
		spin->setRange(0, 100);
		spin->setSuffix(QStringLiteral(" %"));
		spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
		spin->setAlignment(Qt::AlignCenter);
		spin->setFixedWidth(72);
		grid->addWidget(slider, r, 2);
		grid->addWidget(spin, r, 3);
		rows_[r] = {it.key, slider, spin};

		const char *k = it.key;
		// While dragging: live audio, no rebuild of OBS's properties panel; on release: rebuild once
		connect(slider, &QSlider::sliderPressed, this, [this] { dragging_ = true; });
		connect(slider, &QSlider::sliderReleased, this, [this, slider, k] {
			dragging_ = false;
			const int v = slider->value();
			write([&](obs_data_t *s) { obs_data_set_int(s, k, v); }, true);
		});
		connect(slider, &QSlider::valueChanged, this, [this, spin, k](int v) {
			QSignalBlocker b(spin);
			spin->setValue(v);
			write([&](obs_data_t *s) { obs_data_set_int(s, k, v); }, !dragging_);
		});
		connect(spin, &QSpinBox::valueChanged, this, [this, slider](int v) {
			// The slider's own valueChanged does the write
			slider->setValue(v);
		});
		++r;
	}
	grid->setColumnStretch(2, 1);
	return w;
}

QWidget *EditorDialog::build_advanced()
{
	auto *box = new QWidget(this);
	box->setObjectName("advanced");
	auto *col = new QVBoxLayout(box);
	col->setContentsMargins(16, 10, 16, 14);
	col->setSpacing(10);

	auto *head = new QHBoxLayout();
	head->setSpacing(10);
	head->addWidget(new GlyphWidget(Glyph::Gear, 24, box));
	auto *title = new QLabel(tr_("Advanced"), box);
	title->setObjectName("advTitle");
	head->addWidget(title);
	head->addStretch(1);
	auto *toggle = new QToolButton(box);
	toggle->setObjectName("advToggle");
	toggle->setCheckable(true);
	toggle->setChecked(true);
	toggle->setArrowType(Qt::UpArrow);
	toggle->setCursor(Qt::PointingHandCursor);
	toggle->setAccessibleName(tr_("Advanced"));
	adv_toggle_ = toggle;
	head->addWidget(toggle);
	col->addLayout(head);

	adv_body_ = new QWidget(box);
	auto *adv_col = new QVBoxLayout(adv_body_);
	adv_col->setContentsMargins(0, 0, 0, 0);
	adv_col->setSpacing(12);
	adv_col->addWidget(build_engine_choice(adv_body_));
	auto *body = new QHBoxLayout();
	body->setContentsMargins(0, 0, 0, 0);
	body->setSpacing(14);
	adv_col->addLayout(body);
	adv_col->addWidget(build_dynamics(adv_body_));
	adv_col->addWidget(build_stages(adv_body_));

	auto *table = new QWidget(adv_body_);
	table->setObjectName("infoTable");
	auto *g = new QGridLayout(table);
	g->setContentsMargins(14, 8, 14, 8);
	g->setVerticalSpacing(0);
	auto add_row = [&](int r, const char *label, QLabel *&value) {
		auto *l = new QLabel(tr_(label), table);
		l->setObjectName("infoLabel");
		value = new QLabel(table);
		value->setObjectName("infoValue");
		value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		g->addWidget(l, r, 0);
		g->addWidget(value, r, 1);
	};
	add_row(0, "Editor.Pitch", pitch_value_);
	add_row(1, "Editor.Formants", formant_value_);
	add_row(2, "Editor.F0", f0_value_);
	add_row(3, "Editor.Sound", sound_value_);
	add_row(4, "Editor.Protection", protection_value_);
	add_row(5, "Editor.Latency", latency_value_);
	add_row(6, "Editor.GainReduction", gr_value_);
	add_row(7, "Ceiling", ceiling_value_);
	body->addWidget(table, 0);

	graph_ = new ResponseGraph(adv_body_);
	graph_->set_labels(tr_("Editor.Body"), tr_("Presence"));
	graph_->set_empty_text(tr_("Editor.Formants.Empty"));
	graph_->on_band_moved = [this](int band, double hz, bool final) {
		const char *k = band == 0 ? key::shelf_hz : key::presence_hz;
		write([&](obs_data_t *s) { obs_data_set_int(s, k, static_cast<long long>(hz)); }, final);
	};
	graph_->set_view(ResponseGraph::View::Formants);

	// Graph view: the live formants (milestone 4) or the EQ curve with its draggable points
	auto *graph_col = new QVBoxLayout();
	graph_col->setSpacing(6);
	auto *views = new QHBoxLayout();
	views->setSpacing(6);
	view_ = new QButtonGroup(adv_body_);
	view_->setExclusive(true);
	const std::pair<ResponseGraph::View, const char *> view_items[] = {{ResponseGraph::View::Formants,
									    "Editor.View.Formants"},
									   {ResponseGraph::View::Eq, "Editor.View.Eq"}};
	for (const auto &[v, label] : view_items) {
		auto *b = new QPushButton(tr_(label), adv_body_);
		b->setObjectName("choice");
		b->setCheckable(true);
		b->setChecked(v == ResponseGraph::View::Formants);
		b->setCursor(Qt::PointingHandCursor);
		view_->addButton(b, int(v));
		views->addWidget(b, 1);
	}
	connect(view_, &QButtonGroup::idClicked, this, [this](int id) {
		const auto v = ResponseGraph::View(id);
		graph_->set_view(v);
		graph_->setToolTip(v == ResponseGraph::View::Eq ? tr_("Editor.Graph.Tip") : tr_("Editor.Formants.Tip"));
	});
	graph_->setToolTip(tr_("Editor.Formants.Tip"));
	graph_col->addLayout(views);
	graph_col->addWidget(graph_, 1);
	body->addLayout(graph_col, 1);
	col->addWidget(adv_body_);

	connect(toggle, &QToolButton::toggled, this, [this, toggle](bool open) {
		toggle->setArrowType(open ? Qt::UpArrow : Qt::DownArrow);
		adv_body_->setVisible(open);
		QTimer::singleShot(0, this, [this] { fit_height(); });
	});
	return box;
}

// Pitch engine and, for Creative, its window: segmented buttons in the preset style
QWidget *EditorDialog::build_engine_choice(QWidget *parent)
{
	auto *w = new QWidget(parent);
	auto *grid = new QGridLayout(w);
	grid->setContentsMargins(0, 0, 0, 0);
	grid->setHorizontalSpacing(10);
	grid->setVerticalSpacing(8);

	auto add_group = [&](int r, const char *label, const char *tip, QButtonGroup *&group,
			     std::initializer_list<std::pair<int, const char *>> items) {
		auto *l = new QLabel(tr_(label), w);
		l->setObjectName("choiceLabel");
		l->setToolTip(tr_(tip));
		grid->addWidget(l, r, 0);
		group = new QButtonGroup(w);
		group->setExclusive(true);
		int c = 1;
		for (const auto &[id, text] : items) {
			auto *b = new QPushButton(tr_(text), w);
			b->setObjectName("choice");
			b->setCheckable(true);
			b->setCursor(Qt::PointingHandCursor);
			b->setToolTip(tr_(tip));
			group->addButton(b, id);
			grid->addWidget(b, r, c++);
		}
		return l;
	};
	add_group(0, "PitchEngine", "PitchEngine.Tip", engine_,
		  {{0, "Editor.Engine.Natural"}, {1, "Editor.Engine.Creative"}});
	QLabel *wl = add_group(1, "Editor.Window", "CreativeWindow.Tip", window_,
			       {{80, "Editor.Window.80"}, {120, "Editor.Window.120"}, {160, "Editor.Window.160"}});
	for (int c = 1; c <= 3; ++c)
		grid->setColumnStretch(c, 1);
	// The window row shows only for Creative; keep its widgets together to hide them as one
	window_row_ = wl;

	connect(engine_, &QButtonGroup::idClicked, this, [this](int id) {
		write([&](obs_data_t *s) { obs_data_set_string(s, key::pitch_engine, id ? "creative" : "psola"); },
		      true);
		QTimer::singleShot(0, this, [this] { fit_height(); });
	});
	connect(window_, &QButtonGroup::idClicked, this,
		[this](int ms) { write([&](obs_data_t *s) { obs_data_set_int(s, key::creative_window, ms); }, true); });
	return w;
}

QWidget *EditorDialog::build_dynamics(QWidget *parent)
{
	auto *w = new QWidget(parent);
	auto *grid = new QGridLayout(w);
	grid->setContentsMargins(0, 0, 0, 0);
	grid->setHorizontalSpacing(12);
	grid->setVerticalSpacing(6);
	const struct {
		const char *key, *label, *tip;
		bool is_float;
		double min, max, scale;
		const char *suffix;
	} items[] = {
		{key::threshold, "Threshold", nullptr, true, -50.0, 0.0, 2.0, " dB"},
		{key::ceiling, "Ceiling", nullptr, true, -12.0, 0.0, 10.0, " dBFS"},
		{key::breath_reduction, "BreathReduction", "BreathReduction.Tip", false, 0.0, 24.0, 1.0, " dB"},
		{key::silence_gate, "SilenceGate", "SilenceGate.Tip", false, 0.0, 30.0, 1.0, " dB"},
	};
	static_assert(std::size(items) == std::tuple_size_v<decltype(adv_sliders_)>);
	int r = 0;
	for (const auto &it : items) {
		auto *l = new QLabel(tr_(it.label), w);
		l->setObjectName("choiceLabel");
		auto *slider = new QSlider(Qt::Horizontal, w);
		slider->setRange(int(std::lround(it.min * it.scale)), int(std::lround(it.max * it.scale)));
		auto *value = new QLabel(w);
		value->setObjectName("advValue");
		value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		value->setMinimumWidth(78);
		if (it.tip) {
			l->setToolTip(tr_(it.tip));
			slider->setToolTip(tr_(it.tip));
		}
		grid->addWidget(l, r, 0);
		grid->addWidget(slider, r, 1);
		grid->addWidget(value, r, 2);
		AdvSlider &a = adv_sliders_[size_t(r)];
		a = {it.key, it.is_float, it.scale, it.suffix, slider, value};

		const AdvSlider *ap = &a;
		auto store = [this, ap](int v, bool final) {
			write(
				[&](obs_data_t *s) {
					if (ap->is_float)
						obs_data_set_double(s, ap->key, double(v) / ap->scale);
					else
						obs_data_set_int(s, ap->key, v);
				},
				final);
		};
		connect(slider, &QSlider::sliderPressed, this, [this] { dragging_ = true; });
		connect(slider, &QSlider::sliderReleased, this, [this, slider, store] {
			dragging_ = false;
			store(slider->value(), true);
		});
		connect(slider, &QSlider::valueChanged, this, [this, store](int v) { store(v, !dragging_); });
		++r;
	}
	grid->setColumnStretch(1, 1);
	return w;
}

QWidget *EditorDialog::build_stages(QWidget *parent)
{
	auto *w = new QWidget(parent);
	auto *col = new QVBoxLayout(w);
	col->setContentsMargins(0, 0, 0, 0);
	col->setSpacing(6);
	auto *title = new QLabel(tr_("Editor.Stages"), w);
	title->setObjectName("choiceLabel");
	title->setToolTip(tr_("Editor.Stages.Tip"));
	col->addWidget(title);
	auto *grid = new QGridLayout();
	grid->setHorizontalSpacing(6);
	grid->setVerticalSpacing(6);
	col->addLayout(grid);
	const std::pair<const char *, const char *> items[] = {
		{key::bypass_pitch, "Editor.Stage.Pitch"},
		{key::bypass_awareness, "Editor.Stage.Awareness"},
		{key::bypass_hpf, "Editor.Stage.Hpf"},
		{key::bypass_eq, "Editor.Stage.Eq"},
		{key::bypass_saturation, "Editor.Stage.Saturation"},
		{key::bypass_compressor, "Editor.Stage.Compressor"},
		{key::bypass_limiter, "Editor.Stage.Limiter"},
	};
	static_assert(std::size(items) == std::tuple_size_v<decltype(stages_)>);
	int i = 0;
	for (const auto &[k, label] : items) {
		auto *b = new QPushButton(tr_(label), w);
		b->setObjectName("choice");
		b->setCheckable(true);
		b->setCursor(Qt::PointingHandCursor);
		b->setToolTip(tr_("Editor.Stages.Tip"));
		grid->addWidget(b, i / 4, i % 4);
		stages_[size_t(i)] = {k, b};
		const char *key_name = k;
		connect(b, &QPushButton::toggled, this, [this, key_name](bool on) {
			write([&](obs_data_t *s) { obs_data_set_bool(s, key_name, !on); }, true);
		});
		++i;
	}
	return w;
}

QWidget *EditorDialog::build_footer()
{
	auto *w = new QWidget(this);
	auto *row = new QHBoxLayout(w);
	row->setContentsMargins(0, 0, 0, 0);
	auto *defaults = new QPushButton(tr_("Editor.Defaults"), w);
	defaults->setObjectName("footer");
	auto *close = new QPushButton(tr_("Editor.Close"), w);
	close->setObjectName("footer");
	row->addWidget(defaults);
	row->addStretch(1);
	row->addWidget(close);
	connect(defaults, &QPushButton::clicked, this, [this] { write(write_default_values, true); });
	connect(close, &QPushButton::clicked, this, &QDialog::close);
	return w;
}

void EditorDialog::write(const std::function<void(obs_data_t *)> &change, bool refresh_properties)
{
	obs_source_t *src = obs_weak_source_get_source(weak_);
	if (!src)
		return;
	obs_data_t *current = obs_source_get_settings(src);
	obs_data_t *d = obs_data_create();
	set_defaults(d);
	obs_data_apply(d, current);
	change(d);
	mark_custom_if_changed(d);
	obs_source_update(src, d);
	if (refresh_properties)
		obs_source_update_properties(src);
	obs_data_release(d);
	obs_data_release(current);
	obs_source_release(src);
	sync_from_settings();
}

void EditorDialog::sync_from_settings()
{
	obs_source_t *src = obs_weak_source_get_source(weak_);
	if (!src)
		return;
	obs_data_t *s = obs_source_get_settings(src);

	// Preset buttons: none checked for "custom"
	const QString preset = QString::fromUtf8(obs_data_get_string(s, key::preset));
	presets_->setExclusive(false);
	for (QAbstractButton *b : presets_->buttons()) {
		QSignalBlocker blk(b);
		b->setChecked(b->property("presetId").toString() == preset);
	}
	presets_->setExclusive(true);

	if (!dragging_) {
		for (const MacroRow &r : rows_) {
			const int v = int(obs_data_get_int(s, r.key));
			if (r.slider->value() != v) {
				QSignalBlocker b1(r.slider), b2(r.spin);
				r.slider->setValue(v);
				r.spin->setValue(v);
			}
		}
	}

	{
		QSignalBlocker b(power_);
		const bool on = obs_source_enabled(src);
		power_->setChecked(on);
		power_->setText(on ? QStringLiteral("ON") : QStringLiteral("OFF"));
	}

	const VoiceParams p = read_params(s);
	const bool changed = p.depth != shown_.depth || p.presence != shown_.presence ||
			     p.shelf_hz != shown_.shelf_hz || p.presence_hz != shown_.presence_hz ||
			     p.bypass_eq != shown_.bypass_eq || p.bypass_hpf != shown_.bypass_hpf || !graph_primed_;
	if (changed) {
		graph_->set_params(p, sample_rate_);
		graph_primed_ = true;
	}
	shown_ = p;

	protection_value_->setText(QStringLiteral("%1 %").arg(obs_data_get_int(s, key::naturalness)));
	pitch_value_->setText(p.bypass_pitch ? tr_("Editor.Off")
					     : QStringLiteral("%1 st").arg(double(pitch_st(p)), 0, 'f', 1));
	latency_value_->setText(QStringLiteral("%1 ms").arg(latency_ms_[pitch_mode(p)], 0, 'f', 2));
	if (QAbstractButton *b = engine_->button(p.creative ? 1 : 0); b && !b->isChecked()) {
		QSignalBlocker blk(b);
		b->setChecked(true);
	}
	const int window_ms = int(kCreativeWindowMs[std::clamp(p.creative_window, 0, kCreativeWindows - 1)]);
	if (QAbstractButton *b = window_->button(window_ms); b && !b->isChecked()) {
		QSignalBlocker blk(b);
		b->setChecked(true);
	}
	window_row_->setVisible(p.creative);
	for (const auto &[k, b] : stages_) {
		const bool on = !obs_data_get_bool(s, k);
		if (b->isChecked() != on) {
			QSignalBlocker blk(b);
			b->setChecked(on);
		}
	}
	if (!dragging_) {
		for (const AdvSlider &a : adv_sliders_) {
			const double v = a.is_float ? obs_data_get_double(s, a.key)
						    : double(obs_data_get_int(s, a.key));
			const int sv = int(std::lround(v * a.scale));
			if (a.slider->value() != sv) {
				QSignalBlocker blk(a.slider);
				a.slider->setValue(sv);
			}
		}
	}
	for (const AdvSlider &a : adv_sliders_) {
		const double v = double(a.slider->value()) / a.scale;
		a.value->setText(
			QStringLiteral("%1%2").arg(v, 0, 'f', a.scale > 1.0 ? 1 : 0).arg(QString::fromUtf8(a.suffix)));
	}
	for (QAbstractButton *b : window_->buttons())
		b->setVisible(p.creative);
	formant_value_->setText(
		p.bypass_pitch ? tr_("Editor.Off")
			       : QStringLiteral("%1 %").arg(100.0 * (double(resonance_to_formant(p.resonance)) - 1.0),
							    0, 'f', 1));
	ceiling_value_->setText(QStringLiteral("%1 dBFS").arg(obs_data_get_double(s, key::ceiling), 0, 'f', 1));

	obs_data_release(s);
	obs_source_release(src);
}

void EditorDialog::on_tick()
{
	obs_source_t *src = obs_weak_source_get_source(weak_);
	if (!src) {
		close(); // the filter is gone
		return;
	}
	obs_source_release(src);

	TelemetryRecord r;
	while (telemetry_->pop(r)) {
		meter_->push(r);
		if (r.sound >= 0 && r.sound < kSoundCount)
			sound_votes_[size_t(r.sound)] += 1.0f;
		if (r.f0_hz > 0.0f) {
			f0_shown_ = r.f0_hz;
			f0_hold_ = 15; // keep the last voiced value ~0.5 s through short gaps
		}
	}
	meter_->tick();
	if (f0_hold_ > 0)
		--f0_hold_;
	f0_value_->setText(f0_hold_ > 0 ? QStringLiteral("%1 Hz").arg(double(f0_shown_), 0, 'f', 0)
					: QStringLiteral("\u2014"));
	gr_value_->setText(shown_.bypass_compressor
				   ? tr_("Editor.Off")
				   : QStringLiteral("%1 dB").arg(double(meter_->gain_reduction_db()), 0, 'f', 1));

	// Sound: the most frequent class of the last ~0.2 s, so the label is readable
	static const char *const kSoundKeys[kSoundCount] = {"Sound.Silence", "Sound.Breath", "Sound.Fricative",
							    "Sound.Plosive", "Sound.Nasal",  "Sound.Vowel"};
	size_t best = 0;
	for (size_t i = 0; i < sound_votes_.size(); ++i) {
		if (sound_votes_[i] > sound_votes_[best])
			best = i;
	}
	sound_value_->setText(sound_votes_[best] > 0.05f ? tr_(kSoundKeys[best]) : QStringLiteral("\u2014"));
	for (float &v : sound_votes_)
		v *= 0.75f;

	// Formants: about 10 analyses a second, only while that view is on screen
	if (tick_ % 3 == 0 && graph_->view() == ResponseGraph::View::Formants && adv_body_->isVisible())
		update_formants();

	// Pick up changes made in OBS's own properties panel (4 times a second is plenty)
	if (++tick_ % 8 == 0)
		sync_from_settings();
}

// LPC of the newest ~40 ms of input and output. Only voiced audio updates the picture (consonants and
// pauses have no formants to show); the last voiced shape stays, dimmed, through pauses.
void EditorDialog::update_formants()
{
	const uint32_t written = telemetry_->tap.written();
	if (written == tap_seen_)
		return;
	tap_seen_ = written;
	const int n = FormantAnalyzer::window_samples(sample_rate_);
	tap_in_.resize(size_t(n));
	tap_out_.resize(size_t(n));
	if (telemetry_->tap.copy_latest(tap_in_.data(), tap_out_.data(), uint32_t(n)) < uint32_t(n))
		return;

	const bool voiced = f0_hold_ > 12; // a voiced block arrived within the last ~0.1 s
	if (voiced) {
		const FormantFrame in = analyzer_.analyze(tap_in_.data(), n, sample_rate_);
		const FormantFrame out = analyzer_.analyze(tap_out_.data(), n, sample_rate_);
		// Light smoothing so the curve breathes with the voice without jittering
		auto blend = [](FormantFrame &shown, const FormantFrame &f) {
			if (!f.valid)
				return;
			if (!shown.valid) {
				shown = f;
				return;
			}
			for (size_t i = 0; i < shown.envelope_db.size(); ++i)
				shown.envelope_db[i] = 0.6f * shown.envelope_db[i] + 0.4f * f.envelope_db[i];
			for (size_t k = 0; k < 3; ++k) {
				const float a = shown.formant_hz[k], b = f.formant_hz[k];
				shown.formant_hz[k] = (a > 0.0f && b > 0.0f && std::fabs(b / a - 1.0f) < 0.3f)
							      ? 0.6f * a + 0.4f * b
							      : b;
			}
		};
		blend(formants_in_, in);
		blend(formants_out_, out);
		unvoiced_ticks_ = 0;
	} else {
		++unvoiced_ticks_;
	}
	graph_->set_formants(formants_in_, formants_out_, unvoiced_ticks_ > 3);
}

// --- editor.hpp ----------------------------------------------------------------------------------

namespace editor {

void open(const void *instance, obs_source_t *filter, std::shared_ptr<TelemetryBuffer> telemetry)
{
	auto &map = registry();
	auto it = map.find(instance);
	if (it != map.end() && it->second) {
		EditorDialog *d = it->second;
		d->showNormal();
		d->raise();
		d->activateWindow();
		return;
	}
	auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto *d = new EditorDialog(filter, std::move(telemetry), main);
	map[instance] = d;
	d->show();
	d->raise();
	d->activateWindow();
}

void close(const void *instance)
{
	if (!qApp)
		return;
	// Filters can be destroyed off the UI thread: close on the UI thread
	QMetaObject::invokeMethod(
		qApp,
		[instance] {
			auto &map = registry();
			auto it = map.find(instance);
			if (it == map.end())
				return;
			if (it->second)
				it->second->close();
			map.erase(it);
		},
		Qt::QueuedConnection);
}

void close_all()
{
	auto &map = registry();
	for (auto &[k, d] : map)
		if (d)
			delete d.data();
	map.clear();
}

} // namespace editor
} // namespace snp
