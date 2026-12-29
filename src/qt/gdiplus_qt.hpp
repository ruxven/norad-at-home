#pragma once

// Small GDI+ compatibility surface used by the shared HUD painters.
//
// The original renderer writes premultiplied BGRA pixels into a caller-owned
// buffer. QImage uses the same in-memory representation on little-endian
// systems with Format_ARGB32_Premultiplied, so the Qt backend can preserve the
// existing drawing code instead of reimplementing each instrument and skin.
// Coordinates are top-left/y-down and units are pixels, matching the original
// rendering path after SetPageUnit(UnitPixel).

#include "platform_qt.hpp"

#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace Gdiplus {

using REAL = float;
using INT = int;
using ARGB = std::uint32_t;

enum Status {
    Ok = 0,
    GenericError = 1,
    InvalidParameter = 2,
    OutOfMemory = 3,
    FontFamilyNotFound = 14,
    FontStyleNotFound = 16
};

enum Unit {
    UnitWorld = 0,
    UnitDisplay = 1,
    UnitPixel = 2,
    UnitPoint = 3,
    UnitInch = 4,
    UnitDocument = 5,
    UnitMillimeter = 6
};

enum CoordinateSpace { CoordinateSpaceWorld = 0, CoordinateSpacePage = 1, CoordinateSpaceDevice = 2 };

enum PixelFormat {
    PixelFormat32bppARGB = 0x26200a,
    PixelFormat32bppPARGB = 0xe200b,
    PixelFormat32bppRGB = 0x22009
};

enum SmoothingMode {
    SmoothingModeDefault = 0,
    SmoothingModeNone = 1,
    SmoothingModeAntiAlias = 2,
    SmoothingModeHighQuality = 3
};

enum TextRenderingHint {
    TextRenderingHintSystemDefault = 0,
    TextRenderingHintSingleBpp = 1,
    TextRenderingHintSingleBppGridFit = 2,
    TextRenderingHintAntiAlias = 3,
    TextRenderingHintAntiAliasGridFit = 4,
    TextRenderingHintClearTypeGridFit = 5
};

enum InterpolationMode {
    InterpolationModeDefault = 0,
    InterpolationModeLowQuality = 1,
    InterpolationModeHighQuality = 2,
    InterpolationModeBilinear = 3,
    InterpolationModeBicubic = 4,
    InterpolationModeNearestNeighbor = 5,
    InterpolationModeHighQualityBilinear = 6,
    InterpolationModeHighQualityBicubic = 7
};

enum PixelOffsetMode {
    PixelOffsetModeDefault = 0,
    PixelOffsetModeNone = 1,
    PixelOffsetModeHalf = 2,
    PixelOffsetModeHighQuality = 3
};

enum CompositingMode { CompositingModeSourceOver = 0, CompositingModeSourceCopy = 1 };
enum CompositingQuality {
    CompositingQualityDefault = 0,
    CompositingQualityHighSpeed = 1,
    CompositingQualityHighQuality = 2,
    CompositingQualityGammaCorrected = 3
};

enum WrapMode {
    WrapModeTile = 0,
    WrapModeTileFlipX = 1,
    WrapModeTileFlipY = 2,
    WrapModeTileFlipXY = 3,
    WrapModeClamp = 4
};

enum DashStyle {
    DashStyleSolid = 0,
    DashStyleDash = 1,
    DashStyleDot = 2,
    DashStyleDashDot = 3,
    DashStyleDashDotDot = 4,
    DashStyleCustom = 5
};

enum LineCap {
    LineCapFlat = 0,
    LineCapSquare = 1,
    LineCapRound = 2,
    LineCapTriangle = 3,
    LineCapNoAnchor = 16,
    LineCapSquareAnchor = 17,
    LineCapRoundAnchor = 18,
    LineCapDiamondAnchor = 19,
    LineCapArrowAnchor = 20,
    LineCapAnchorMask = 240
};

