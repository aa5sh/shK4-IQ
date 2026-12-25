#pragma once
#include <QHBoxLayout>
#include <QLayout>
#include <QList>
#include <QWidget>
#include <algorithm>

// Puts widgets side by side like QHBoxLayout, and starts another line when the
// window is too narrow for all of them. From an item added with toRight on, a
// line that has room to spare goes to the right.
class FlowLayout final : public QLayout {
public:
    explicit FlowLayout(QWidget *parent, int spacing) : QLayout(parent)
    {
        setContentsMargins(0, 0, 0, 0);
        setSpacing(spacing);
    }
    ~FlowLayout() override { while (auto *i = takeAt(0)) delete i; }

    void add(QWidget *w, bool toRight = false)
    {
        // Mac buttons and menus reach past the room they ask for, which cut off their lower edge.
        w->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        addWidget(w);
        if (toRight) m_right.append(w);
    }
    // One item out of several widgets that stay together.
    static QWidget *group(std::initializer_list<QWidget *> widgets, int spacing)
    {
        auto *w = new QWidget;
        auto *l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(spacing);
        for (QWidget *each : widgets) l->addWidget(each);
        return w;
    }

    void addItem(QLayoutItem *i) override { m_items.append(i); }
    int count() const override { return int(m_items.size()); }
    QLayoutItem *itemAt(int i) const override { return m_items.value(i); }
    QLayoutItem *takeAt(int i) override { return i >= 0 && i < count() ? m_items.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange({0, 0, width, 0}, false); }
    QSize sizeHint() const override
    {
        QSize all;
        for (auto *i : m_items) {
            if (i->isEmpty()) continue;
            all.rwidth() += i->sizeHint().width() + (all.width() ? spacing() : 0);
            all.setHeight(std::max(all.height(), i->sizeHint().height()));
        }
        return all.grownBy(contentsMargins());
    }
    QSize minimumSize() const override
    {
        QSize most;
        for (auto *i : m_items) if (!i->isEmpty()) most = most.expandedTo(i->minimumSize());
        return most.grownBy(contentsMargins());
    }
    void setGeometry(const QRect &r) override
    {
        QLayout::setGeometry(r);
        arrange(r, true);
    }

private:
    int arrange(const QRect &rect, bool place) const
    {
        const QRect r = rect.marginsRemoved(contentsMargins());
        int y = r.y(), used = 0;
        QList<QLayoutItem *> line;
        const auto finish = [&] {
            int height = 0, x = r.x(), spare = r.width() - used;
            for (auto *i : line) height = std::max(height, i->sizeHint().height());
            for (auto *i : line) {
                const int w = std::min(i->sizeHint().width(), r.width());
                if (spare > 0 && i != line.first() && m_right.contains(i->widget())) {
                    x += spare;
                    spare = 0;
                }
                if (place) i->setGeometry({x, y, w, height});
                x += w + spacing();
            }
            y += height;
            line.clear();
            used = 0;
        };
        for (auto *i : m_items) {
            if (i->isEmpty()) continue;
            const int w = std::min(i->sizeHint().width(), r.width());
            if (!line.isEmpty() && used + spacing() + w > r.width()) {
                finish();
                y += 6;
            }
            used += w + (line.isEmpty() ? 0 : spacing());
            line.append(i);
        }
        if (!line.isEmpty()) finish();
        return y - rect.y() + contentsMargins().bottom();
    }

    QList<QLayoutItem *> m_items;
    QList<QWidget *> m_right;
};
