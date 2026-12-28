#pragma once

#include "hud.hpp"

#include <QColor>
#include <QFontMetricsF>
#include <QPainter>
#include <QString>

namespace hud::qt {

inline QString toQString(const std::wstring& s) {
    return QString::fromWCharArray(s.data(), int(s.size()));
}

inline std::wstring toWString(const QString& s) {
    return s.toStdWString();
}

inline QColor toQColor(ColorRef c, int alpha = 255) {
    return QColor(int(getR(c)), int(getG(c)), int(getB(c)), alpha);
}

inline QString translated(const Config& c, const wchar_t* key) {
    return toQString(c.tr(key));
}

inline QString translated(const Config& c, const std::wstring& key) {
    return toQString(c.tr(key));
}

inline QString elided(QPainter& p, const QString& text, qreal width) {
    if (width <= 0) return {};
    return QFontMetricsF(p.font()).elidedText(text, Qt::ElideRight, width);
}

} // namespace hud::qt
