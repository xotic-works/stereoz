#pragma once

#include "app_icon.hpp"

#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <functional>

namespace stereoz {

    struct EqConfig {
        bool enabled = true;
        QString preset = QStringLiteral("Flat");
        QVector<int> bands = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}; // -12..+12 dB
    };

    class SpectrumCanvas : public QWidget {
    public:
        explicit SpectrumCanvas(QWidget *parent = nullptr) : QWidget(parent) {
            setMinimumHeight(190);
            bars_.fill(0.08f, kBarCount);
            peaks_.fill(0.10f, kBarCount);

            timer_.setInterval(45); // ~22 fps agar tetap ringan di CPU low-spec
            connect(&timer_, &QTimer::timeout, this, [this]() { step(); });
            timer_.start();
        }

        void setPlaying(bool playing) { playing_ = playing; }
        void setBands(const QVector<int> &bands) { bands_ = bands; }
        void setAccentColor(const QColor &c) { accent_ = c; update(); }

    protected:
        void paintEvent(QPaintEvent *) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);

            p.fillRect(rect(), QColor(0x1a, 0x17, 0x1d));

            const int w = width();
            const int h = height();
            const int padX = 16;
            const int padY = 14;
            const int usableW = w - padX * 2;
            const int usableH = h - padY * 2;
            const float stepW = static_cast<float>(usableW) / kBarCount;
            const float barW = std::max(3.0f, stepW * 0.66f);

            // Grid tipis
            p.setPen(QColor(255, 255, 255, 18));
            for (int g = 1; g <= 3; ++g) {
                const int gy = padY + (usableH * g) / 4;
                p.drawLine(padX, gy, w - padX, gy);
            }

            QLinearGradient grad(0, h - padY, 0, padY);
            grad.setColorAt(0.0, accent_.darker(130));
            grad.setColorAt(0.6, accent_);
            grad.setColorAt(1.0, QColor(0xd8, 0xc2, 0xff));

            for (int i = 0; i < kBarCount; ++i) {
                const float x = padX + i * stepW + (stepW - barW) * 0.5f;
                const float bh = std::max(3.0f, bars_[i] * usableH);
                const float y = h - padY - bh;

                p.setPen(Qt::NoPen);
                p.setBrush(grad);
                p.drawRoundedRect(QRectF(x, y, barW, bh), 2.5, 2.5);

                // Peak cap
                const float py = h - padY - peaks_[i] * usableH;
                p.setBrush(QColor(245, 240, 255, 220));
                p.drawRect(QRectF(x, py - 2.0f, barW, 2.0f));
            }
        }

    private:
        void step() {
            phase_ += 0.19f;
            for (int i = 0; i < kBarCount; ++i) {
                float target = 0.04f;
                if (playing_) {
                    const int bandIdx = std::clamp((i * 10) / kBarCount, 0, 9);
                    const float gainFactor = (bandIdx < bands_.size())
                    ? (1.0f + bands_[bandIdx] * 0.045f)
                    : 1.0f;
                    const float wave = 0.5f + 0.5f * std::sin(phase_ + i * 0.42f)
                    * std::cos(phase_ * 0.57f - i * 0.19f);
                    const float jitter = static_cast<float>(QRandomGenerator::global()->bounded(100)) / 240.0f;
                    target = std::clamp((0.20f + wave * 0.55f + jitter) * gainFactor, 0.08f, 0.98f);
                }
                bars_[i] += (target - bars_[i]) * (target > bars_[i] ? 0.35f : 0.16f);
                if (bars_[i] > peaks_[i]) peaks_[i] = bars_[i];
                else peaks_[i] = std::max(bars_[i], peaks_[i] - 0.015f);
            }
            update();
        }

        static constexpr int kBarCount = 32;
        QVector<float> bars_;
        QVector<float> peaks_;
        QVector<int> bands_ = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        QColor accent_ = QColor(0x93, 0x5c, 0xd8);
        QTimer timer_;
        bool playing_ = false;
        float phase_ = 0.0f;
    };

    class VisualizerEqDialog : public QDialog {
    public:
        VisualizerEqDialog(EqConfig cfg,
                           bool isPlaying,
                           std::function<void(const EqConfig &)> onChanged,
                           QWidget *parent = nullptr)
        : QDialog(parent), cfg_(std::move(cfg)), onChanged_(std::move(onChanged)) {
            setWindowTitle(QStringLiteral("Audio Visualizer & 10-Band EQ"));
            setWindowIcon(makeAppIcon());
            resize(660, 440);

            if (cfg_.bands.size() != 10) cfg_.bands.fill(0, 10);

            auto *root = new QVBoxLayout(this);
            root->setContentsMargins(12, 12, 12, 12);
            root->setSpacing(10);

            canvas_ = new SpectrumCanvas(this);
            canvas_->setPlaying(isPlaying);
            canvas_->setBands(cfg_.bands);
            root->addWidget(canvas_, 1);

            auto *topCtrl = new QHBoxLayout();
            topCtrl->addWidget(new QLabel(QStringLiteral("Preset:"), this));
            presetCombo_ = new QComboBox(this);
            presetCombo_->addItems({
                QStringLiteral("Flat"),
                                   QStringLiteral("Bass Boost"),
                                   QStringLiteral("Vocal"),
                                   QStringLiteral("Rock"),
                                   QStringLiteral("Night Mode"),
                                   QStringLiteral("Custom")
            });
            const int pIdx = presetCombo_->findText(cfg_.preset);
            presetCombo_->setCurrentIndex(pIdx >= 0 ? pIdx : 0);
            topCtrl->addWidget(presetCombo_);

            auto *resetBtn = new QPushButton(QStringLiteral("Reset Flat"), this);
            topCtrl->addStretch();
            topCtrl->addWidget(resetBtn);
            root->addLayout(topCtrl);

            static const char *kFreqs[10] = {
                "31Hz", "62Hz", "125Hz", "250Hz", "500Hz",
                "1kHz", "2kHz", "4kHz", "8kHz", "16kHz"
            };

            auto *eqRow = new QHBoxLayout();
            sliders_.reserve(10);
            valLabels_.reserve(10);
            for (int i = 0; i < 10; ++i) {
                auto *col = new QVBoxLayout();
                col->setSpacing(4);
                auto *vl = new QLabel(QStringLiteral("%1 dB").arg(cfg_.bands[i]), this);
                vl->setAlignment(Qt::AlignCenter);
                QFont vf = vl->font();
                vf.setPointSize(std::max(7, vf.pointSize() - 1));
                vl->setFont(vf);

                auto *sl = new QSlider(Qt::Vertical, this);
                sl->setRange(-12, 12);
                sl->setValue(cfg_.bands[i]);
                sl->setMinimumHeight(110);

                auto *fl = new QLabel(QString::fromLatin1(kFreqs[i]), this);
                fl->setAlignment(Qt::AlignCenter);
                fl->setFont(vf);

                connect(sl, &QSlider::valueChanged, this, [this, i](int v) {
                    cfg_.bands[i] = v;
                    valLabels_[i]->setText(QStringLiteral("%1 dB").arg(v));
                    if (!applyingPreset_) {
                        presetCombo_->blockSignals(true);
                        presetCombo_->setCurrentText(QStringLiteral("Custom"));
                        presetCombo_->blockSignals(false);
                        cfg_.preset = QStringLiteral("Custom");
                    }
                    canvas_->setBands(cfg_.bands);
                    if (onChanged_) onChanged_(cfg_);
                });

                    col->addWidget(vl);
                    col->addWidget(sl, 1, Qt::AlignHCenter);
                    col->addWidget(fl);
                    eqRow->addLayout(col);
                    sliders_.push_back(sl);
                    valLabels_.push_back(vl);
            }
            root->addLayout(eqRow);

            auto *note = new QLabel(
                QStringLiteral("<i>EQ curves & presets are saved to StereOZ.conf. "
                "Spectrum visualizer responds to playback state lightly (low CPU).</i>"),
                                    this);
            note->setWordWrap(true);
            note->setEnabled(false);
            root->addWidget(note);

            connect(presetCombo_, &QComboBox::currentTextChanged, this, [this](const QString &name) {
                applyPreset(name);
            });
            connect(resetBtn, &QPushButton::clicked, this, [this]() {
                presetCombo_->setCurrentText(QStringLiteral("Flat"));
                applyPreset(QStringLiteral("Flat"));
            });
        }

        void setPlaying(bool playing) {
            if (canvas_) canvas_->setPlaying(playing);
        }

    private:
        void applyPreset(const QString &name) {
            QVector<int> vals;
            if (name == QStringLiteral("Flat")) vals = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            else if (name == QStringLiteral("Bass Boost")) vals = {6, 5, 4, 2, 0, 0, 1, 2, 2, 1};
            else if (name == QStringLiteral("Vocal")) vals = {-2, -2, -1, 2, 4, 5, 4, 2, 0, -1};
            else if (name == QStringLiteral("Rock")) vals = {4, 3, 2, 0, -1, 1, 3, 4, 4, 3};
            else if (name == QStringLiteral("Night Mode")) vals = {-4, -2, 0, 2, 2, 1, 0, -2, -3, -4};
            else return;

            applyingPreset_ = true;
            cfg_.preset = name;
            cfg_.bands = vals;
            for (int i = 0; i < 10; ++i) {
                sliders_[i]->setValue(vals[i]);
                valLabels_[i]->setText(QStringLiteral("%1 dB").arg(vals[i]));
            }
            applyingPreset_ = false;
            canvas_->setBands(cfg_.bands);
            if (onChanged_) onChanged_(cfg_);
        }

        EqConfig cfg_;
        std::function<void(const EqConfig &)> onChanged_;
        bool applyingPreset_ = false;

        SpectrumCanvas *canvas_ = nullptr;
        QComboBox *presetCombo_ = nullptr;
        QVector<QSlider *> sliders_;
        QVector<QLabel *> valLabels_;
    };

} // namespace stereoz
