#pragma once
// Ô TRSU ở tab Tổng quan: tạm thời chỉ giữ chỗ (chưa có bản tin giám sát), chức năng sẽ bổ sung sau.
#include <QWidget>

namespace ui {

class TrsuBox : public QWidget {
    Q_OBJECT
public:
    explicit TrsuBox(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) override;
    QSize sizeHint() const override { return {150, 166}; }   // cao bằng lưới PSU (26 + 5 hàng x 28)
};

} // namespace ui
