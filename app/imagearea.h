#pragma once
#include <QEvent>
#include <QPainter>
#include <QRadialGradient>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <algorithm>
#include <limits>
#include "ui.h"

namespace h2d {
// Image coordinates stay on the canvas; only its position in this viewport changes.
// Scrollbar values represent the view offset, independent of the image's bounds.
class ImageArea final : public QScrollArea {
  public:
    explicit ImageArea(QWidget *parent = nullptr) : QScrollArea(parent) {
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFrameShape(QFrame::NoFrame);
        viewport()->setAutoFillBackground(false);
        updateView();
    }
    void setCanvas(QWidget *canvas) {
        const QPointF saved = origin_;
        const QSignalBlocker horizontal(horizontalScrollBar()), vertical(verticalScrollBar());
        QScrollArea::setWidget(canvas);
        origin_ = saved;
        updateView();
    }
    QPointF imageOrigin() const { return origin_; }
    void setImageOrigin(QPointF origin) {
        // Leave headroom for Qt's integer widget geometry arithmetic.
        constexpr double limit = std::numeric_limits<int>::max() / 4;
        origin_ = {std::clamp(origin.x(), -limit, limit), std::clamp(origin.y(), -limit, limit)};
        updateView();
    }
    void centerImage() {
        if (widget())
            setImageOrigin({(viewport()->width() - widget()->width()) / 2.0,
                            (viewport()->height() - widget()->height()) / 2.0});
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = viewport()->rect();
        if (isDarkTheme()) {
            // Vivid deep oceanic aurora canvas backdrop matching the picture-editing icon
            p.fillRect(r, QColor("#081018"));
            QRadialGradient tealBloom(r.width() * 0.78, r.height() * 0.16, std::max(r.width(), r.height()) * 0.72);
            tealBloom.setColorAt(0.0, QColor(20, 184, 166, 98));
            tealBloom.setColorAt(0.42, QColor(6, 182, 212, 42));
            tealBloom.setColorAt(1.0, Qt::transparent);
            p.fillRect(r, tealBloom);

            QRadialGradient violetBloom(r.width() * 0.20, r.height() * 0.84, std::max(r.width(), r.height()) * 0.68);
            violetBloom.setColorAt(0.0, QColor(139, 92, 246, 86));
            violetBloom.setColorAt(0.45, QColor(99, 102, 241, 34));
            violetBloom.setColorAt(1.0, Qt::transparent);
            p.fillRect(r, violetBloom);

            QRadialGradient centerAura(r.width() * 0.50, r.height() * 0.48, std::max(r.width(), r.height()) * 0.45);
            centerAura.setColorAt(0.0, QColor(34, 211, 238, 24));
            centerAura.setColorAt(1.0, Qt::transparent);
            p.fillRect(r, centerAura);

            // Subtle precision studio dot grid
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(165, 226, 248, 26));
            constexpr int step = 28;
            for (int y = step / 2; y < viewport()->height(); y += step)
                for (int x = step / 2; x < viewport()->width(); x += step)
                    p.drawEllipse(QPointF(x, y), 1.0, 1.0);
        } else {
            p.fillRect(r, QColor("#ecf4f8"));
            QRadialGradient frostBloom(r.width() * 0.75, r.height() * 0.18, std::max(r.width(), r.height()) * 0.65);
            frostBloom.setColorAt(0.0, QColor(34, 211, 238, 28));
            frostBloom.setColorAt(1.0, Qt::transparent);
            p.fillRect(r, frostBloom);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(14, 116, 144, 22));
            constexpr int step = 28;
            for (int y = step / 2; y < viewport()->height(); y += step)
                for (int x = step / 2; x < viewport()->width(); x += step)
                    p.drawEllipse(QPointF(x, y), 1.0, 1.0);
        }
    }
    bool event(QEvent *event) override {
        // QScrollArea would restore image-bound ranges here, including after a theme change.
        if (event->type() == QEvent::StyleChange || event->type() == QEvent::LayoutRequest)
            return QAbstractScrollArea::event(event);
        return QScrollArea::event(event);
    }
    bool eventFilter(QObject *object, QEvent *event) override {
        if (object == widget() && event->type() == QEvent::Resize) {
            updateView();
            return false;
        }
        return QScrollArea::eventFilter(object, event);
    }
    void resizeEvent(QResizeEvent *event) override {
        QAbstractScrollArea::resizeEvent(event);
        updateView();
    }
    void scrollContentsBy(int, int) override {
        origin_ = {-double(horizontalScrollBar()->value()), -double(verticalScrollBar()->value())};
        if (widget()) widget()->move(origin_.toPoint());
    }
    bool focusNextPrevChild(bool next) override {
        // Moving keyboard focus must not automatically recenter a freely positioned canvas.
        return QWidget::focusNextPrevChild(next);
    }

  private:
    void updateView() {
        const QSignalBlocker horizontal(horizontalScrollBar()), vertical(verticalScrollBar());
        constexpr int extent = std::numeric_limits<int>::max() / 4;
        horizontalScrollBar()->setRange(-extent, extent);
        verticalScrollBar()->setRange(-extent, extent);
        horizontalScrollBar()->setPageStep(viewport()->width());
        verticalScrollBar()->setPageStep(viewport()->height());
        horizontalScrollBar()->setValue(qRound(-origin_.x()));
        verticalScrollBar()->setValue(qRound(-origin_.y()));
        if (widget()) widget()->move(origin_.toPoint());
    }
    QPointF origin_;
};
} // namespace h2d
