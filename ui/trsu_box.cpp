#include "trsu_box.h"
#include "theme.h"
#include <QPainter>

namespace ui {

TrsuBox::TrsuBox(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setToolTip(QStringLiteral("TRSU: chưa có chức năng giám sát"));
}

void TrsuBox::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(0, 26, width() - 3, height() - 26 - 3);   // cùng mép trên với các ô của lưới PSU
    p.setPen(Qt::NoPen);
    p.setBrush(theme::statusColor(model::Status::NoData));
    p.drawRoundedRect(r, 6, 6);
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    p.setPen(theme::statusTextColor(model::Status::NoData));
    p.drawText(r, Qt::AlignCenter, QStringLiteral("TRSU"));
}

} // namespace ui
