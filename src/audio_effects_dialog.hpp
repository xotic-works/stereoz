#pragma once

#include "audio_effects.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <functional>

namespace stereoz {

    class AudioEffectsDialog : public QDialog {
        Q_OBJECT
    public:
        AudioEffectsDialog(const AudioEffectsConfig &initialCfg,
                           std::function<void(const AudioEffectsConfig &)> onChanged,
                           QWidget *parent = nullptr);

        void setConfig(const AudioEffectsConfig &cfg);
        AudioEffectsConfig config() const { return cfg_; }

    private:
        void syncUiFromConfig();
        void updateStatusBanner();
        void emitChange();
        void applyReverbPreset(const QString &presetName);

        AudioEffectsConfig cfg_;
        std::function<void(const AudioEffectsConfig &)> onChanged_;
        bool updatingUi_ = false;

        QLabel *statusBadge_ = nullptr;
        QLabel *engineHint_ = nullptr;

        QRadioButton *modeNormalBtn_ = nullptr;
        QRadioButton *modeNightcoreBtn_ = nullptr;
        QRadioButton *modeDaycoreBtn_ = nullptr;

        QSlider *nightcoreSlider_ = nullptr;
        QLabel *nightcoreValLabel_ = nullptr;
        QSlider *daycoreSlider_ = nullptr;
        QLabel *daycoreValLabel_ = nullptr;

        QCheckBox *reverbCheck_ = nullptr;
        QComboBox *reverbPresetCombo_ = nullptr;
        QSlider *roomSizeSlider_ = nullptr;
        QLabel *roomSizeVal_ = nullptr;
        QSlider *dampingSlider_ = nullptr;
        QLabel *dampingVal_ = nullptr;
        QSlider *wetSlider_ = nullptr;
        QLabel *wetVal_ = nullptr;
        QSlider *drySlider_ = nullptr;
        QLabel *dryVal_ = nullptr;
        QSlider *decaySlider_ = nullptr;
        QLabel *decayVal_ = nullptr;
    };

} // namespace stereoz
