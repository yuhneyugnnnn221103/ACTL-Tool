#include "heatmap.h"
#include "../proto/trb_monitor_proto.h"
#include "theme.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QVBoxLayout>
#include <cmath>

namespace ui {

using model::Status;

// ---- TrbHeatSource ----

HeatLayout TrbHeatSource::layout() const
{
    return {m_store->mbCount(), m_store->trbPerMb(), proto::trbmon::kNumTrm, kTemps};
}

QString TrbHeatSource::cellName(int col, int row) const
{
    return QStringLiteral("MB%1 · TRB%2").arg(col + 1).arg(row + 1);
}

QString TrbHeatSource::pointName(int col, int row, int subCol, int subRow) const
{
    return QStringLiteral("%1 · TRM%2 · TEMP%3").arg(cellName(col, row)).arg(subCol + 1).arg(subRow + 1);
}

bool TrbHeatSource::value(int col, int row, int subCol, int subRow, double &v) const
{
    if (!m_store->contains(col, row)) return false;
    const model::TrbState &ts = m_store->trb(col, row);
    if (ts.status == Status::NoData || ts.status == Status::Lost || ts.noReply) return false;
    // TRM t: 8 I SEN, 8 DET, rồi TEMP1..4 (xem proto::trbmon::table()).
    const int idx = subCol * proto::trbmon::kTrmFields + 16 + subRow;
    if (idx >= ts.values.size()) return false;
    v = ts.values.at(idx);
    return true;
}

// ---- màu ----

QColor heatColor(double t)
{
    t = qBound(0.0, t, 1.0);
    const double hue = (1.0 - t) * 240.0;   // 240 xanh dương .. 0 đỏ
    return QColor::fromHsvF(hue / 360.0, 0.85, 0.95);
}

// ---- HeatmapView ----

namespace {
constexpr int kLeft = 52, kTop = 26, kGap = 3;
}

HeatmapView::HeatmapView(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
}

void HeatmapView::setSource(const HeatSource *src) { m_src = src; m_hl = false; update(); }
void HeatmapView::setRange(double lo, double hi)
{
    m_lo = lo;
    m_hi = hi > lo ? hi : lo + 1;
    update();
}
void HeatmapView::setHighlight(bool on, const HeatPoint &p)
{
    if (on == m_hl && (!on || (p.col == m_hot.col && p.row == m_hot.row && p.subCol == m_hot.subCol && p.subRow == m_hot.subRow))) return;
    m_hl = on;
    m_hot = p;
    update();
}

bool HeatmapView::scan(HeatPoint *hottest, double *minV, double *maxV, int *count) const
{
    if (!m_src) return false;
    const HeatLayout L = m_src->layout();
    bool any = false;
    int n = 0;
    HeatPoint best;
    double lo = 0, hi = 0;
    for (int r = 0; r < L.rows; ++r)
        for (int c = 0; c < L.cols; ++c)
            for (int sr = 0; sr < L.subRows; ++sr)
                for (int sc = 0; sc < L.subCols; ++sc) {
                    double v;
                    if (!m_src->value(c, r, sc, sr, v)) continue;
                    ++n;
                    if (!any || v > hi) { hi = v; best = {c, r, sc, sr, v}; }
                    if (!any || v < lo) lo = v;
                    any = true;
                }
    if (count) *count = n;
    if (!any) return false;
    if (hottest) *hottest = best;
    if (minV) *minV = lo;
    if (maxV) *maxV = hi;
    return true;
}

QRectF HeatmapView::cellRect(int col, int row) const
{
    const HeatLayout L = m_src->layout();
    const qreal w = qreal(width() - kLeft) / L.cols;
    const qreal h = qreal(height() - kTop) / L.rows;
    return QRectF(kLeft + col * w, kTop + row * h, w - kGap, h - kGap);
}

bool HeatmapView::hitTest(const QPointF &p, int &col, int &row, int &sc, int &sr) const
{
    if (!m_src || p.x() < kLeft || p.y() < kTop) return false;
    const HeatLayout L = m_src->layout();
    col = int((p.x() - kLeft) * L.cols / (width() - kLeft));
    row = int((p.y() - kTop) * L.rows / (height() - kTop));
    if (col < 0 || col >= L.cols || row < 0 || row >= L.rows) return false;
    const QRectF c = cellRect(col, row);
    if (!c.contains(p)) return false;
    sc = qBound(0, int((p.x() - c.left()) / c.width() * L.subCols), L.subCols - 1);
    sr = qBound(0, int((p.y() - c.top()) / c.height() * L.subRows), L.subRows - 1);
    return true;
}

void HeatmapView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    if (!m_src) return;
    const HeatLayout L = m_src->layout();
    const QColor labelColor = palette().color(QPalette::Disabled, QPalette::WindowText);
    const QColor noData = palette().color(QPalette::Mid);

