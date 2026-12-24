#pragma once
#include "cw/CwSkimmer.h"
#include <QPainter>
#include <QWidget>
#include <optional>

// What the skimmer reads from the station being listened to, newest at the right.
class DecodedLine : public QWidget {
    Q_OBJECT
public:
    DecodedLine(const QString &receiver, QColor color, QWidget *parent = nullptr)
        : QWidget(parent), m_receiver(receiver), m_color(color)
    {
        setObjectName("decoded" + receiver);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setToolTip(tr("The text of the station you are tuned to, from the skimmer. Morse runs 5 to 8 seconds behind."));
    }
    void show(const std::optional<SkimmerSpot> &spot, QColor callColor)
    {
        m_spot = spot;
        m_callColor = callColor;
        update();
    }
    const std::optional<SkimmerSpot> &spot() const { return m_spot; }
    QSize sizeHint() const override { return {400, fontMetrics().height() + 12}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x13, 0x1e, 0x32));
        p.drawRoundedRect(rect(), 6, 6);
        int x = 10;
        const auto put = [&](const QString &text, QColor c, bool bold) {
            if (text.isEmpty()) return;
            QFont f = font();
            f.setBold(bold);
            p.setFont(f);
            p.setPen(c);
            p.drawText(x, 0, width() - x - 10, height(), Qt::AlignVCenter, text);
            x += p.fontMetrics().horizontalAdvance(text) + 12;
        };
        const QColor dim(0x7d, 0x8c, 0xa5);
        put(m_receiver, m_color, true);
        if (!m_spot) return put(tr("No Morse read here yet"), dim, false);
        put(m_spot->call, m_callColor, true);
        put(m_spot->wpm ? tr("%1 WPM").arg(m_spot->wpm) : QString(), dim, false);
        p.setFont(font());
        put(p.fontMetrics().elidedText(m_spot->text, Qt::ElideLeft, std::max(0, width() - x - 10)),
            m_spot->active ? QColor(225, 233, 243) : dim, false);
    }

private:
    QString m_receiver;
    QColor m_color, m_callColor;
    std::optional<SkimmerSpot> m_spot;
};
