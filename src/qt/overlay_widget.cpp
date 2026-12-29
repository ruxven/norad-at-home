#include "overlay_widget.hpp"
#include "qt_util.hpp"

#include <QFont>
#include <QFontMetricsF>
#include <QPaintEvent>
#include <QPainter>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hud::qt {
namespace {

struct Palette {
    QColor primary, paper, guide, signal, dark, backdrop;
};

Palette makePalette(const Skin& skin, const Config& config) {
    const double factor = std::clamp(config.brightness / 100.0, 0.25, 1.0);
    auto shade = [&](ColorRef color, int alpha = 255) {
        return QColor(int(std::lround(getR(color) * factor)),
                      int(std::lround(getG(color) * factor)),
                      int(std::lround(getB(color) * factor)), alpha);
    };
    Palette p;
    p.primary = shade(skin.colors[Skin::Primary]);
    p.paper = shade(skin.colors[Skin::Paper]);
    p.guide = shade(skin.colors[Skin::Guide], 225);
    p.signal = shade(skin.colors[Skin::Signal]);
    p.dark = toQColor(skin.colors[Skin::Dark]);
    p.backdrop = QColor(p.dark.red(), p.dark.green(), p.dark.blue(), 170);
    return p;
}

QFont makeFont(QPainter& painter, const Skin& skin, Skin::Face face, double logicalPx, bool bold = false) {
    QFont font;
    QStringList families;
    families << toQString(skin.fonts[face]);
    if (face == Skin::Digits || face == Skin::Display) {
        families << QStringLiteral("DejaVu Sans Mono") << QStringLiteral("Monospace");
        font.setStyleHint(QFont::Monospace);
    } else {
        families << QStringLiteral("DejaVu Sans") << QStringLiteral("Sans Serif");
    }
    font.setFamilies(families);
    const qreal dpiY = painter.device() && painter.device()->logicalDpiY() > 0
        ? painter.device()->logicalDpiY() : 96.0;
    font.setPointSizeF(std::max(1.0, logicalPx * 72.0 / dpiY));
    font.setBold(bold);
    return font;
}

QString clockText(const Config& config, Tick utc) {
    const auto shown = config.displayTime(utc);
    QString text = QString::asprintf("%02u:%02u:%02u", unsigned(shown.wHour),
                                     unsigned(shown.wMinute), unsigned(shown.wSecond));
    text += QLatin1Char(' ');
    text += translated(config, config.zoneLabel());
    return text;
}

struct PanelText {
    QString title, headline, unit, caption, legend;
};

PanelText describePanel(const Panel& panel, const Model& model, const Config& config, Tick utc) {
    PanelText out;
    if (panel.focus == Count || panel.focus >= EndMetric) {
        out.title = QStringLiteral("NORAD@home");
        out.headline = translated(config, L"Standby");
        out.caption = translated(config, L"Waiting for readings");
        return out;
    }
    out.title = translated(config, readingName(panel.focus));
    if (extra(panel.focus)) {
        const auto it = model.instruments.find(panel.focus);
        if (it != model.instruments.end()) {
            const auto& instrument = it->second;
            out.headline = toQString(instrument.headline);
            out.unit = toQString(instrument.unit);
            out.caption = toQString(instrument.caption);
            out.legend = toQString(instrument.legend);
            if (out.headline.isEmpty()) out.headline = !out.legend.isEmpty() ? out.legend : out.caption;
            if (out.headline.isEmpty() && !instrument.fields.empty()) {
                out.headline = toQString(instrument.fields.front().value);
                if (out.unit.isEmpty()) out.unit = toQString(instrument.fields.front().unit);
            }
        }
        if (out.headline.isEmpty()) {
            out.headline = translated(config, L"N/A");
            out.caption = translated(config, L"Offline");
        }
        return out;
    }
    const auto& reading = model.sample[panel.focus];
    if (!reading.digits.empty()) {
        out.headline = toQString(reading.digits);
        out.unit = toQString(reading.unit);
        out.caption = toQString(reading.title);
        out.legend = toQString(reading.detail);
        return out;
    }
    const wchar_t* status = nullptr;
    switch (panel.focus) {
    case Aircraft: status = model.air.status(defaultNowMs()); break;
    case Satellites: status = model.satellites.status(utc); break;
    case Marine: status = model.marine.status(defaultNowMs()); break;
    default: break;
    }
    out.headline = status && *status ? translated(config, status) : translated(config, L"N/A");
    out.caption = translated(config, L"Waiting for readings");
    return out;
}

void drawCornerBrackets(QPainter& painter, const QRectF& rect, const QColor& color, double length) {
    painter.save();
    QPen pen(color, 1.5);
    pen.setCapStyle(Qt::SquareCap);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    const qreal l = rect.left(), t = rect.top(), r = rect.right(), b = rect.bottom();
    // Top-left
    painter.drawLine(QPointF(l, t + length), QPointF(l, t));
    painter.drawLine(QPointF(l, t), QPointF(l + length, t));
    // Top-right
    painter.drawLine(QPointF(r - length, t), QPointF(r, t));
    painter.drawLine(QPointF(r, t), QPointF(r, t + length));
    // Bottom-left
    painter.drawLine(QPointF(l, b - length), QPointF(l, b));
    painter.drawLine(QPointF(l, b), QPointF(l + length, b));
    // Bottom-right
    painter.drawLine(QPointF(r - length, b), QPointF(r, b));
    painter.drawLine(QPointF(r, b), QPointF(r, b - length));
    painter.restore();
}

QString stripSummary(const Panel& bar, const Model& model, const Config& config, Tick utc) {
    if (bar.timeBar) {
        return translated(config, config.zoneLabel()) + QLatin1Char(' ') + clockText(config, utc).section(QLatin1Char(' '), 0, 0);
    }
    if (bar.launch && model.strip.visible()) return toQString(model.strip.countdown);
    if (bar.music && model.sample.song.available()) return toQString(model.sample.song.title) + QStringLiteral(" · ") + toQString(model.sample.song.artist);
    auto field = [&](Metric id) -> QString {
        if (id == Count || id >= EndMetric) return {};
        const QString name = translated(config, readingName(id));
        if (id < Count) {
            const auto& r = model.sample[id];
            if (!r.digits.empty()) return name + QStringLiteral("  ") + toQString(r.digits) + QLatin1Char(' ') + toQString(r.unit);
        } else {
            const auto it = model.instruments.find(id);
            if (it != model.instruments.end()) {
                QString value = toQString(!it->second.headline.empty() ? it->second.headline : it->second.legend);
                if (!value.isEmpty()) return name + QStringLiteral("  ") + value;
            }
        }
        return name;
    };
    QString text = field(bar.meter);
    if (text.isEmpty()) text = field(bar.graph);
    if (text.isEmpty()) text = field(bar.auxiliary);
    return text;
}

} // namespace