enum DashCap { DashCapFlat = 0, DashCapRound = 2, DashCapTriangle = 3 };
enum LineJoin { LineJoinMiter = 0, LineJoinBevel = 1, LineJoinRound = 2, LineJoinMiterClipped = 3 };
enum FillMode { FillModeAlternate = 0, FillModeWinding = 1 };
enum FlushIntention { FlushIntentionFlush = 0, FlushIntentionSync = 1 };
enum CombineMode { CombineModeReplace = 0, CombineModeIntersect = 1, CombineModeUnion = 2, CombineModeXor = 3, CombineModeExclude = 4, CombineModeComplement = 5 };
enum MatrixOrder { MatrixOrderPrepend = 0, MatrixOrderAppend = 1 };

enum FontStyle { FontStyleRegular = 0, FontStyleBold = 1, FontStyleItalic = 2, FontStyleBoldItalic = 3, FontStyleUnderline = 4, FontStyleStrikeout = 8 };
enum StringAlignment { StringAlignmentNear = 0, StringAlignmentCenter = 1, StringAlignmentFar = 2 };
enum StringFormatFlags {
    StringFormatFlagsDirectionRightToLeft = 1,
    StringFormatFlagsDirectionVertical = 2,
    StringFormatFlagsNoFitBlackBox = 4,
    StringFormatFlagsDisplayFormatControl = 32,
    StringFormatFlagsNoFontFallback = 1024,
    StringFormatFlagsMeasureTrailingSpaces = 0x800,
    StringFormatFlagsNoWrap = 0x1000,
    StringFormatFlagsLineLimit = 0x2000,
    StringFormatFlagsNoClip = 0x4000
};
// GDI+ exposes these through StringFormat flags; the historical shim used
// small private values. Keep explicit aliases because painter code tests the
// flags semantically.
enum {
    StringFormatFlagNoWrap = StringFormatFlagsNoWrap,
    StringFormatFlagNoClip = StringFormatFlagsNoClip
};
enum StringTrimming {
    StringTrimmingNone = 0,
    StringTrimmingCharacter = 1,
    StringTrimmingWord = 2,
    StringTrimmingEllipsisCharacter = 3,
    StringTrimmingEllipsisWord = 4,
    StringTrimmingEllipsisPath = 5
};
enum StringDigitSubstitute { StringDigitSubstituteUser = 0, StringDigitSubstituteNone = 1, StringDigitSubstituteNational = 2, StringDigitSubstituteTraditional = 3 };

class Color {
public:
    constexpr Color() : argb_(0xff000000u) {}
    constexpr explicit Color(std::uint32_t argb) : argb_(argb) {}
    constexpr Color(BYTE a, BYTE r, BYTE g, BYTE b)
        : argb_((std::uint32_t(a) << 24) | (std::uint32_t(r) << 16) |
                (std::uint32_t(g) << 8) | std::uint32_t(b)) {}
    constexpr Color(BYTE r, BYTE g, BYTE b) : Color(255, r, g, b) {}

    BYTE GetA() const { return BYTE(argb_ >> 24); }
    BYTE GetR() const { return BYTE(argb_ >> 16); }
    BYTE GetG() const { return BYTE(argb_ >> 8); }
    BYTE GetB() const { return BYTE(argb_); }
    std::uint32_t GetValue() const { return argb_; }
    void SetValue(std::uint32_t value) { argb_ = value; }
    QColor toQColor() const { return QColor(GetR(), GetG(), GetB(), GetA()); }

    static const Color Black;
    static const Color White;
    static const Color Transparent;

private:
    std::uint32_t argb_;
};

