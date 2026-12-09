#pragma once
// Bản đồ nhiệt: lưới ô, mỗi ô chia thành lưới ô nhỏ (điểm đo). Dữ liệu lấy qua HeatSource nên thêm PSU, TRSU sau này
// chỉ cần viết thêm một nguồn (không sửa HeatmapView/HeatmapPage).
#include "../model/device_store.h"
#include <QWidget>
#include <memory>
#include <vector>

class QLabel;

namespace ui {

struct HeatLayout {
    int cols = 0, rows = 0;         // lưới ô lớn
    int subCols = 1, subRows = 1;   // lưới ô nhỏ trong mỗi ô lớn
};

struct HeatPoint {
    int section = 0;                // chỉ số nguồn trong HeatmapView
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

// Nguồn chưa gán số liệu (PSU, TRSU...): vẽ đủ ô nhưng luôn "không có số liệu".
class PlaceholderHeatSource : public HeatSource {
public:
    PlaceholderHeatSource(QString title, QString prefix, int count) : m_title(std::move(title)), m_prefix(std::move(prefix)), m_count(count) {}
    QString title() const override { return m_title; }
    QString unit() const override { return QStringLiteral("°C"); }
    HeatLayout layout() const override { return {m_count, 1, 1, 1}; }
    QString colLabel(int col) const override { return cellName(col, 0); }
    QString rowLabel(int) const override { return {}; }
    QString cellName(int col, int) const override { return m_count > 1 ? m_prefix + QString::number(col + 1) : m_prefix; }
    QString pointName(int col, int row, int, int) const override { return cellName(col, row); }
    bool value(int, int, int, int, double &) const override { return false; }
private:
    QString m_title, m_prefix;
    int m_count;
};

// Màu theo giá trị: xanh dương (thấp) -> xanh lá -> vàng -> đỏ (cao).
QColor heatColor(double t01);

class HeatmapView : public QWidget {
    Q_OBJECT
public:
    explicit HeatmapView(QWidget *parent = nullptr);
    // Nguồn đầu là lưới chính (nhãn cột/hàng, chiếm phần lớn diện tích); các nguồn sau xếp thành một dải ô ở dưới, từ trái sang phải,
    // thẳng cột với lưới chính (cách nhau một cột trống).
    void setSources(std::vector<const HeatSource *> sources);
    void setRange(double lo, double hi);
    // Quét toàn bộ điểm đo ở mọi nguồn: trả về điểm nóng nhất / min / max; false nếu chưa có điểm nào.
    bool scan(HeatPoint *hottest, double *minV, double *maxV, int *count = nullptr) const;
    void setHighlight(bool on, const HeatPoint &p = {});

signals:
    void cellClicked(int section, int col, int row);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    bool event(QEvent *e) override;
    QSize minimumSizeHint() const override { return {640, 260}; }

private:
    qreal colWidth() const;
    int colOffset(int section) const;
    QRectF cellRect(int section, int col, int row) const;
    bool hitTest(const QPointF &p, int &section, int &col, int &row, int &sc, int &sr) const;
    void paintCell(QPainter &p, int section, int col, int row);

    std::vector<const HeatSource *> m_src;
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
    std::vector<std::unique_ptr<HeatSource>> m_sources;   // [0] TRB, [1] PSU, [2] TRSU
    QLabel *m_hotLabel, *m_statLabel, *m_legendLo, *m_legendHi;
    class LegendBar *m_legend;
    HeatmapView *m_view;
};

} // namespace ui