void paintPanelPlaceholder(QPainter& painter, const QRectF& rect, const Panel& panel,
                           const PlaceholderFrame& frame) {
    if (!frame.model || !frame.config || !frame.skin || rect.width() < 24 || rect.height() < 20) return;
    const Model& model = *frame.model;
    const Config& config = *frame.config;
    const Skin& skin = *frame.skin;
    const Palette palette = makePalette(skin, config);

    painter.save();
    painter.setClipRect(rect);

    const QRectF backdrop = rect.adjusted(1.0, 1.0, -1.0, -1.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(palette.backdrop);
    painter.drawRoundedRect(backdrop, 2.5, 2.5);
    drawCornerBrackets(painter, backdrop.adjusted(1.0, 1.0, -1.0, -1.0), palette.primary, 12.0);

    const qreal x = rect.left() + 9.0;
    const qreal w = rect.width() - 18.0;
    const qreal top = rect.top() + 9.0;
    const qreal bottom = rect.bottom() - 7.0;
    if (w < 16.0 || bottom - top < 12.0) {
        painter.restore();
        return;
    }

    // Header: local time and operating mode.
    painter.setFont(makeFont(painter, skin, Skin::Title, 8.5, true));
    painter.setPen(palette.primary);
    painter.drawText(QPointF(x, top + 8.0), clockText(config, frame.utc));
    const QString modeName = translated(config, modes[int(config.mode)]);
    painter.setPen(palette.guide);
    painter.drawText(QRectF(x + w * 0.45, top, w * 0.55, 11.0),
                     Qt::AlignRight | Qt::AlignBaseline, elided(painter, modeName, w * 0.55));
    painter.setPen(QPen(QColor(palette.primary.red(), palette.primary.green(), palette.primary.blue(), 90), 0.7));
    painter.drawLine(QPointF(x, top + 13.0), QPointF(x + w, top + 13.0));

    const PanelText text = describePanel(panel, model, config, frame.utc);
    qreal cursorY = top + 26.0;

    painter.setFont(makeFont(painter, skin, Skin::Title, 10.0, true));
    painter.setPen(palette.primary);
    painter.drawText(QPointF(x, cursorY), elided(painter, text.title, w));
    cursorY += 6.0;

    // Main readout: shrink the display font until the headline fits.
    const qreal availableForHeadline = std::max(10.0, bottom - cursorY - (panel.details.empty() ? 14.0 : 42.0));
    double headlineSize = std::clamp(rect.height() * 0.30, 15.0, 46.0);
    QFont headlineFont = makeFont(painter, skin, Skin::Digits, headlineSize);
    while (headlineSize > 10.0) {
        headlineFont = makeFont(painter, skin, Skin::Digits, headlineSize);
        if (QFontMetricsF(headlineFont).horizontalAdvance(text.headline) <= w - 2.0) break;
        headlineSize -= 1.5;
    }
    painter.setFont(headlineFont);
    painter.setPen(palette.paper);
    const QFontMetricsF headlineMetrics(headlineFont);
    const qreal headlineBaseline = cursorY + std::min(availableForHeadline, headlineMetrics.height());
    const QString headline = elided(painter, text.headline, w);
    painter.drawText(QPointF(x, headlineBaseline), headline);
    cursorY = headlineBaseline + 13.0;

    if (!text.unit.isEmpty()) {
        painter.setFont(makeFont(painter, skin, Skin::Title, 11.0, true));
        painter.setPen(palette.primary);
        const qreal headlineWidth = headlineMetrics.horizontalAdvance(headline);
        if (x + headlineWidth + 8.0 + 30.0 < x + w) {
            painter.drawText(QPointF(x + headlineWidth + 8.0, headlineBaseline),
                             elided(painter, text.unit, w - headlineWidth - 10.0));
        } else if (cursorY < bottom) {
            painter.drawText(QRectF(x, cursorY - 11.0, w, 11.0), Qt::AlignRight | Qt::AlignBaseline,
                             elided(painter, text.unit, w));
        }
    }

    const QString subtitle = !text.caption.isEmpty()
        ? (text.legend.isEmpty() || text.legend == text.caption
               ? text.caption
               : text.caption + QStringLiteral("  ·  ") + text.legend)
        : text.legend;
    if (!subtitle.isEmpty() && cursorY < bottom) {
        painter.setFont(makeFont(painter, skin, Skin::Body, 8.5));
        painter.setPen(palette.guide);
        painter.drawText(QPointF(x, cursorY + 1.0), elided(painter, subtitle, w));
        cursorY += 13.0;
    }

    // Detail rows (up to four) from Layout/Model reading details.
    if (!panel.details.empty() && cursorY < bottom - 8.0) {
        painter.setFont(makeFont(painter, skin, Skin::Body, 8.5));
        const QFontMetricsF detailMetrics(painter.font());
        const qreal lineHeight = std::max(9.5, detailMetrics.height() + 1.0);
        for (const auto& detail : panel.details) {
            if (cursorY + lineHeight > bottom - 2.0) break;
            const QString label = elided(painter, translated(config, detail.title), w * 0.45);
            QString value = toQString(detail.text(config));
            if (!detail.unit.empty()) value += QLatin1Char(' ') + toQString(detail.unit);
            painter.setPen(palette.guide);
            painter.drawText(QPointF(x, cursorY + lineHeight * 0.8), label);
            painter.setPen(palette.paper);
            painter.drawText(QRectF(x + w * 0.45, cursorY - 1.0, w * 0.55, lineHeight + 2.0),
                             Qt::AlignRight | Qt::AlignBaseline,
                             elided(painter, value, w * 0.55));
            cursorY += lineHeight;
        }
    }

    // Single-panel bottom strips: clock bar and graph/meter readout summary.
    if (const auto* strips = &model.layout.strips; !strips->empty() && panel.focus != Count) {
        // Only draw in single-panel mode (layout has no child panels).
        if (model.layout.panels.empty()) {
            const qreal stripY = std::max(cursorY, bottom - 10.0);
            if (stripY + 10.0 <= bottom + 10.0) {
                painter.setFont(makeFont(painter, skin, Skin::Body, 8.0));
                painter.setPen(palette.signal);
                const QString summary = stripSummary(strips->front(), model, config, frame.utc);
                painter.drawText(QPointF(x, std::min(stripY + 8.0, bottom + 3.0)),
                                 elided(painter, summary, w));
            }
        }
    }

    if (frame.screensaver) {
        painter.setFont(makeFont(painter, skin, Skin::Title, 8.0));
        painter.setPen(palette.guide);
        painter.drawText(QRectF(x, bottom - 14.0, w, 12.0), Qt::AlignRight | Qt::AlignBaseline,
                         elided(painter, toQString(skin.name), w * 0.5));
    }

    painter.restore();
}

void paintPlaceholder(QPainter& painter, const QSizeF& size, const PlaceholderFrame& frame) {
    if (!frame.model || !frame.config || !frame.skin || size.width() <= 0 || size.height() <= 0) return;
    const Model& model = *frame.model;
    const int columns = std::max(1, frame.columns);
    const qreal cellWidth = size.width() / columns;
    const qreal scale = cellWidth / 320.0;
    if (scale <= 0.0) return;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.scale(scale, scale);

    const auto& panels = model.layout.panels;
    if (panels.empty()) {
        const QRectF panelRect(0.0, 0.0, 320.0, size.height() / scale);
        paintPanelPlaceholder(painter, panelRect, model.layout, frame);
    } else {
        const auto& grid = model.layout.grid;
        const double gridPxPerLogical = std::max(1e-6, double(grid.cell) / 320.0);
        const int columnsInGrid = std::max(1, grid.columns);
        const int rows = std::max(1, frame.rows);
        for (size_t i = 0; i < panels.size() && i < size_t(columnsInGrid * rows); ++i) {
            const Point origin = grid.origin(int(i));
            const double x = origin.x / gridPxPerLogical;
            // Grid origins are offset by one 53-unit header strip; the panel
            // body itself starts at bodyTop(row).
            const double y = origin.y / gridPxPerLogical + 53.0;
            const QRectF panelRect(x, std::max(0.0, y), 320.0, 176.0);
            // Do not let placeholder child panels draw bottom strips from the
            // parent layout; grid strips are outside this M2 placeholder.
            paintPanelPlaceholder(painter, panelRect, panels[i], frame);
        }
    }
    painter.restore();
}

OverlayWidget::OverlayWidget(QWidget* parent) : QWidget(parent) {
    // Mirrors the Win32 desktop overlay intent: tool window at the bottom of
    // the stack, never activated, click-through and translucent.
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnBottomHint |
                   Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setWindowTitle(QStringLiteral("NORAD@home"));
    setAccessibleName(QStringLiteral("NORAD@home overlay"));
}

void OverlayWidget::setPlaceholder(const PlaceholderFrame& frame) {
    frame_ = frame;
    hasFrame_ = false;
    update();
}

bool OverlayWidget::renderFrame(const Model& model, const Config& config, Tick utc) {
    frame_.model = &model;
    frame_.config = &config;
    frame_.skin = &config.selectedSkin();
    frame_.utc = utc;
    frame_.columns = std::max(1, model.layout.grid.columns);
    frame_.rows = std::max(1, model.layout.grid.rows);
    frame_.screensaver = false;

    const Grid& grid = model.layout.grid;
    if (grid.cell <= 0 || grid.columns < 1 || grid.rows < 1) return false;
    if (!surface_.resize(grid)) return false;
    surface_.render(model, config);
    const int w = surface_.grid.width();
    const int h = surface_.grid.visibleHeight();
    if (w <= 0 || h <= 0 || !surface_.pixels) return false;

    // Own the presented pixels: Surface keeps a reusable full-grid buffer,
    // while the overlay only exposes the packed/visible rows. Keeping the
    // QImage independent also means a later render cannot race Qt's paint.
    image_ = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    if (image_.isNull()) return false;
    for (int y = 0; y < h; ++y) {
        std::memcpy(image_.scanLine(y), surface_.pixels + size_t(y) * w, size_t(w) * 4);
    }
    hasFrame_ = true;
    update();
    return true;
}

void OverlayWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    if (hasFrame_ && !image_.isNull()) {
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(0, 0, image_);
        return;
    }
    paintPlaceholder(painter, QSizeF(width(), height()), frame_);
}

} // namespace hud::qt