struct PointF {
    float X = 0;
    float Y = 0;
    PointF() = default;
    PointF(float x, float y) : X(x), Y(y) {}
    PointF(const POINT& p) : X(float(p.x)), Y(float(p.y)) {}
    PointF& operator+=(const PointF& p) { X += p.X; Y += p.Y; return *this; }
    PointF& operator-=(const PointF& p) { X -= p.X; Y -= p.Y; return *this; }
    friend PointF operator+(PointF a, const PointF& b) { return a += b; }
    friend PointF operator-(PointF a, const PointF& b) { return a -= b; }
    friend bool operator==(const PointF& a, const PointF& b) { return a.X == b.X && a.Y == b.Y; }
    friend bool operator!=(const PointF& a, const PointF& b) { return !(a == b); }
};

struct RectF {
    float X = 0, Y = 0, Width = 0, Height = 0;
    RectF() = default;
    RectF(float x, float y, float w, float h) : X(x), Y(y), Width(w), Height(h) {}
    RectF(const RECT& r) : X(float(r.left)), Y(float(r.top)), Width(float(r.right - r.left)), Height(float(r.bottom - r.top)) {}
    float GetLeft() const { return X; }
    float GetTop() const { return Y; }
    float GetRight() const { return X + Width; }
    float GetBottom() const { return Y + Height; }
    void Inflate(float dx, float dy) { X -= dx; Y -= dy; Width += 2 * dx; Height += 2 * dy; }
    void Offset(float dx, float dy) { X += dx; Y += dy; }
    bool IntersectsWith(const RectF& other) const {
        return X < other.GetRight() && GetRight() > other.X && Y < other.GetBottom() && GetBottom() > other.Y;
    }
    bool Contains(float x, float y) const { return x >= X && x < GetRight() && y >= Y && y < GetBottom(); }
};
using Rect = RectF;

class Matrix {
public:
    Matrix() = default;
    explicit Matrix(const QTransform& transform) : transform_(transform) {}
    void Reset() { transform_.reset(); }
    void SetElements(REAL m11, REAL m12, REAL m21, REAL m22, REAL dx, REAL dy) {
        transform_.setMatrix(m11, m12, 0, m21, m22, 0, dx, dy, 1);
    }
    void GetElements(REAL* out) const {
        if (!out) return;
        out[0] = REAL(transform_.m11()); out[1] = REAL(transform_.m12());
        out[2] = REAL(transform_.m21()); out[3] = REAL(transform_.m22());
        out[4] = REAL(transform_.dx()); out[5] = REAL(transform_.dy());
    }
    void Translate(REAL x, REAL y, MatrixOrder order = MatrixOrderPrepend) {
        QTransform t; t.translate(x, y); multiply(t, order);
    }
    void Scale(REAL x, REAL y, MatrixOrder order = MatrixOrderPrepend) {
        QTransform t; t.scale(x, y); multiply(t, order);
    }
    void Rotate(REAL degrees, MatrixOrder order = MatrixOrderPrepend) {
        QTransform t; t.rotate(degrees); multiply(t, order);
    }
    void Multiply(const Matrix& other, MatrixOrder order = MatrixOrderPrepend) { multiply(other.transform_, order); }
    void Invert() { transform_ = transform_.inverted(); }
    void TransformPoints(PointF* points, int count) const {
        if (!points) return;
        for (int i = 0; i < count; ++i) {
            const QPointF p = transform_.map(QPointF(points[i].X, points[i].Y));
            points[i] = PointF(float(p.x()), float(p.y()));
        }
    }
    void TransformVectors(PointF* vectors, int count) const {
        if (!vectors) return;
        for (int i = 0; i < count; ++i) {
            const QPointF p(vectors[i].X, vectors[i].Y);
            vectors[i] = PointF(float(transform_.m11() * p.x() + transform_.m21() * p.y()),
                                float(transform_.m12() * p.x() + transform_.m22() * p.y()));
        }
    }
    const QTransform& qt() const { return transform_; }

private:
    void multiply(const QTransform& other, MatrixOrder order) {
        transform_ = order == MatrixOrderAppend ? transform_ * other : other * transform_;
    }
    QTransform transform_;
};

