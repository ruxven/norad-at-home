#include "gdiplus_qt.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QPainterPathStroker>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>

namespace Gdiplus {

const Color Color::Black(255, 0, 0, 0);
const Color Color::White(255, 255, 255, 255);
const Color Color::Transparent(0, 0, 0, 0);

namespace {

QString toQString(const wchar_t* text, int length) {
    if (!text) return {};
    if (length < 0) length = int(std::wcslen(text));
    return QString::fromWCharArray(text, length);
}

QFont::Style toQFontStyle(int style) {
    return (style & FontStyleItalic) ? QFont::StyleItalic : QFont::StyleNormal;
}

QString substituteFamily(const QString& requested) {
    // Match the historical Quartz shim's intent: use metrically reasonable
    // local faces for Windows HUD fonts while allowing an installed exact
    // family (including user-provided skin fonts) to win.
    static const std::pair<const wchar_t*, const char*> aliases[] = {
        {L"Segoe UI", "DejaVu Sans"},
        {L"Bahnschrift", "DejaVu Sans Condensed"},
        {L"Consolas", "DejaVu Sans Mono"},
        {L"Lucida Console", "DejaVu Sans Mono"},
        {L"Impact", "DejaVu Sans Condensed"},
        {L"Arial Narrow", "DejaVu Sans Condensed"},
        {L"Yu Gothic UI", "DejaVu Sans"},
        {L"Yu Gothic", "DejaVu Sans"},
        {L"Meiryo", "DejaVu Sans"},
        {L"Malgun Gothic", "DejaVu Sans"},
        {L"Microsoft YaHei UI", "DejaVu Sans"}
    };
    for (const auto& alias : aliases) {
        if (requested.compare(QString::fromWCharArray(alias.first), Qt::CaseInsensitive) == 0) {
            const QString replacement = QString::fromLatin1(alias.second);
            if (QFontDatabase::hasFamily(replacement)) return replacement;
            break;
        }
    }
    return requested;
}

bool noWrap(const StringFormat* format) {
    return format && (format->flags() & StringFormatFlagsNoWrap);
}

Qt::TextElideMode elideMode(const StringFormat* format) {
    if (!format) return Qt::ElideRight;
    return format->trimming() == StringTrimmingWord ||
           format->trimming() == StringTrimmingEllipsisWord ? Qt::ElideRight : Qt::ElideRight;
}

qreal lineHeight(const QFontMetricsF& metrics) {
    return std::max<qreal>(1.0, metrics.height());
}

// GDI+ GenericTypographic uses a tighter line box than Qt's default text
// layout. The actual baseline advances still come from QFontMetrics so custom
// faces and CJK fallback remain faithful to the selected font.
qreal typographicHeight(const QFontMetricsF& metrics, const StringFormat* format) {
    if (format && (format->flags() & StringFormatFlagsLineLimit))
        return std::max<qreal>(1.0, metrics.ascent() + metrics.descent());
    return lineHeight(metrics);
}

struct TextLine {
    QString text;
    qreal width = 0;
};

std::vector<TextLine> layoutText(const QString& text, const QFontMetricsF& metrics,
                                 const StringFormat* format, qreal width,
                                 bool wrapping) {
    std::vector<TextLine> lines;
    if (text.isEmpty()) return lines;
    const bool single = !wrapping || noWrap(format) || width <= 0;
    if (single) {
        QString line = text;
        line.replace(QLatin1Char('\n'), QLatin1Char(' '));
        line.replace(QLatin1Char('\r'), QString());
        if (width > 0 && format && format->trimming() != StringTrimmingNone)
            line = metrics.elidedText(line, elideMode(format), width);
        lines.push_back({line, metrics.horizontalAdvance(line)});
        return lines;
    }

    const QStringList paragraphs = text.split(QLatin1Char('\n'));
    for (QString paragraph : paragraphs) {
        paragraph.remove(QLatin1Char('\r'));
        if (paragraph.isEmpty()) {
            lines.push_back({QString(), 0});
            continue;
        }
        QString current;
        qreal currentWidth = 0;
        int start = 0;
        while (start < paragraph.size()) {
            const int paragraphStart = start;
            int end = start;
            while (end < paragraph.size() && paragraph.at(end).isSpace()) ++end;
            const int wordStart = end;
            while (end < paragraph.size() && !paragraph.at(end).isSpace()) ++end;
            const int wordEnd = end;
            while (end < paragraph.size() && paragraph.at(end).isSpace()) ++end;
            // Always advance past the consumed run so whitespace-only tails
            // cannot spin this loop forever.
            if (wordStart == wordEnd) {
                if (!current.isEmpty()) { lines.push_back({current, currentWidth}); current.clear(); currentWidth = 0; }
                if (end <= paragraphStart) break;
                start = end;
                continue;
            }
            start = end;
            const QString word = paragraph.mid(wordStart, wordEnd - wordStart);
            const QString spaces = paragraph.mid(wordEnd, end - wordEnd);
            const qreal wordWidth = metrics.horizontalAdvance(word);
            const qreal spaceWidth = metrics.horizontalAdvance(spaces);
            const qreal candidate = current.isEmpty() ? wordWidth : currentWidth + spaceWidth + wordWidth;
            if (current.isEmpty() && wordWidth > width) {
                int pieceStart = 0;
                for (int i = 1; i <= word.size(); ++i) {
                    const QString piece = word.left(i);
                    if (i > pieceStart + 1 && metrics.horizontalAdvance(piece) > width) {
                        const QString fit = word.mid(pieceStart, i - pieceStart - 1);
                        lines.push_back({fit, metrics.horizontalAdvance(fit)});
                        pieceStart = i - 1;
                    }
                }
                current = word.mid(pieceStart);
                currentWidth = metrics.horizontalAdvance(current);
            } else if (!current.isEmpty() && candidate > width) {
                lines.push_back({current, currentWidth});
                current = word;
                currentWidth = wordWidth;
            } else {
                if (!current.isEmpty()) current += QLatin1Char(' ');
                current += word;
                currentWidth = current.isEmpty() ? 0 : metrics.horizontalAdvance(current);
            }
        }
        if (!current.isEmpty()) lines.push_back({current, currentWidth});
    }
    if (lines.empty()) lines.push_back({QString(), 0});
    return lines;
}

} // namespace

Font::Font(const wchar_t* familyName, REAL size, int fontStyle, Unit)
    : family_(familyName ? familyName : L"") {
    const QString requested = QString::fromWCharArray(family_.c_str());
    const QString effective = substituteFamily(requested);
    font_ = QFont(effective);
    font_.setStyle(toQFontStyle(fontStyle));
    font_.setBold((fontStyle & FontStyleBold) != 0);
    font_.setItalic((fontStyle & FontStyleItalic) != 0);
    font_.setUnderline((fontStyle & FontStyleUnderline) != 0);
    font_.setStrikeOut((fontStyle & FontStyleStrikeout) != 0);
    font_.setPixelSize(std::max(1, int(std::lround(size))));
    font_.setStyleStrategy(QFont::PreferAntialias);
    if (QGuiApplication::instance() && !QFontDatabase::hasFamily(effective) && !QFontDatabase::hasFamily(requested))
        status_ = FontFamilyNotFound;
}

REAL Font::GetHeight(const Graphics*) const {
    return REAL(QFontMetricsF(font_).height());
}

const StringFormat* StringFormat::GenericDefault() {
    static const StringFormat format;
    return &format;
}
const StringFormat* StringFormat::GenericTypographic() {
    static const StringFormat format;
    return &format;
}

void Pen::SetLineCap(LineCap start, LineCap end, DashCap dash) {
    startCap_ = start;
    endCap_ = end;
    dashCap_ = dash;
}

QPen Pen::qtPen() const {
    QColor color = color_.toQColor();
    QPen pen(color, std::max<qreal>(0.01, width_));
    pen.setCapStyle(startCap_ == LineCapRound || endCap_ == LineCapRound ? Qt::RoundCap
                    : startCap_ == LineCapSquare || endCap_ == LineCapSquare ? Qt::SquareCap : Qt::FlatCap);
    pen.setJoinStyle(join_ == LineJoinRound ? Qt::RoundJoin : join_ == LineJoinBevel ? Qt::BevelJoin : Qt::MiterJoin);
    if (dash_ == DashStyleDash)
        pen.setDashPattern({3.0, 2.0});
    else if (dash_ == DashStyleDot)
        pen.setDashPattern({1.0, 2.0});
    else if (dash_ == DashStyleDashDot)
        pen.setDashPattern({3.0, 2.0, 1.0, 2.0});
    else if (dash_ == DashStyleDashDotDot)
        pen.setDashPattern({3.0, 2.0, 1.0, 2.0, 1.0, 2.0});
    if (dash_ != DashStyleSolid && dashCap_ == DashCapRound)
        pen.setCapStyle(Qt::RoundCap);
    return pen;
}

LinearGradientBrush::LinearGradientBrush(const PointF& a, const PointF& b, const Color& first, const Color& last)
    : a_(a), b_(b), first_(first), last_(last) {
    Color colors[2] = {first, last};
    REAL positions[2] = {0.f, 1.f};
    SetInterpolationColors(colors, positions, 2);
}

LinearGradientBrush::LinearGradientBrush(const RectF& rect, const Color& first, const Color& last, int)
    : LinearGradientBrush(PointF(rect.X, rect.Y), PointF(rect.X, rect.GetBottom()), first, last) {}

void LinearGradientBrush::SetInterpolationColors(const Color* colors, const REAL* positions, int count) {
    if (!colors || count <= 0) return;
    stops_.clear();
    stops_.reserve(size_t(count));
    for (int i = 0; i < count; ++i) {
        const qreal pos = positions ? std::clamp<qreal>(positions[i], 0.0, 1.0)
                                    : qreal(i) / std::max(1, count - 1);
        stops_.push_back({pos, colors[i].toQColor()});
    }
    if (!stops_.empty()) {
        first_ = Color(stops_.front().second.alpha(), stops_.front().second.red(),
                       stops_.front().second.green(), stops_.front().second.blue());
        last_ = Color(stops_.back().second.alpha(), stops_.back().second.red(),
                      stops_.back().second.green(), stops_.back().second.blue());
    }
}

QBrush LinearGradientBrush::qtBrush(const QRectF&) const {
    QLinearGradient gradient(QPointF(a_.X, a_.Y), QPointF(b_.X, b_.Y));
    if (stops_.empty()) {
        gradient.setColorAt(0, first_.toQColor());
        gradient.setColorAt(1, last_.toQColor());
    } else {
        for (const auto& stop : stops_) gradient.setColorAt(stop.first, stop.second);
    }
    return QBrush(gradient);
}

Bitmap::Bitmap(int width, int height, PixelFormat format)
    : width_(std::max(0, width)), height_(std::max(0, height)), stride_(width_ * 4) {
    QImage::Format qtFormat = format == PixelFormat32bppRGB ? QImage::Format_RGB32
                            : format == PixelFormat32bppPARGB ? QImage::Format_ARGB32_Premultiplied
                                                              : QImage::Format_ARGB32;
    image_ = QImage(width_, height_, qtFormat);
    if (image_.isNull()) status_ = OutOfMemory;
    else image_.fill(Qt::transparent);
}

Bitmap::Bitmap(int width, int height, int stride, PixelFormat format, BYTE* bytes)
    : width_(std::max(0, width)), height_(std::max(0, height)), stride_(stride), ownsPixels_(false) {
    if (!bytes || width_ <= 0 || height_ <= 0) {
        status_ = InvalidParameter;
        return;
    }
    const QImage::Format qtFormat = format == PixelFormat32bppRGB ? QImage::Format_RGB32
                                  : format == PixelFormat32bppPARGB ? QImage::Format_ARGB32_Premultiplied
                                                                    : QImage::Format_ARGB32;
    image_ = QImage(reinterpret_cast<uchar*>(bytes), width_, height_, stride, qtFormat);
    if (image_.isNull()) status_ = InvalidParameter;
}

Bitmap::Bitmap(int width, int height, int stride, PixelFormat format, const BYTE* bytes)
    : Bitmap(width, height, stride, format, const_cast<BYTE*>(bytes)) {}

Bitmap::Bitmap(const wchar_t* path) {
    if (!path) { status_ = InvalidParameter; return; }
    if (!image_.load(QString::fromWCharArray(path))) status_ = GenericError;
    width_ = image_.width();
    height_ = image_.height();
    stride_ = int(image_.bytesPerLine());
}

const std::uint32_t* Bitmap::data() const {
    return image_.isNull() ? nullptr : reinterpret_cast<const std::uint32_t*>(image_.constBits());
}

std::uint32_t* Bitmap::data() {
    return image_.isNull() ? nullptr : reinterpret_cast<std::uint32_t*>(image_.bits());
}

Status Bitmap::Save(const wchar_t* path) const {
    if (!path || image_.isNull()) return InvalidParameter;
    return image_.save(QString::fromWCharArray(path)) ? Ok : GenericError;
}

void GraphicsPath::StartFigure() {
    figureOpen_ = false;
}

void GraphicsPath::CloseFigure() {
    if (!path_.isEmpty()) path_.closeSubpath();
    figureOpen_ = false;
}

void GraphicsPath::Reset() {
    path_ = QPainterPath();
    figureOpen_ = false;
    figureStart_ = {};
}

void GraphicsPath::AddLine(const PointF& a, const PointF& b) {
    if (!figureOpen_ || path_.isEmpty()) {
        path_.moveTo(a.X, a.Y);
        figureStart_ = QPointF(a.X, a.Y);
        figureOpen_ = true;
    }
    path_.lineTo(b.X, b.Y);
}

void GraphicsPath::AddLines(const PointF* points, int count) {
    if (!points || count <= 0) return;
    if (!figureOpen_ || path_.isEmpty()) {
        path_.moveTo(points[0].X, points[0].Y);
        figureStart_ = QPointF(points[0].X, points[0].Y);
        figureOpen_ = true;
    }
    for (int i = 1; i < count; ++i) path_.lineTo(points[i].X, points[i].Y);
}

void GraphicsPath::AddPolygon(const PointF* points, int count) {
    if (!points || count < 2) return;
    StartFigure();
    path_.moveTo(points[0].X, points[0].Y);
    figureStart_ = QPointF(points[0].X, points[0].Y);
    for (int i = 1; i < count; ++i) path_.lineTo(points[i].X, points[i].Y);
    path_.closeSubpath();
    figureOpen_ = false;
}

void GraphicsPath::AddRectangle(const RectF& rect) {
    path_.addRect(QRectF(rect.X, rect.Y, rect.Width, rect.Height));
    figureOpen_ = false;
}

void GraphicsPath::AddEllipse(REAL x, REAL y, REAL w, REAL h) {
    path_.addEllipse(QRectF(x, y, w, h));
    figureOpen_ = false;
}

void GraphicsPath::AddArc(REAL x, REAL y, REAL w, REAL h, REAL startAngle, REAL sweepAngle) {
    if (w <= 0 || h <= 0 || sweepAngle == 0) return;
    QPainterPath arc;
    // QPainterPath angles are counter-clockwise; GDI+ sweeps clockwise.
    arc.arcMoveTo(QRectF(x, y, w, h), -startAngle);
    arc.arcTo(QRectF(x, y, w, h), -startAngle, -sweepAngle);
    if (!figureOpen_ || path_.isEmpty()) {
        figureStart_ = arc.currentPosition();
        figureOpen_ = true;
    } else if (arc.elementCount() > 0) {
        const QPointF p = arc.elementAt(0);
        path_.lineTo(p);
    }
    path_.connectPath(arc);
}

void GraphicsPath::AddBezier(const PointF& p1, const PointF& p2, const PointF& p3, const PointF& p4) {
    if (!figureOpen_ || path_.isEmpty()) {
        path_.moveTo(p1.X, p1.Y);
        figureStart_ = QPointF(p1.X, p1.Y);
        figureOpen_ = true;
    }
    path_.cubicTo(p2.X, p2.Y, p3.X, p3.Y, p4.X, p4.Y);
}

void GraphicsPath::AddBeziers(const PointF* points, int count) {
    if (!points || count < 4) return;
    int i = 0;
    if (count % 3 == 1) { AddBezier(points[0], points[1], points[2], points[3]); i = 3; }
    for (; i + 3 < count; i += 3) AddBezier(points[i], points[i + 1], points[i + 2], points[i + 3]);
}

void GraphicsPath::AddCurve(const PointF* points, int count) {
    if (!points || count < 2) return;
    if (count == 2) { AddLine(points[0], points[1]); return; }
    if (!figureOpen_ || path_.isEmpty()) {
        path_.moveTo(points[0].X, points[0].Y);
        figureStart_ = QPointF(points[0].X, points[0].Y);
        figureOpen_ = true;
    }
    // Catmull-Rom spline converted to cubic Beziers, close enough to GDI+'s
    // default tension for the decorative curves used by the HUD.
    for (int i = 0; i + 1 < count; ++i) {
        const PointF p0 = points[i ? i - 1 : 0];
        const PointF p1 = points[i];
        const PointF p2 = points[i + 1];
        const PointF p3 = points[std::min(i + 2, count - 1)];
        path_.cubicTo(p1.X + (p2.X - p0.X) / 6.f, p1.Y + (p2.Y - p0.Y) / 6.f,
                      p2.X - (p3.X - p1.X) / 6.f, p2.Y - (p3.Y - p1.Y) / 6.f,
                      p2.X, p2.Y);
    }
}

void GraphicsPath::AddClosedCurve(const PointF* points, int count) {
    if (!points || count < 2) return;
    std::vector<PointF> loop(points, points + count);
    if (count > 2) {
        loop.insert(loop.end(), points, points + std::min(count, 3));
        AddCurve(loop.data(), int(loop.size()));
        // Trim the helper tail; closing joins the actual final point.
        QPainterPath trimmed;
        const int elements = path_.elementCount();
        const int keep = std::max(0, elements - 9);
        for (int i = 0; i < keep; ++i) {
            const QPainterPath::Element e = path_.elementAt(i);
            if (e.type == QPainterPath::MoveToElement) trimmed.moveTo(e.x, e.y);
            else if (e.type == QPainterPath::LineToElement) trimmed.lineTo(e.x, e.y);
            else if (e.type == QPainterPath::CurveToElement) {
                const auto c1 = path_.elementAt(i + 1);
                const auto c2 = path_.elementAt(i + 2);
                trimmed.cubicTo(e.x, e.y, c1.x, c1.y, c2.x, c2.y);
                i += 2;
            }
        }
        path_ = trimmed;
    }
    CloseFigure();
}

void GraphicsPath::AddPath(const GraphicsPath& other, bool connect) {
    if (connect && figureOpen_ && !other.path_.isEmpty()) {
        const QPainterPath::Element e = other.path_.elementAt(0);
        path_.lineTo(e.x, e.y);
    }
    path_.addPath(other.path_);
}

Status GraphicsPath::AddString(const wchar_t* text, int length, const FontFamily* family,
                                int style, REAL emSize, const PointF& origin, const StringFormat* format) {
    return AddString(text, length, family, style, emSize, RectF(origin.X, origin.Y, 0, 0), format);
}

Status GraphicsPath::AddString(const wchar_t* text, int length, const FontFamily* family,
                                int style, REAL emSize, const RectF& layout, const StringFormat*) {
    if (!text || !family) return InvalidParameter;
    Font font(family->name().c_str(), emSize, style, UnitPixel);
    if (font.GetLastStatus() != Ok) return FontFamilyNotFound;
    const QString value = toQString(text, length);
    QPainterPath glyph;
    const QFontMetricsF metrics(font.qtFont());
    const qreal baseline = layout.Y + (layout.Height > 0 ? (layout.Height - metrics.height()) * .5 + metrics.ascent() : 0);
    qreal x = layout.X;
    if (layout.Width > 0) {
        const qreal textWidth = metrics.horizontalAdvance(value);
        x += (layout.Width - textWidth) * .5;
    }
    glyph.addText(x, baseline, font.qtFont(), value);
    glyph.setFillRule(fillMode_ == FillModeWinding ? Qt::WindingFill : Qt::OddEvenFill);
    if (!figureOpen_ || path_.isEmpty()) figureStart_ = QPointF(glyph.currentPosition());
    path_.addPath(glyph);
    figureOpen_ = false;
    return Ok;
}

Status GraphicsPath::GetBounds(RectF* bounds) const {
    if (!bounds) return InvalidParameter;
    const QRectF box = path_.boundingRect();
    *bounds = RectF(float(box.x()), float(box.y()), float(box.width()), float(box.height()));
    return Ok;
}

int GraphicsPath::GetPointCount() const {
    return path_.elementCount();
}

void GraphicsPath::Transform(const Matrix* matrix) {
    if (!matrix) return;
    path_ = matrix->qt().map(path_);
}

Graphics::Graphics(Image* image) {
    if (!image || image->qtImage().isNull()) {
        status_ = InvalidParameter;
        return;
    }
    QImage& target = image->qtImage();
    painter_ = std::make_unique<QPainter>(&target);
    if (!painter_->isActive()) {
        status_ = GenericError;
        painter_.reset();
        return;
    }
    painter_->setRenderHint(QPainter::Antialiasing, true);
    painter_->setRenderHint(QPainter::TextAntialiasing, true);
    painter_->setRenderHint(QPainter::SmoothPixmapTransform, false);
    logicalToDevice_ = painter_->transform();
}

Graphics::~Graphics() {
    if (painter_ && painter_->isActive()) painter_->end();
}

int Graphics::Save() {
    if (!painter_) return 0;
    painter_->save();
    return ++saveDepth_;
}

void Graphics::Restore(int state) {
    if (!painter_ || state <= 0) return;
    while (saveDepth_ >= state && saveDepth_ > 0) {
        painter_->restore();
        --saveDepth_;
    }
    logicalToDevice_ = painter_->transform();
}

void Graphics::ResetTransform() {
    if (!painter_) return;
    painter_->resetTransform();
    logicalToDevice_.reset();
}

void Graphics::TranslateTransform(REAL x, REAL y, MatrixOrder) {
    if (!painter_) return;
    painter_->translate(x, y);
    logicalToDevice_ = painter_->transform();
}

void Graphics::ScaleTransform(REAL x, REAL y, MatrixOrder) {
    if (!painter_) return;
    painter_->scale(x, y);
    logicalToDevice_ = painter_->transform();
}

void Graphics::RotateTransform(REAL angle, MatrixOrder) {
    if (!painter_) return;
    painter_->rotate(angle);
    logicalToDevice_ = painter_->transform();
}

void Graphics::MultiplyTransform(const Matrix* matrix, MatrixOrder order) {
    if (!painter_ || !matrix) return;
    painter_->setTransform(matrix->qt(), order == MatrixOrderAppend);
    logicalToDevice_ = painter_->transform();
}

Status Graphics::GetTransform(Matrix* matrix) const {
    if (!matrix) return InvalidParameter;
    *matrix = Matrix(logicalToDevice_);
    return Ok;
}

Status Graphics::TransformPoints(CoordinateSpace dest, CoordinateSpace source, PointF* points, int count) {
    if (!points || count < 0 || !painter_) return InvalidParameter;
    if (dest == source) return Ok;
    QTransform worldToDevice = painter_->transform();
    QTransform deviceToWorld = worldToDevice.inverted();
    auto convert = [&](const QPointF& p, CoordinateSpace from, CoordinateSpace to) {
        QPointF out = p;
        if (from == CoordinateSpaceWorld && to != CoordinateSpaceWorld) out = worldToDevice.map(out);
        else if (from != CoordinateSpaceWorld && to == CoordinateSpaceWorld) out = deviceToWorld.map(out);
        return out;
    };
    for (int i = 0; i < count; ++i) {
        const QPointF p = convert(QPointF(points[i].X, points[i].Y), source, dest);
        points[i] = PointF(float(p.x()), float(p.y()));
    }
    return Ok;
}

void Graphics::SetPageUnit(Unit) {
    // The shared HUD always uses UnitPixel; scaling is expressed in the world
    // transform (Surface::render) and must not be applied twice.
}

void Graphics::SetSmoothingMode(SmoothingMode mode) {
    if (!painter_) return;
    painter_->setRenderHint(QPainter::Antialiasing, mode != SmoothingModeNone);
}

void Graphics::SetTextRenderingHint(TextRenderingHint hint) {
    if (!painter_) return;
    painter_->setRenderHint(QPainter::TextAntialiasing,
                            hint != TextRenderingHintSingleBpp && hint != TextRenderingHintSingleBppGridFit);
}

void Graphics::SetInterpolationMode(InterpolationMode mode) {
    if (!painter_) return;
    painter_->setRenderHint(QPainter::SmoothPixmapTransform,
                            mode == InterpolationModeHighQuality || mode == InterpolationModeHighQualityBilinear ||
                            mode == InterpolationModeHighQualityBicubic || mode == InterpolationModeBicubic);
}

void Graphics::SetPixelOffsetMode(PixelOffsetMode mode) {
    pixelOffsetHalf_ = mode == PixelOffsetModeHalf || mode == PixelOffsetModeHighQuality;
}

void Graphics::SetCompositingMode(CompositingMode mode) {
    if (!painter_) return;
    painter_->setCompositionMode(mode == CompositingModeSourceCopy ? QPainter::CompositionMode_Source
                                                                  : QPainter::CompositionMode_SourceOver);
}

void Graphics::SetCompositingQuality(CompositingQuality) {}

void Graphics::SetClip(const RectF& rect, CombineMode mode) {
    if (!painter_) return;
    const QRectF qrect(rect.X, rect.Y, rect.Width, rect.Height);
    if (mode == CombineModeReplace) painter_->setClipRect(qrect, Qt::ReplaceClip);
    else if (mode == CombineModeIntersect) painter_->setClipRect(qrect, Qt::IntersectClip);
    else if (mode == CombineModeExclude) {
        QPainterPath path;
        path.addRect(QRectF(-1e6, -1e6, 2e6, 2e6));
        QPainterPath hole;
        hole.addRect(qrect);
        path = path.subtracted(hole);
        painter_->setClipPath(path, Qt::IntersectClip);
    }
}

void Graphics::SetClip(const GraphicsPath* path, CombineMode mode) {
    if (!painter_ || !path) return;
    QPainterPath clip = path->qtPath();
    clip.setFillRule(path->GetFillMode() == FillModeWinding ? Qt::WindingFill : Qt::OddEvenFill);
    if (mode == CombineModeReplace) painter_->setClipPath(clip, Qt::ReplaceClip);
    else if (mode == CombineModeIntersect) painter_->setClipPath(clip, Qt::IntersectClip);
}

void Graphics::ResetClip() {
    if (painter_) painter_->setClipping(false);
}

void Graphics::ExcludeClip(const RectF& rect) {
    SetClip(rect, CombineModeExclude);
}

Status Graphics::GetVisibleClipBounds(RectF* bounds) const {
    if (!bounds || !painter_) return InvalidParameter;
    const QRectF rect = painter_->clipBoundingRect();
    *bounds = RectF(float(rect.x()), float(rect.y()), float(rect.width()), float(rect.height()));
    return Ok;
}

void Graphics::Clear(const Color& color) {
    if (!painter_) return;
    painter_->save();
    painter_->resetTransform();
    painter_->setClipRect(QRectF(0, 0, painter_->device()->width(), painter_->device()->height()), Qt::ReplaceClip);
    painter_->setCompositionMode(QPainter::CompositionMode_Source);
    painter_->fillRect(QRectF(0, 0, painter_->device()->width(), painter_->device()->height()), color.toQColor());
    painter_->restore();
}

void Graphics::Flush(FlushIntention) {
    // QPainter writes directly into the QImage; there is no deferred command
    // queue to flush.
}

void Graphics::DrawLine(const Pen* pen, REAL x1, REAL y1, REAL x2, REAL y2) {
    if (!painter_ || !pen) return;
    QPainterPath path;
    path.moveTo(x1, y1);
    path.lineTo(x2, y2);
    painter_->strokePath(path, pen->qtPen());
}

void Graphics::DrawLines(const Pen* pen, const PointF* points, int count) {
    if (!painter_ || !pen || !points || count < 2) return;
    QPainterPath path;
    path.moveTo(points[0].X, points[0].Y);
    for (int i = 1; i < count; ++i) path.lineTo(points[i].X, points[i].Y);
    painter_->strokePath(path, pen->qtPen());
}

void Graphics::DrawRectangle(const Pen* pen, const RectF& rect) {
    if (!painter_ || !pen) return;
    QPainterPath path;
    path.addRect(QRectF(rect.X, rect.Y, rect.Width, rect.Height));
    painter_->strokePath(path, pen->qtPen());
}

void Graphics::DrawPolygon(const Pen* pen, const PointF* points, int count) {
    if (!painter_ || !pen || !points || count < 2) return;
    QPolygonF polygon;
    polygon.reserve(count);
    for (int i = 0; i < count; ++i) polygon.push_back(QPointF(points[i].X, points[i].Y));
    polygon.push_back(QPointF(points[0].X, points[0].Y));
    painter_->setPen(pen->qtPen());
    painter_->setBrush(Qt::NoBrush);
    painter_->drawPolyline(polygon);
}

void Graphics::DrawEllipse(const Pen* pen, REAL x, REAL y, REAL w, REAL h) {
    if (!painter_ || !pen) return;
    painter_->setPen(pen->qtPen());
    painter_->setBrush(Qt::NoBrush);
    painter_->drawEllipse(QRectF(x, y, w, h));
}

void Graphics::DrawArc(const Pen* pen, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep) {
    GraphicsPath path;
    path.AddArc(x, y, w, h, start, sweep);
    DrawPath(pen, &path);
}

void Graphics::DrawBezier(const Pen* pen, const PointF& p1, const PointF& p2, const PointF& p3, const PointF& p4) {
    if (!painter_ || !pen) return;
    QPainterPath path;
    path.moveTo(p1.X, p1.Y);
    path.cubicTo(p2.X, p2.Y, p3.X, p3.Y, p4.X, p4.Y);
    painter_->strokePath(path, pen->qtPen());
}

void Graphics::DrawPath(const Pen* pen, const GraphicsPath* path) {
    if (!painter_ || !pen || !path) return;
    painter_->strokePath(path->qtPath(), pen->qtPen());
}

void Graphics::DrawPie(const Pen* pen, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep) {
    GraphicsPath path;
    path.AddArc(x, y, w, h, start, sweep);
    path.AddLine(PointF(path.qtPath().currentPosition().x(), path.qtPath().currentPosition().y()),
                 PointF(x + w * .5f, y + h * .5f));
    path.CloseFigure();
    DrawPath(pen, &path);
}

void Graphics::FillRectangle(const Brush* brush, REAL x, REAL y, REAL w, REAL h) {
    if (!painter_ || !brush) return;
    const QRectF rect(x, y, w, h);
    painter_->fillRect(rect, brush->qtBrush(rect));
}

void Graphics::FillPolygon(const Brush* brush, const PointF* points, int count, FillMode mode) {
    if (!painter_ || !brush || !points || count < 2) return;
    QPolygonF polygon;
    polygon.reserve(count);
    for (int i = 0; i < count; ++i) polygon.push_back(QPointF(points[i].X, points[i].Y));
    QPainterPath path;
    path.addPolygon(polygon);
    path.closeSubpath();
    path.setFillRule(mode == FillModeWinding ? Qt::WindingFill : Qt::OddEvenFill);
    painter_->fillPath(path, brush->qtBrush(path.boundingRect()));
}

void Graphics::FillEllipse(const Brush* brush, REAL x, REAL y, REAL w, REAL h) {
    if (!painter_ || !brush) return;
    const QRectF rect(x, y, w, h);
    painter_->setPen(Qt::NoPen);
    painter_->setBrush(brush->qtBrush(rect));
    painter_->drawEllipse(rect);
}

void Graphics::FillPath(const Brush* brush, const GraphicsPath* path) {
    if (!painter_ || !brush || !path) return;
    painter_->fillPath(path->qtPath(), brush->qtBrush(path->qtPath().boundingRect()));
}

void Graphics::FillPie(const Brush* brush, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep) {
    if (!painter_ || !brush) return;
    QPainterPath path;
    path.moveTo(x + w * .5f, y + h * .5f);
    path.arcTo(QRectF(x, y, w, h), -start, -sweep);
    path.closeSubpath();
    painter_->fillPath(path, brush->qtBrush(path.boundingRect()));
}

void Graphics::DrawImage(Image* image, const RectF& dest) {
    if (!image) return;
    DrawImage(image, dest, 0, 0, REAL(image->GetWidth()), REAL(image->GetHeight()), UnitPixel, nullptr);
}

void Graphics::DrawImage(Image* image, const RectF& dest, REAL srcX, REAL srcY, REAL srcW, REAL srcH,
                         Unit, ImageAttributes*) {
    if (!painter_ || !image || image->qtImage().isNull() || srcW <= 0 || srcH <= 0) return;
    const QRectF source(srcX, srcY, srcW, srcH);
    painter_->drawImage(QRectF(dest.X, dest.Y, dest.Width, dest.Height),
                        image->qtImage(), source);
}

Status Graphics::MeasureString(const wchar_t* text, int length, const Font* font, const PointF&,
                               const StringFormat* format, RectF* bounds) {
    return MeasureString(text, length, font, RectF(0, 0, 0, 0), format, bounds);
}

Status Graphics::MeasureString(const wchar_t* text, int length, const Font* font, const RectF& layout,
                               const StringFormat* format, RectF* bounds) {
    if (!bounds || !font) return InvalidParameter;
    const QFontMetricsF metrics(font->qtFont());
    const QString value = toQString(text, length);
    const bool wrap = layout.Width > 0 && !noWrap(format);
    const auto lines = layoutText(value, metrics, format, layout.Width, wrap);
    qreal width = 0;
    for (const auto& line : lines) width = std::max(width, line.width);
    if (layout.Width > 0) width = std::min<qreal>(width, layout.Width);
    const qreal lineAdvance = typographicHeight(metrics, format);
    qreal height = lineAdvance * std::max<size_t>(1, lines.size());
    if (format && (format->flags() & StringFormatFlagsLineLimit) && layout.Height > 0)
        height = std::min(height, std::floor(layout.Height / lineAdvance) * lineAdvance);
    *bounds = RectF(layout.X, layout.Y, float(width), float(height));
    return Ok;
}

void Graphics::DrawString(const wchar_t* text, int length, const Font* font, const PointF& origin,
                          const StringFormat* format, const Brush* brush) {
    if (!painter_ || !font || !brush) return;
    const QFontMetricsF metrics(font->qtFont());
    const QString value = toQString(text, length);
    const bool wrap = false;
    const auto lines = layoutText(value, metrics, format, 0, wrap);
    qreal width = 0;
    for (const auto& line : lines) width = std::max(width, line.width);
    const qreal height = typographicHeight(metrics, format);
    qreal x = origin.X;
    qreal y = origin.Y;
    if (format) {
        if (format->alignment() == StringAlignmentCenter) x -= width * .5;
        else if (format->alignment() == StringAlignmentFar) x -= width;
        if (format->lineAlignment() == StringAlignmentCenter) y -= height * .5;
        else if (format->lineAlignment() == StringAlignmentFar) y -= height;
    }
    painter_->setFont(font->qtFont());
    painter_->setPen(QPen(brush->color().toQColor()));
    painter_->setBrush(Qt::NoBrush);
    for (size_t i = 0; i < lines.size(); ++i) {
        const TextLine& line = lines[i];
        qreal lineX = x;
        if (format) {
            if (format->alignment() == StringAlignmentCenter) lineX += (width - line.width) * .5;
            else if (format->alignment() == StringAlignmentFar) lineX += width - line.width;
        }
        const qreal baseline = y + (height - metrics.ascent() - metrics.descent()) * .5 + metrics.ascent();
        painter_->drawText(QPointF(lineX, baseline), line.text);
        y += height;
    }
}

void Graphics::DrawString(const wchar_t* text, int length, const Font* font, const RectF& layout,
                          const StringFormat* format, const Brush* brush) {
    if (!painter_ || !font || !brush) return;
    const QFontMetricsF metrics(font->qtFont());
    const QString value = toQString(text, length);
    const bool wrap = layout.Width > 0 && !noWrap(format);
    auto lines = layoutText(value, metrics, format, layout.Width, wrap);
    const qreal lineAdvance = typographicHeight(metrics, format);
    if (format && (format->flags() & StringFormatFlagsLineLimit) && layout.Height > 0) {
        const int maxLines = std::max(0, int(std::floor(layout.Height / lineAdvance)));
        if (int(lines.size()) > maxLines) lines.resize(size_t(maxLines));
    }
    const qreal blockHeight = lineAdvance * lines.size();
    qreal y = layout.Y;
    if (format) {
        if (format->lineAlignment() == StringAlignmentCenter) y += (layout.Height - blockHeight) * .5;
        else if (format->lineAlignment() == StringAlignmentFar) y += layout.Height - blockHeight;
    }
    painter_->setFont(font->qtFont());
    painter_->setPen(QPen(brush->color().toQColor()));
    painter_->setBrush(Qt::NoBrush);
    for (const auto& line : lines) {
        qreal x = layout.X;
        if (format) {
            if (format->alignment() == StringAlignmentCenter) x += (layout.Width - line.width) * .5;
            else if (format->alignment() == StringAlignmentFar) x += layout.Width - line.width;
        }
        const qreal baseline = y + (lineAdvance - metrics.ascent() - metrics.descent()) * .5 + metrics.ascent();
        painter_->drawText(QPointF(x, baseline), line.text);
        y += lineAdvance;
    }
}

} // namespace Gdiplus