#include "audio_effects_dialog.hpp"
#include "app_icon.hpp"

#include <QButtonGroup>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace stereoz {
    namespace {

        QString formatPitchReadout(float speed) {
            const float st = AudioEffectsConfig::speedToSemitones(speed);
            const QString sign = (st >= 0.0f) ? QStringLiteral("+") : QString();
            return QStringLiteral("%1× (%2%3 st)")
                .arg(speed, 0, 'f', 2)
                .arg(sign)
                .arg(st, 0, 'f', 1);
        }

        QString formatPct(int v) {
            return QStringLiteral("%1%").arg(v);
        }

    } // namespace

    AudioEffectsDialog::AudioEffectsDialog(const AudioEffectsConfig &initialCfg,
                                           std::function<void(const AudioEffectsConfig &)> onChanged,
                                           QWidget *parent)
        : QDialog(parent, Qt::Window),
          cfg_(initialCfg),
          onChanged_(std::move(onChanged)) {
        setWindowTitle(QStringLiteral("Audio Effects — Nightcore, Daycore & Reverb"));
        setWindowIcon(makeAppIcon());
        setMinimumWidth(520);

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(14, 14, 14, 14);
        root->setSpacing(12);

        // Status Banner (matches StereOZ dark-purple accent cards)
        auto *banner = new QFrame(this);
        banner->setStyleSheet(QStringLiteral(
            "QFrame { background:#1a171d; border:1px solid #3a3245; border-radius:8px; }"));
        auto *bannerLay = new QVBoxLayout(banner);
        bannerLay->setContentsMargins(14, 10, 14, 10);
        bannerLay->setSpacing(4);

        statusBadge_ = new QLabel(this);
        statusBadge_->setStyleSheet(QStringLiteral("border:none; background:transparent; font-weight:bold; color:#d8c2ff;"));
        QFont bf = statusBadge_->font();
        bf.setPointSize(bf.pointSize() + 2);
        statusBadge_->setFont(bf);

        engineHint_ = new QLabel(this);
        engineHint_->setWordWrap(true);
        engineHint_->setStyleSheet(QStringLiteral("border:none; background:transparent; color:#a899bc;"));
        bannerLay->addWidget(statusBadge_);
        bannerLay->addWidget(engineHint_);
        root->addWidget(banner);

        // ---- Speed / Pitch Modes (Mutually Exclusive) ----
        auto *speedBox = new QGroupBox(QStringLiteral("Speed && Pitch Mode"), this);
        auto *speedLay = new QVBoxLayout(speedBox);
        speedLay->setSpacing(10);

        auto *modeRow = new QHBoxLayout();
        modeNormalBtn_ = new QRadioButton(QStringLiteral("Normal (Bypass)"), speedBox);
        modeNightcoreBtn_ = new QRadioButton(QStringLiteral("Nightcore"), speedBox);
        modeDaycoreBtn_ = new QRadioButton(QStringLiteral("Daycore"), speedBox);

        auto *modeGroup = new QButtonGroup(this);
        modeGroup->setExclusive(true);
        modeGroup->addButton(modeNormalBtn_, static_cast<int>(SpeedEffectMode::Normal));
        modeGroup->addButton(modeNightcoreBtn_, static_cast<int>(SpeedEffectMode::Nightcore));
        modeGroup->addButton(modeDaycoreBtn_, static_cast<int>(SpeedEffectMode::Daycore));

        modeRow->addWidget(modeNormalBtn_);
        modeRow->addWidget(modeNightcoreBtn_);
        modeRow->addWidget(modeDaycoreBtn_);
        modeRow->addStretch();
        speedLay->addLayout(modeRow);

        auto *speedGrid = new QGridLayout();
        speedGrid->setHorizontalSpacing(10);
        speedGrid->setVerticalSpacing(8);

        speedGrid->addWidget(new QLabel(QStringLiteral("Nightcore Speed:"), speedBox), 0, 0);
        nightcoreSlider_ = new QSlider(Qt::Horizontal, speedBox);
        nightcoreSlider_->setRange(105, 160);
        nightcoreValLabel_ = new QLabel(speedBox);
        nightcoreValLabel_->setMinimumWidth(115);
        nightcoreValLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        speedGrid->addWidget(nightcoreSlider_, 0, 1);
        speedGrid->addWidget(nightcoreValLabel_, 0, 2);

        speedGrid->addWidget(new QLabel(QStringLiteral("Daycore Speed:"), speedBox), 1, 0);
        daycoreSlider_ = new QSlider(Qt::Horizontal, speedBox);
        daycoreSlider_->setRange(55, 95);
        daycoreValLabel_ = new QLabel(speedBox);
        daycoreValLabel_->setMinimumWidth(115);
        daycoreValLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        speedGrid->addWidget(daycoreSlider_, 1, 1);
        speedGrid->addWidget(daycoreValLabel_, 1, 2);

        speedLay->addLayout(speedGrid);

        auto *speedTip = new QLabel(
            QStringLiteral("<i>Uses 4-point cubic Hermite varispeed resampling for crisp, low-CPU pitch-coupled Nightcore/Daycore. "
                           "Nightcore and Daycore are mutually exclusive.</i>"),
            speedBox);
        speedTip->setWordWrap(true);
        speedTip->setEnabled(false);
        speedLay->addWidget(speedTip);

        root->addWidget(speedBox);

        // ---- Reverb Processor ----
        auto *reverbBox = new QGroupBox(QStringLiteral("Stereo Reverb (Freeverb DSP)"), this);
        auto *revLay = new QVBoxLayout(reverbBox);
        revLay->setSpacing(10);

        auto *revTop = new QHBoxLayout();
        reverbCheck_ = new QCheckBox(QStringLiteral("Enable Real-Time Reverb"), reverbBox);
        reverbPresetCombo_ = new QComboBox(reverbBox);
        reverbPresetCombo_->addItems({
            QStringLiteral("Default"),
            QStringLiteral("Subtle Room"),
            QStringLiteral("Concert Hall"),
            QStringLiteral("Dreamy / Slowed+Reverb"),
            QStringLiteral("Cathedral"),
            QStringLiteral("Custom")
        });
        revTop->addWidget(reverbCheck_);
        revTop->addStretch();
        revTop->addWidget(new QLabel(QStringLiteral("Preset:"), reverbBox));
        revTop->addWidget(reverbPresetCombo_);
        revLay->addLayout(revTop);

        auto *revGrid = new QGridLayout();
        revGrid->setHorizontalSpacing(10);
        revGrid->setVerticalSpacing(8);

        auto addParamRow = [&](int row, const QString &label, QSlider *&slider, QLabel *&valLbl) {
            revGrid->addWidget(new QLabel(label, reverbBox), row, 0);
            slider = new QSlider(Qt::Horizontal, reverbBox);
            slider->setRange(0, 100);
            valLbl = new QLabel(reverbBox);
            valLbl->setMinimumWidth(46);
            valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            revGrid->addWidget(slider, row, 1);
            revGrid->addWidget(valLbl, row, 2);
        };

        addParamRow(0, QStringLiteral("Room Size:"), roomSizeSlider_, roomSizeVal_);
        addParamRow(1, QStringLiteral("Damping:"), dampingSlider_, dampingVal_);
        addParamRow(2, QStringLiteral("Wet Level:"), wetSlider_, wetVal_);
        addParamRow(3, QStringLiteral("Dry Level:"), drySlider_, dryVal_);
        addParamRow(4, QStringLiteral("Decay:"), decaySlider_, decayVal_);
        revLay->addLayout(revGrid);

        root->addWidget(reverbBox);

        // ---- Footer Actions ----
        auto *footer = new QHBoxLayout();
        auto *resetBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-undo")),
                                         QStringLiteral("Reset All"), this);
        auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);
        footer->addWidget(resetBtn);
        footer->addStretch();
        footer->addWidget(closeBtn);
        root->addLayout(footer);

        // Connections
        connect(modeGroup, &QButtonGroup::idClicked, this, [this](int id) {
            if (updatingUi_) return;
            cfg_.speedMode = static_cast<SpeedEffectMode>(id);
            updateStatusBanner();
            emitChange();
        });

        connect(nightcoreSlider_, &QSlider::valueChanged, this, [this](int v) {
            if (updatingUi_) return;
            cfg_.nightcoreSpeed = v / 100.0f;
            nightcoreValLabel_->setText(formatPitchReadout(cfg_.nightcoreSpeed));
            updateStatusBanner();
            emitChange();
        });

        connect(daycoreSlider_, &QSlider::valueChanged, this, [this](int v) {
            if (updatingUi_) return;
            cfg_.daycoreSpeed = v / 100.0f;
            daycoreValLabel_->setText(formatPitchReadout(cfg_.daycoreSpeed));
            updateStatusBanner();
            emitChange();
        });

        connect(reverbCheck_, &QCheckBox::toggled, this, [this](bool on) {
            if (updatingUi_) return;
            cfg_.reverbEnabled = on;
            updateStatusBanner();
            emitChange();
        });

        connect(reverbPresetCombo_, &QComboBox::currentTextChanged, this, [this](const QString &name) {
            if (updatingUi_ || name == QStringLiteral("Custom")) return;
            applyReverbPreset(name);
        });

        auto hookReverbSlider = [this](QSlider *sl, QLabel *lbl, float &field) {
            connect(sl, &QSlider::valueChanged, this, [this, lbl, &field](int v) {
                if (updatingUi_) return;
                field = v / 100.0f;
                lbl->setText(formatPct(v));
                updatingUi_ = true;
                reverbPresetCombo_->setCurrentText(QStringLiteral("Custom"));
                updatingUi_ = false;
                emitChange();
            });
        };

        hookReverbSlider(roomSizeSlider_, roomSizeVal_, cfg_.reverbRoomSize);
        hookReverbSlider(dampingSlider_, dampingVal_, cfg_.reverbDamping);
        hookReverbSlider(wetSlider_, wetVal_, cfg_.reverbWet);
        hookReverbSlider(drySlider_, dryVal_, cfg_.reverbDry);
        hookReverbSlider(decaySlider_, decayVal_, cfg_.reverbDecay);

        connect(resetBtn, &QPushButton::clicked, this, [this]() {
            cfg_ = AudioEffectsConfig{};
            syncUiFromConfig();
            emitChange();
        });
        connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);

        syncUiFromConfig();
        adjustSize();
    }

    void AudioEffectsDialog::setConfig(const AudioEffectsConfig &cfg) {
        cfg_ = cfg;
        syncUiFromConfig();
    }

    void AudioEffectsDialog::syncUiFromConfig() {
        updatingUi_ = true;
        modeNormalBtn_->setChecked(cfg_.speedMode == SpeedEffectMode::Normal);
        modeNightcoreBtn_->setChecked(cfg_.speedMode == SpeedEffectMode::Nightcore);
        modeDaycoreBtn_->setChecked(cfg_.speedMode == SpeedEffectMode::Daycore);

        const int nc = std::clamp(qRound(cfg_.nightcoreSpeed * 100.0f), 105, 160);
        nightcoreSlider_->setValue(nc);
        nightcoreValLabel_->setText(formatPitchReadout(nc / 100.0f));

        const int dc = std::clamp(qRound(cfg_.daycoreSpeed * 100.0f), 55, 95);
        daycoreSlider_->setValue(dc);
        daycoreValLabel_->setText(formatPitchReadout(dc / 100.0f));

        reverbCheck_->setChecked(cfg_.reverbEnabled);

        const int rRoom = std::clamp(qRound(cfg_.reverbRoomSize * 100.0f), 0, 100);
        const int rDamp = std::clamp(qRound(cfg_.reverbDamping * 100.0f), 0, 100);
        const int rWet = std::clamp(qRound(cfg_.reverbWet * 100.0f), 0, 100);
        const int rDry = std::clamp(qRound(cfg_.reverbDry * 100.0f), 0, 100);
        const int rDecay = std::clamp(qRound(cfg_.reverbDecay * 100.0f), 0, 100);

        roomSizeSlider_->setValue(rRoom);
        roomSizeVal_->setText(formatPct(rRoom));
        dampingSlider_->setValue(rDamp);
        dampingVal_->setText(formatPct(rDamp));
        wetSlider_->setValue(rWet);
        wetVal_->setText(formatPct(rWet));
        drySlider_->setValue(rDry);
        dryVal_->setText(formatPct(rDry));
        decaySlider_->setValue(rDecay);
        decayVal_->setText(formatPct(rDecay));

        updatingUi_ = false;
        updateStatusBanner();
    }

    void AudioEffectsDialog::applyReverbPreset(const QString &name) {
        if (name == QStringLiteral("Default")) {
            cfg_.reverbRoomSize = 0.55f;
            cfg_.reverbDamping = 0.45f;
            cfg_.reverbWet = 0.30f;
            cfg_.reverbDry = 0.85f;
            cfg_.reverbDecay = 0.55f;
        } else if (name == QStringLiteral("Subtle Room")) {
            cfg_.reverbRoomSize = 0.30f;
            cfg_.reverbDamping = 0.60f;
            cfg_.reverbWet = 0.18f;
            cfg_.reverbDry = 0.92f;
            cfg_.reverbDecay = 0.30f;
        } else if (name == QStringLiteral("Concert Hall")) {
            cfg_.reverbRoomSize = 0.72f;
            cfg_.reverbDamping = 0.42f;
            cfg_.reverbWet = 0.38f;
            cfg_.reverbDry = 0.82f;
            cfg_.reverbDecay = 0.68f;
        } else if (name == QStringLiteral("Dreamy / Slowed+Reverb")) {
            cfg_.reverbRoomSize = 0.85f;
            cfg_.reverbDamping = 0.55f;
            cfg_.reverbWet = 0.48f;
            cfg_.reverbDry = 0.78f;
            cfg_.reverbDecay = 0.82f;
        } else if (name == QStringLiteral("Cathedral")) {
            cfg_.reverbRoomSize = 0.95f;
            cfg_.reverbDamping = 0.30f;
            cfg_.reverbWet = 0.56f;
            cfg_.reverbDry = 0.70f;
            cfg_.reverbDecay = 0.90f;
        }
        syncUiFromConfig();
        emitChange();
    }

    void AudioEffectsDialog::updateStatusBanner() {
        QStringList activeParts;
        if (cfg_.speedMode == SpeedEffectMode::Nightcore) {
            activeParts << QStringLiteral("NIGHTCORE %1×").arg(cfg_.nightcoreSpeed, 0, 'f', 2);
        } else if (cfg_.speedMode == SpeedEffectMode::Daycore) {
            activeParts << QStringLiteral("DAYCORE %1×").arg(cfg_.daycoreSpeed, 0, 'f', 2);
        }
        if (cfg_.reverbEnabled) {
            activeParts << QStringLiteral("REVERB");
        }

        if (activeParts.isEmpty()) {
            statusBadge_->setText(QStringLiteral("● BYPASS — Original Audio"));
            statusBadge_->setStyleSheet(QStringLiteral("border:none; background:transparent; font-weight:bold; color:#a899bc;"));
            engineHint_->setText(QStringLiteral(
                "All effects disabled. StereOZ uses its native dual-deck gapless QMediaPlayer engine unchanged."));
        } else {
            statusBadge_->setText(QStringLiteral("● ACTIVE — %1").arg(activeParts.join(QStringLiteral("  +  "))));
            statusBadge_->setStyleSheet(QStringLiteral("border:none; background:transparent; font-weight:bold; color:#d8c2ff;"));
            engineHint_->setText(QStringLiteral(
                "Real-time FFmpeg PCM + custom C++ DSP pipeline active. All controls apply live with zero blocking."));
        }
    }

    void AudioEffectsDialog::emitChange() {
        if (onChanged_) onChanged_(cfg_);
    }

} // namespace stereoz