class FontFamily {
public:
    explicit FontFamily(const wchar_t* name) : name_(name ? name : L"") {}
    const std::wstring& name() const { return name_; }
    Status GetLastStatus() const { return name_.empty() ? FontFamilyNotFound : Ok; }
    bool IsStyleAvailable(int) const { return true; }

private:
    std::wstring name_;
};

class Graphics;

class Font {
public:
    Font(const wchar_t* family, REAL size, int style = FontStyleRegular, Unit unit = UnitPixel);
    Font(const FontFamily& family, REAL size, int style = FontStyleRegular, Unit unit = UnitPixel)
        : Font(family.name().c_str(), size, style, unit) {}

    const QFont& qtFont() const { return font_; }
    const std::wstring& familyName() const { return family_; }
    REAL size() const { return size_; }
    int style() const { return style_; }
    Status GetLastStatus() const { return status_; }
    Status GetFamily(FontFamily* family) const {
        if (!family) return InvalidParameter;
        *family = FontFamily(family_.c_str());
        return Ok;
    }
    REAL GetHeight(const Graphics* graphics) const;

private:
    QFont font_;
    std::wstring family_;
    REAL size_ = 0;
    int style_ = FontStyleRegular;
    Status status_ = Ok;
};

class StringFormat {
public:
    StringFormat() = default;
    explicit StringFormat(int flags) { flags_ = flags; }
    StringFormat(const StringFormat* other) { if (other) *this = *other; }

    static const StringFormat* GenericDefault();
    static const StringFormat* GenericTypographic();

    void SetAlignment(StringAlignment alignment) { alignment_ = alignment; }
    StringAlignment GetAlignment() const { return alignment_; }
    void SetLineAlignment(StringAlignment alignment) { lineAlignment_ = alignment; }
    StringAlignment GetLineAlignment() const { return lineAlignment_; }
    void SetFormatFlags(int flags) { flags_ = flags; }
    int GetFormatFlags() const { return flags_; }
    void SetTrimming(StringTrimming trimming) { trimming_ = trimming; }
    StringTrimming GetTrimming() const { return trimming_; }
    void SetDigitSubstitution(int) {}
    int flags() const { return flags_; }
    StringAlignment alignment() const { return alignment_; }
    StringAlignment lineAlignment() const { return lineAlignment_; }
    StringTrimming trimming() const { return trimming_; }

private:
    int flags_ = 0;
    StringAlignment alignment_ = StringAlignmentNear;
    StringAlignment lineAlignment_ = StringAlignmentNear;
    StringTrimming trimming_ = StringTrimmingNone;
};

class GraphicsPath {
public:
    explicit GraphicsPath(FillMode fillMode = FillModeAlternate) : fillMode_(fillMode) {}
    GraphicsPath(const GraphicsPath& other) = default;
    GraphicsPath& operator=(const GraphicsPath& other) = default;