    p.setPen(labelColor);
    for (int c = 0; c < L.cols; ++c) {
        const QRectF r = cellRect(c, 0);
        p.drawText(QRectF(r.left(), 0, r.width(), kTop - 4), Qt::AlignCenter,
                   r.width() >= 44 ? m_src->colLabel(c) : QString::number(c + 1));
    }
    for (int r = 0; r < L.rows; ++r) {
        const QRectF c = cellRect(0, r);
        p.drawText(QRectF(0, c.top(), kLeft - 8, c.height()), Qt::AlignRight | Qt::AlignVCenter, m_src->rowLabel(r));
    }

    for (int r = 0; r < L.rows; ++r) {
        for (int c = 0; c < L.cols; ++c) {
            const QRectF cr = cellRect(c, r);
            const qreal sw = cr.width() / L.subCols, sh = cr.height() / L.subRows;
            for (int sr = 0; sr < L.subRows; ++sr)
                for (int sc = 0; sc < L.subCols; ++sc) {
                    const QRectF sub(cr.left() + sc * sw, cr.top() + sr * sh, sw, sh);
                    double v;
                    p.setPen(Qt::NoPen);
                    p.setBrush(m_src->value(c, r, sc, sr, v) ? heatColor((v - m_lo) / (m_hi - m_lo)) : noData);
                    p.drawRect(sub.adjusted(0, 0, 0.5, 0.5));
                }
            // Viền mảnh ngăn cách các ô lớn.
            p.setPen(QPen(palette().color(QPalette::Window), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRect(cr);
        }
    }

    if (m_hl) {   // khoanh điểm nóng nhất
        const QRectF cr = cellRect(m_hot.col, m_hot.row);
        const qreal sw = cr.width() / L.subCols, sh = cr.height() / L.subRows;
        const QRectF sub(cr.left() + m_hot.subCol * sw, cr.top() + m_hot.subRow * sh, sw, sh);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 3));
        p.drawRect(sub.adjusted(-1, -1, 1, 1));
        p.setPen(QPen(Qt::black, 1.5));
        p.drawRect(sub.adjusted(-1, -1, 1, 1));
        p.setPen(QPen(palette().color(QPalette::WindowText), 2));
        p.drawRect(cr.adjusted(-1, -1, 1, 1));
    }
}

void HeatmapView::mousePressEvent(QMouseEvent *e)
{
    int c, r, sc, sr;
    if (e->button() == Qt::LeftButton && hitTest(e->position(), c, r, sc, sr)) emit cellClicked(c, r);
}

