#pragma once
// Bản đồ nhiệt: lưới ô, mỗi ô chia thành lưới ô nhỏ (điểm đo). Dữ liệu lấy qua HeatSource nên thêm PSU, TRSU sau này
// chỉ cần viết thêm một nguồn (không sửa HeatmapView/HeatmapPage).
#include "../model/device_store.h"
#include <QWidget>
#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;

namespace ui {

struct HeatLayout {
    int cols = 0, rows = 0;         // lưới ô lớn
    int subCols = 1, subRows = 1;   // lưới ô nhỏ trong mỗi ô lớn
};

struct HeatPoint {
    int col = 0, row = 0, subCol = 0, subRow = 0;
    double value = 0;
};

class HeatSource {
public:
    virtual ~HeatSource() = default;
    virtual QString title() const = 0;
    virtual QString unit() const = 0;
    virtual HeatLayout layout() const = 0;
    virtual QString colLabel(int col) const = 0;
    virtual QString rowLabel(int row) const = 0;
    virtual QString cellName(int col, int row) const = 0;                       // ví dụ "MB5 · TRB3"
    virtual QString pointName(int col, int row, int subCol, int subRow) const = 0; // ví dụ "TRM2 · TEMP1"
    // false: không có số liệu hợp lệ (chưa nhận, mất kết nối, khung rỗng).
    virtual bool value(int col, int row, int subCol, int subRow, double &v) const = 0;
};

// Nguồn TRB: 20 MB x 8 TRB; mỗi ô = 4 TRM (cột) x TEMP1..3 (hàng). TEMP4 tạm không dùng.
class TrbHeatSource : public HeatSource {
public:
    static constexpr int kTemps = 3;
    explicit TrbHeatSource(const model::DeviceStore *store) : m_store(store) {}
    QString title() const override { return QStringLiteral("TRB · nhiệt độ TRM"); }
    QString unit() const override { return QStringLiteral("°C"); }
    HeatLayout layout() const override;
    QString colLabel(int col) const override { return QStringLiteral("MB%1").arg(col + 1); }
    QString rowLabel(int row) const override { return QStringLiteral("TRB%1").arg(row + 1); }
    QString cellName(int col, int row) const override;
    QString pointName(int col, int row, int subCol, int subRow) const override;
    bool value(int col, int row, int subCol, int subRow, double &v) const override;
private:
    const model::DeviceStore *m_store;
};

// Màu theo giá trị: xanh dương (thấp) -> xanh lá -> vàng -> đỏ (cao).
QColor heatColor(double t01);

class HeatmapView : public QWidget {
    Q_OBJECT
public:
    explicit HeatmapView(QWidget *parent = nullptr);
    void setSource(const HeatSource *src);
    void setRange(double lo, double hi);
    // Quét toàn bộ điểm đo: trả về điểm nóng nhất / min / max; false nếu chưa có điểm nào.
    bool scan(HeatPoint *hottest, double *minV, double *maxV, int *count = nullptr) const;
    void setHighlight(bool on, const HeatPoint &p = {});

signals:
    void cellClicked(int col, int row);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    bool event(QEvent *e) override;
    QSize minimumSizeHint() const override { return {640, 260}; }

private:
    QRectF cellRect(int col, int row) const;
    bool hitTest(const QPointF &p, int &col, int &row, int &sc, int &sr) const;

    const HeatSource *m_src = nullptr;
    double m_lo = 20, m_hi = 80;
    bool m_hl = false;
    HeatPoint m_hot;
};

class HeatmapPage : public QWidget {
    Q_OBJECT
public:
    explicit HeatmapPage(const model::DeviceStore *store, QWidget *parent = nullptr);
    void refresh();   // gọi định kỳ khi tab đang hiện
    HeatmapView *view() const { return m_view; }

signals:
    void trbClicked(int mb, int trb);

private:
    void selectSource(int index);

    std::vector<std::unique_ptr<HeatSource>> m_sources;
    QComboBox *m_sourceBox;
    QCheckBox *m_auto;
    QDoubleSpinBox *m_lo, *m_hi;
    QLabel *m_hotLabel, *m_statLabel, *m_legendLo, *m_legendHi;
    class LegendBar *m_legend;
    HeatmapView *m_view;
};

} // namespace ui