    void SetFillMode(FillMode mode) { fillMode_ = mode; }
    FillMode GetFillMode() const { return fillMode_; }
    void StartFigure();
    void CloseFigure();
    void Reset();
    void AddLine(const PointF& a, const PointF& b);
    void AddLine(REAL x1, REAL y1, REAL x2, REAL y2) { AddLine(PointF(x1, y1), PointF(x2, y2)); }
    void AddLines(const PointF* points, int count);
    void AddPolygon(const PointF* points, int count);
    void AddRectangle(const RectF& rect);
    void AddEllipse(const RectF& rect) { AddEllipse(rect.X, rect.Y, rect.Width, rect.Height); }
    void AddEllipse(REAL x, REAL y, REAL w, REAL h);
    void AddArc(REAL x, REAL y, REAL w, REAL h, REAL startAngle, REAL sweepAngle);
    void AddArc(const RectF& rect, REAL start, REAL sweep) { AddArc(rect.X, rect.Y, rect.Width, rect.Height, start, sweep); }
    void AddBezier(const PointF& p1, const PointF& p2, const PointF& p3, const PointF& p4);
    void AddBezier(REAL x1, REAL y1, REAL x2, REAL y2, REAL x3, REAL y3, REAL x4, REAL y4) {
        AddBezier(PointF(x1, y1), PointF(x2, y2), PointF(x3, y3), PointF(x4, y4));
    }
    void AddBeziers(const PointF* points, int count);
    void AddCurve(const PointF* points, int count);
    void AddClosedCurve(const PointF* points, int count);
    void AddPath(const GraphicsPath& other, bool connect);
    Status AddString(const wchar_t* text, int length, const FontFamily* family, int style, REAL emSize, const PointF& origin, const StringFormat* format);
    Status AddString(const wchar_t* text, int length, const FontFamily* family, int style, REAL emSize, const RectF& layout, const StringFormat* format);
    Status GetLastStatus() const { return Ok; }
    Status GetBounds(RectF* bounds) const;
    int GetPointCount() const;
    void Transform(const Matrix* matrix);
    const QPainterPath& qtPath() const { return path_; }
    QPainterPath& qtPath() { return path_; }

private:
    QPainterPath path_;
    FillMode fillMode_ = FillModeAlternate;
    bool figureOpen_ = false;
    QPointF figureStart_;
};

class Brush {
public:
    virtual ~Brush() = default;
    virtual QBrush qtBrush(const QRectF& bounds = QRectF()) const = 0;
    virtual Color color() const { return Color(); }
};

class SolidBrush : public Brush {
public:
    explicit SolidBrush(const Color& color) : color_(color) {}
    QBrush qtBrush(const QRectF& = QRectF()) const override { return QBrush(color_.toQColor()); }
    Color color() const override { return color_; }
    Color GetColor() const { return color_; }

private:
    Color color_;
};

class Pen {
public:
    Pen(const Color& color, REAL width = 1.0f) : color_(color), width_(width) {}
    void SetColor(const Color& color) { color_ = color; }
    Color GetColor() const { return color_; }
    void SetWidth(REAL width) { width_ = width; }
    REAL GetWidth() const { return width_; }
    void SetDashStyle(DashStyle style) { dash_ = style; }
    DashStyle GetDashStyle() const { return dash_; }
    void SetLineJoin(LineJoin join) { join_ = join; }
    LineJoin GetLineJoin() const { return join_; }
    void SetLineCap(LineCap start, LineCap end, DashCap dashCap);
    LineCap GetStartCap() const { return startCap_; }
    LineCap GetEndCap() const { return endCap_; }
    QPen qtPen() const;

private:
    Color color_;
    REAL width_ = 1;
    DashStyle dash_ = DashStyleSolid;
    LineJoin join_ = LineJoinMiter;
    LineCap startCap_ = LineCapFlat, endCap_ = LineCapFlat;
    DashCap dashCap_ = DashCapFlat;
};

class LinearGradientBrush : public Brush {
public:
    LinearGradientBrush(const PointF& a, const PointF& b, const Color& first, const Color& last);
    LinearGradientBrush(const RectF& rect, const Color& first, const Color& last, int mode);
    void SetInterpolationColors(const Color* colors, const REAL* positions, int count);
    QBrush qtBrush(const QRectF& bounds = QRectF()) const override;
    Color color() const override { return first_; }

private:
    PointF a_, b_;
    Color first_, last_;
    std::vector<QGradientStop> stops_;
};

class Image {
public:
    virtual ~Image() = default;
    virtual int GetWidth() const = 0;
    virtual int GetHeight() const = 0;
    virtual Status GetLastStatus() const { return Ok; }
    const QImage& qtImage() const { return image_; }
    QImage& qtImage() { return image_; }

protected:
    QImage image_;
};

