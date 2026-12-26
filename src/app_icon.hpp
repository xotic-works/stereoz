#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace stereoz {

    inline QPixmap renderRadioLogo(int size, const QColor &fgColor, bool withBadgeBg = false) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);

        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);

        const qreal s = size;
        if (withBadgeBg) {
            QPainterPath bg;
            bg.addRoundedRect(QRectF(s * 0.04, s * 0.04, s * 0.92, s * 0.92), s * 0.22, s * 0.22);
            p.fillPath(bg, QColor(0x28, 0x23, 0x2d));
            p.setPen(QPen(QColor(0x93, 0x5c, 0xd8, 170), qMax(1.0, s * 0.03)));
            p.drawPath(bg);
        }

        const qreal pad = withBadgeBg ? s * 0.16 : s * 0.08;
        const qreal inner = s - pad * 2.0;
        const qreal stroke = qMax(1.5, inner * 0.075);

        QPen pen(fgColor, stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);

        // Antena miring
        p.drawLine(QPointF(pad + inner * 0.26, pad + inner * 0.34),
                   QPointF(pad + inner * 0.72, pad + inner * 0.10));

        // Bodi radio
        const QRectF body(pad + inner * 0.06, pad + inner * 0.32, inner * 0.88, inner * 0.58);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(body, inner * 0.12, inner * 0.12);

        // Speaker kiri (lingkaran)
        const QPointF spkCenter(body.left() + body.width() * 0.33, body.center().y());
        const qreal spkR = body.height() * 0.30;
        p.drawEllipse(spkCenter, spkR, spkR);
        p.setBrush(fgColor);
        p.setPen(Qt::NoPen);
        p.drawEllipse(spkCenter, spkR * 0.36, spkR * 0.36);

        // Tombol/dial & kisi kanan
        p.setPen(QPen(fgColor, qMax(1.2, stroke * 0.75), Qt::SolidLine, Qt::RoundCap));
        const qreal rx1 = body.left() + body.width() * 0.65;
        const qreal rx2 = body.right() - body.width() * 0.12;
        p.drawLine(QPointF(rx1, body.top() + body.height() * 0.32),
                   QPointF(rx2, body.top() + body.height() * 0.32));
        p.drawLine(QPointF(rx1, body.top() + body.height() * 0.52),
                   QPointF(rx2, body.top() + body.height() * 0.52));

        p.setBrush(fgColor);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(rx1 + (rx2 - rx1) * 0.5, body.top() + body.height() * 0.74),
                      body.height() * 0.095, body.height() * 0.095);

        return pm;
    }

    inline QIcon makeAppIcon() {
        QIcon icon;
        const QColor purple(0x93, 0x5c, 0xd8);
        for (int sz : {16, 24, 32, 48, 64, 128, 256}) {
            icon.addPixmap(renderRadioLogo(sz, purple.lighter(115), true));
        }
        return icon;
    }

} // namespace stereoz
