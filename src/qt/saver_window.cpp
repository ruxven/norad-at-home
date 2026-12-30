#include "saver_window.hpp"
#include "screensaver_widget.hpp"

#include <QCloseEvent>
#include <QResizeEvent>
#include <QString>

namespace hud::qt {

SaverWindow::SaverWindow(QWidget* parent) : QWidget(parent) {
    setWindowTitle(QStringLiteral("NORAD@home"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    setMinimumSize(320, 180);

    view_ = new SaverWidget(this);
    view_->setGeometry(rect());
}

void SaverWindow::closeEvent(QCloseEvent* event) {
    QWidget::closeEvent(event);
    if (onClose) onClose();
}

void SaverWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (view_) view_->setGeometry(rect());
    if (onResize) onResize(view_ ? view_->width() : width(), view_ ? view_->height() : height());
}

} // namespace hud::qt