class ImageAttributes {
public:
    void SetWrapMode(WrapMode mode, const Color& color = Color(0, 0, 0, 0), bool clamp = true) {
        mode_ = mode; color_ = color; clamp_ = clamp;
    }
    void SetColorMatrix(const void*, int = 0, int = 0) {}
    WrapMode wrapMode() const { return mode_; }
    Color color() const { return color_; }
    bool clamp() const { return clamp_; }

private:
    WrapMode mode_ = WrapModeClamp;
    Color color_ = Color(0, 0, 0, 0);
    bool clamp_ = true;
};

class Bitmap : public Image {
public:
    Bitmap(int width, int height, PixelFormat format = PixelFormat32bppARGB);
    Bitmap(int width, int height, int stride, PixelFormat format, BYTE* bytes);
    Bitmap(int width, int height, int stride, PixelFormat format, const BYTE* bytes);
    Bitmap(const wchar_t* path);
    Bitmap(const Bitmap& other) = delete;
    Bitmap& operator=(const Bitmap& other) = delete;

    int GetWidth() const override { return width_; }
    int GetHeight() const override { return height_; }
    Status GetLastStatus() const override { return status_; }
    QImage qtImageCopy() const { return image_; }
    const std::uint32_t* data() const;
    std::uint32_t* data();
    int stride() const { return stride_; }
    bool ownsPixels() const { return ownsPixels_; }
    Status Save(const wchar_t* path) const;

private:
    int width_ = 0, height_ = 0, stride_ = 0;
    bool ownsPixels_ = true;
    Status status_ = Ok;
    std::vector<std::uint32_t> owned_;
};

class Graphics {
public:
    explicit Graphics(Image* image);
    Graphics(const Graphics&) = delete;
    Graphics& operator=(const Graphics&) = delete;
    ~Graphics();

    Status GetLastStatus() const { return status_; }
    int Save();
    void Restore(int state);
    void ResetTransform();
    void TranslateTransform(REAL x, REAL y, MatrixOrder order = MatrixOrderPrepend);
    void ScaleTransform(REAL x, REAL y, MatrixOrder order = MatrixOrderPrepend);
    void RotateTransform(REAL angle, MatrixOrder order = MatrixOrderPrepend);
    void MultiplyTransform(const Matrix* matrix, MatrixOrder order = MatrixOrderPrepend);
    Status GetTransform(Matrix* matrix) const;
    Status TransformPoints(CoordinateSpace dest, CoordinateSpace source, PointF* points, int count);
    void SetPageUnit(Unit unit);
    Unit GetPageUnit() const { return UnitPixel; }
    void SetPageScale(REAL) {}
    void SetSmoothingMode(SmoothingMode mode);
    void SetTextRenderingHint(TextRenderingHint hint);
    void SetInterpolationMode(InterpolationMode mode);
    void SetPixelOffsetMode(PixelOffsetMode mode);
    void SetCompositingMode(CompositingMode mode);
    void SetCompositingQuality(CompositingQuality quality);
    void SetClip(const RectF& rect, CombineMode mode = CombineModeReplace);
    void SetClip(const GraphicsPath* path, CombineMode mode = CombineModeReplace);
    void ResetClip();
    void ExcludeClip(const RectF& rect);
    Status GetVisibleClipBounds(RectF* bounds) const;
    void Clear(const Color& color);
    void Flush(FlushIntention intention = FlushIntentionFlush);