bool HeatmapView::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {
        auto *he = static_cast<QHelpEvent *>(e);
        int c, r, sc, sr;
        if (hitTest(he->pos(), c, r, sc, sr)) {
            double v;
            const QString val = m_src->value(c, r, sc, sr, v) ? QStringLiteral("%1 %2").arg(v, 0, 'f', 2).arg(m_src->unit())
                                                              : QStringLiteral("không có số liệu");
            QToolTip::showText(he->globalPos(), QStringLiteral("%1\n%2").arg(m_src->pointName(c, r, sc, sr), val), this);
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QWidget::event(e);
}

// ---- thanh chú giải ----

class LegendBar : public QWidget {
public:
    LegendBar() { setFixedHeight(14); setMinimumWidth(160); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const int n = qMax(1, width());
        for (int x = 0; x < n; ++x) p.fillRect(x, 0, 1, height(), heatColor(double(x) / n));
    }
};

// ---- HeatmapPage ----

HeatmapPage::HeatmapPage(const model::DeviceStore *store, QWidget *parent) : QWidget(parent)
{
    m_sources.push_back(std::make_unique<TrbHeatSource>(store));
    // Chỗ chừa: PSU, TRSU. Thêm một HeatSource tương ứng vào m_sources là có thêm mục trong ô chọn.

    m_sourceBox = new QComboBox;
    for (const auto &s : m_sources) m_sourceBox->addItem(s->title());
    m_auto = new QCheckBox(QStringLiteral("Tự động thang màu"));
    m_lo = new QDoubleSpinBox;
    m_hi = new QDoubleSpinBox;
    for (auto *s : {m_lo, m_hi}) {
        s->setRange(-100, 300);
        s->setDecimals(1);
        s->setSuffix(QStringLiteral(" °C"));
    }
    m_lo->setValue(20);
    m_hi->setValue(80);
    m_hotLabel = new QLabel;
    m_hotLabel->setTextFormat(Qt::PlainText);
    QFont f = m_hotLabel->font();
    f.setBold(true);
    m_hotLabel->setFont(f);
    m_statLabel = new QLabel;
    m_legend = new LegendBar;
    m_legendLo = new QLabel;
    m_legendHi = new QLabel;
    m_view = new HeatmapView;

    auto *bar = new QHBoxLayout;
    bar->addWidget(new QLabel(QStringLiteral("Nguồn:")));
    bar->addWidget(m_sourceBox);
    bar->addSpacing(12);
    bar->addWidget(m_auto);
    bar->addWidget(new QLabel(QStringLiteral("Từ")));
    bar->addWidget(m_lo);
    bar->addWidget(new QLabel(QStringLiteral("đến")));
    bar->addWidget(m_hi);
    bar->addStretch(1);
    bar->addWidget(m_legendLo);
    bar->addWidget(m_legend);
    bar->addWidget(m_legendHi);

    auto *info = new QHBoxLayout;
    info->addWidget(m_hotLabel, 1);
    info->addWidget(m_statLabel);

    auto *l = new QVBoxLayout(this);
    l->addLayout(bar);
    l->addLayout(info);
    l->addWidget(m_view, 1);

    connect(m_sourceBox, &QComboBox::currentIndexChanged, this, &HeatmapPage::selectSource);
    connect(m_auto, &QCheckBox::toggled, this, [this](bool on) { m_lo->setEnabled(!on); m_hi->setEnabled(!on); refresh(); });
    connect(m_lo, &QDoubleSpinBox::valueChanged, this, [this] { refresh(); });
    connect(m_hi, &QDoubleSpinBox::valueChanged, this, [this] { refresh(); });
    connect(m_view, &HeatmapView::cellClicked, this, &HeatmapPage::trbClicked);   // nguồn TRB: cột = MB, hàng = TRB
    selectSource(0);
}

void HeatmapPage::selectSource(int index)
{
    if (index < 0 || index >= int(m_sources.size())) return;
    m_view->setSource(m_sources[index].get());
    refresh();
}

void HeatmapPage::refresh()
{
    const int idx = m_sourceBox->currentIndex();
    if (idx < 0 || idx >= int(m_sources.size())) return;
    const HeatSource *src = m_sources[idx].get();
    const QString unit = src->unit();

    HeatPoint hot;
    double lo = 0, hi = 0;
    int n = 0;
    const bool any = m_view->scan(&hot, &lo, &hi, &n);

    double rlo = m_lo->value(), rhi = m_hi->value();
    if (m_auto->isChecked() && any) {
        rlo = std::floor(lo);
        rhi = std::ceil(hi);
        if (rhi - rlo < 5) rhi = rlo + 5;   // khoảng quá hẹp thì màu nhảy loạn
    }
    m_view->setRange(rlo, rhi);
    m_legendLo->setText(QStringLiteral("%1 %2").arg(rlo, 0, 'f', 0).arg(unit));
    m_legendHi->setText(QStringLiteral("%1 %2").arg(rhi, 0, 'f', 0).arg(unit));

    if (!any) {
        m_hotLabel->setText(QStringLiteral("Chưa có số liệu nhiệt độ."));
        m_statLabel->clear();
        m_view->setHighlight(false);
        return;
    }
    m_hotLabel->setText(QStringLiteral("Điểm nóng nhất: %1 %2  —  %3")
                            .arg(hot.value, 0, 'f', 2).arg(unit, src->pointName(hot.col, hot.row, hot.subCol, hot.subRow)));
    m_statLabel->setText(QStringLiteral("Thấp nhất %1 %3 · %2 điểm đo").arg(lo, 0, 'f', 2).arg(n).arg(unit));
    m_view->setHighlight(true, hot);
}

} // namespace ui
