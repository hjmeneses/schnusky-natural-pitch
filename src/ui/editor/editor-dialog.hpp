#pragma once

#include "../../audio/voice-engine.hpp"
#include "../../filter-settings.hpp"
#include "formant-analyzer.hpp"
#include "telemetry-buffer.hpp"

#include <obs-module.h>

#include <QDialog>

#include <array>
#include <functional>
#include <iterator>
#include <memory>
#include <vector>

class QAbstractButton;
class QButtonGroup;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QTimer;
class QWidget;

namespace snp {

class LevelMeter;
class ResponseGraph;

// Non-modal editor, one per filter instance. Reads and writes the filter's own obs_data_t (the single
// source of truth), so it never drifts from the OBS properties.
class EditorDialog : public QDialog {
public:
	EditorDialog(obs_source_t *filter, std::shared_ptr<TelemetryBuffer> telemetry, QWidget *parent);
	~EditorDialog() override;

protected:
	void showEvent(QShowEvent *) override;
	void hideEvent(QHideEvent *) override;

private:
	struct MacroRow {
		const char *key;
		QSlider *slider;
		QSpinBox *spin;
	};

	QWidget *build_header();
	QWidget *build_presets();
	QWidget *build_macros();
	QWidget *build_advanced();
	QWidget *build_footer();

	// Applies a change to a copy of the settings and hands it to obs_source_update.
	// refresh_properties also asks OBS to rebuild its properties panel (not while dragging).
	void write(const std::function<void(obs_data_t *)> &change, bool refresh_properties);
	void fit_height();
	void sync_from_settings();
	void on_tick();

	obs_weak_source_t *weak_ = nullptr;
	std::shared_ptr<TelemetryBuffer> telemetry_;
	double sample_rate_ = 48000.0;
	int tick_ = 0;
	bool dragging_ = false;
	bool graph_primed_ = false;
	bool fitted_ = false;

	QTimer *timer_ = nullptr;
	LevelMeter *meter_ = nullptr;
	QButtonGroup *presets_ = nullptr;
	QButtonGroup *engine_ = nullptr; // pitch engine: id 0 = Natural (PSOLA), 1 = Creative
	QButtonGroup *window_ = nullptr; // Creative window: id = milliseconds
	QWidget *window_row_ = nullptr;
	MacroRow rows_[std::size(kMacroKeys)] = {}; // one per macro slider, same order
	QPushButton *power_ = nullptr;
	QAbstractButton *adv_toggle_ = nullptr;
	QWidget *adv_body_ = nullptr;
	QWidget *build_engine_choice(QWidget *parent);
	QWidget *build_dynamics(QWidget *parent);
	void update_formants();
	FormantAnalyzer analyzer_;
	FormantFrame formants_in_, formants_out_;
	std::vector<float> tap_in_, tap_out_;
	uint32_t tap_seen_ = 0;
	int unvoiced_ticks_ = 0;
	QButtonGroup *view_ = nullptr;
	QWidget *build_stages(QWidget *parent);

	// Advanced sliders (compressor, limiter, breaths, gate): slider units = value * scale
	struct AdvSlider {
		const char *key = nullptr;
		bool is_float = false;
		double scale = 1.0;
		const char *suffix = "";
		QSlider *slider = nullptr;
		QLabel *value = nullptr;
	};
	std::array<AdvSlider, 4> adv_sliders_{};
	// Stage switches: checked = stage on (the setting stores the bypass)
	std::array<std::pair<const char *, QPushButton *>, 7> stages_{};
	ResponseGraph *graph_ = nullptr;
	QLabel *protection_value_ = nullptr;
	QLabel *latency_value_ = nullptr;
	double latency_ms_[1 + kCreativeWindows] = {}; // by pitch_mode(): PSOLA, then each Creative window
	QLabel *gr_value_ = nullptr;
	QLabel *pitch_value_ = nullptr;
	QLabel *formant_value_ = nullptr;
	QLabel *f0_value_ = nullptr;
	QLabel *sound_value_ = nullptr;
	std::array<float, kSoundCount> sound_votes_{};
	float f0_shown_ = 0.0f;
	int f0_hold_ = 0;
	QLabel *ceiling_value_ = nullptr;
	VoiceParams shown_;
};

} // namespace snp