    void DrawLine(const Pen* pen, const PointF& a, const PointF& b) { DrawLine(pen, a.X, a.Y, b.X, b.Y); }
    void DrawLine(const Pen* pen, REAL x1, REAL y1, REAL x2, REAL y2);
    void DrawLines(const Pen* pen, const PointF* points, int count);
    void DrawRectangle(const Pen* pen, const RectF& rect);
    void DrawRectangle(const Pen* pen, REAL x, REAL y, REAL w, REAL h) { DrawRectangle(pen, RectF(x, y, w, h)); }
    void DrawPolygon(const Pen* pen, const PointF* points, int count);
    void DrawEllipse(const Pen* pen, const RectF& rect) { DrawEllipse(pen, rect.X, rect.Y, rect.Width, rect.Height); }
    void DrawEllipse(const Pen* pen, REAL x, REAL y, REAL w, REAL h);
    void DrawArc(const Pen* pen, const RectF& rect, REAL start, REAL sweep) { DrawArc(pen, rect.X, rect.Y, rect.Width, rect.Height, start, sweep); }
    void DrawArc(const Pen* pen, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep);
    void DrawBezier(const Pen* pen, const PointF& p1, const PointF& p2, const PointF& p3, const PointF& p4);
    void DrawBezier(const Pen* pen, REAL x1, REAL y1, REAL x2, REAL y2, REAL x3, REAL y3, REAL x4, REAL y4) {
        DrawBezier(pen, PointF(x1, y1), PointF(x2, y2), PointF(x3, y3), PointF(x4, y4));
    }
    void DrawPath(const Pen* pen, const GraphicsPath* path);
    void DrawPie(const Pen* pen, const RectF& rect, REAL start, REAL sweep) { DrawPie(pen, rect.X, rect.Y, rect.Width, rect.Height, start, sweep); }
    void DrawPie(const Pen* pen, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep);

    void FillRectangle(const Brush* brush, const RectF& rect) { FillRectangle(brush, rect.X, rect.Y, rect.Width, rect.Height); }
    void FillRectangle(const Brush* brush, REAL x, REAL y, REAL w, REAL h);
    void FillPolygon(const Brush* brush, const PointF* points, int count, FillMode mode = FillModeAlternate);
    void FillEllipse(const Brush* brush, const RectF& rect) { FillEllipse(brush, rect.X, rect.Y, rect.Width, rect.Height); }
    void FillEllipse(const Brush* brush, REAL x, REAL y, REAL w, REAL h);
    void FillPath(const Brush* brush, const GraphicsPath* path);
    void FillPie(const Brush* brush, const RectF& rect, REAL start, REAL sweep) { FillPie(brush, rect.X, rect.Y, rect.Width, rect.Height, start, sweep); }
    void FillPie(const Brush* brush, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep);

    void DrawImage(Image* image, const RectF& dest);
    void DrawImage(Image* image, const RectF& dest, REAL srcX, REAL srcY, REAL srcW, REAL srcH, Unit unit = UnitPixel, ImageAttributes* attrs = nullptr);
    void DrawImage(Image* image, REAL x, REAL y, REAL w, REAL h) { DrawImage(image, RectF(x, y, w, h)); }
    void DrawImage(Image* image, REAL x, REAL y) { DrawImage(image, RectF(x, y, REAL(image ? image->GetWidth() : 0), REAL(image ? image->GetHeight() : 0))); }

    Status MeasureString(const wchar_t* text, int length, const Font* font, const PointF& origin,
                         const StringFormat* format, RectF* bounds);
    Status MeasureString(const wchar_t* text, int length, const Font* font, const RectF& layout,
                         const StringFormat* format, RectF* bounds);
    void DrawString(const wchar_t* text, int length, const Font* font, const PointF& origin,
                    const StringFormat* format, const Brush* brush);
    void DrawString(const wchar_t* text, int length, const Font* font, const RectF& layout,
                    const StringFormat* format, const Brush* brush);

    QPainter* painter() { return painter_.get(); }
    const QPainter* painter() const { return painter_.get(); }

private:
    std::unique_ptr<QPainter> painter_;
    Status status_ = Ok;
    QTransform logicalToDevice_;
    QTransform pageTransform_;
    qreal scale_ = 1.0;
    int saveDepth_ = 0;
    bool pixelOffsetHalf_ = false;
};

} // namespace Gdiplus