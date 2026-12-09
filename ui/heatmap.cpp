#include "heatmap.h"
#include "../proto/trb_monitor_proto.h"
#include "theme.h"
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
constexpr int kStripTitle = 18, kStripH = 46, kStripGap = 8;   // dải PSU/TRSU ở dưới
constexpr qreal kPad = 2.5, kTileGap = 1.5;                    // lề trong ô TRB và khe giữa các ô nhiệt
}

HeatmapView::HeatmapView(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
}

void HeatmapView::setSources(std::vector<const HeatSource *> sources) { m_src = std::move(sources); m_hl = false; update(); }
void HeatmapView::setRange(double lo, double hi)
{
    m_lo = lo;
    m_hi = hi > lo ? hi : lo + 1;
    update();
}
void HeatmapView::setHighlight(bool on, const HeatPoint &p)
{
    if (on == m_hl && (!on || (p.section == m_hot.section && p.col == m_hot.col && p.row == m_hot.row && p.subCol == m_hot.subCol && p.subRow == m_hot.subRow))) return;
    m_hl = on;
    m_hot = p;
    update();
}

bool HeatmapView::scan(HeatPoint *hottest, double *minV, double *maxV, int *count) const
{
    bool any = false;
    int n = 0;
    HeatPoint best;
    double lo = 0, hi = 0;
    for (int k = 0; k < int(m_src.size()); ++k) {
        const HeatLayout L = m_src[k]->layout();
        for (int r = 0; r < L.rows; ++r)
            for (int c = 0; c < L.cols; ++c)
                for (int sr = 0; sr < L.subRows; ++sr)
                    for (int sc = 0; sc < L.subCols; ++sc) {
                        double v;
                        if (!m_src[k]->value(c, r, sc, sr, v)) continue;
                        ++n;
                        if (!any || v > hi) { hi = v; best = {k, c, r, sc, sr, v}; }
                        if (!any || v < lo) lo = v;
                        any = true;
                    }
    }
    if (count) *count = n;
    if (!any) return false;
    if (hottest) *hottest = best;
    if (minV) *minV = lo;
    if (maxV) *maxV = hi;
    return true;
}

qreal HeatmapView::colWidth() const
{
    return m_src.empty() ? 1 : qreal(width() - kLeft) / m_src[0]->layout().cols;
}

// Cột bắt đầu của từng nguồn trong dải dưới (nguồn 0: cột 0); mỗi nguồn cách nguồn trước một cột trống.
int HeatmapView::colOffset(int section) const
{
    int off = 0;
    for (int k = 1; k < section; ++k) off += m_src[k]->layout().cols + 1;
    return off;
}

QRectF HeatmapView::cellRect(int section, int col, int row) const
{
    const qreal w = colWidth();
    if (section == 0) {
        const qreal h = qreal(height() - kTop - kStripTitle - kStripH - kStripGap) / m_src[0]->layout().rows;
        return QRectF(kLeft + col * w, kTop + row * h, w - kGap, h - kGap);
    }
    return QRectF(kLeft + (colOffset(section) + col) * w, height() - kStripH, w - kGap, kStripH - kGap);
}

bool HeatmapView::hitTest(const QPointF &p, int &section, int &col, int &row, int &sc, int &sr) const
{
    for (int k = 0; k < int(m_src.size()); ++k) {
        const HeatLayout L = m_src[k]->layout();
        for (int r = 0; r < L.rows; ++r)
            for (int c = 0; c < L.cols; ++c) {
                const QRectF cr = cellRect(k, c, r);
                if (!cr.contains(p)) continue;
                const QRectF in = cr.adjusted(kPad, kPad, -kPad, -kPad);
                section = k; col = c; row = r;
                sc = qBound(0, int((p.x() - in.left()) / in.width() * L.subCols), L.subCols - 1);
                sr = qBound(0, int((p.y() - in.top()) / in.height() * L.subRows), L.subRows - 1);
                return true;
            }
    }
    return false;
}

static QRectF tileRect(const QRectF &cell, const HeatLayout &L, int sc, int sr)
{
    const QRectF in = cell.adjusted(kPad, kPad, -kPad, -kPad);
    const qreal tw = (in.width() - (L.subCols - 1) * kTileGap) / L.subCols;
    const qreal th = (in.height() - (L.subRows - 1) * kTileGap) / L.subRows;
    return QRectF(in.left() + sc * (tw + kTileGap), in.top() + sr * (th + kTileGap), tw, th);
}

void HeatmapView::paintCell(QPainter &p, int section, int col, int row)
{
    const HeatSource *src = m_src[section];
    const HeatLayout L = src->layout();
    const QRectF cr = cellRect(section, col, row);
    p.setPen(Qt::NoPen);
    p.setBrush(palette().color(QPalette::Midlight));   // nền ô thiết bị, các ô nhiệt nằm bên trong
    p.drawRoundedRect(cr, 4, 4);
    for (int sr = 0; sr < L.subRows; ++sr)
        for (int sc = 0; sc < L.subCols; ++sc) {
            double v;
            p.setBrush(src->value(col, row, sc, sr, v) ? heatColor((v - m_lo) / (m_hi - m_lo)) : palette().color(QPalette::Mid));
            p.drawRoundedRect(tileRect(cr, L, sc, sr), 1.5, 1.5);
        }
}

void HeatmapView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_src.empty()) return;
    const QColor labelColor = palette().color(QPalette::Disabled, QPalette::WindowText);
    p.setPen(labelColor);

    const HeatSource *main = m_src[0];
    const HeatLayout ML = main->layout();
    for (int c = 0; c < ML.cols; ++c) {
        const QRectF r = cellRect(0, c, 0);
        p.drawText(QRectF(r.left(), 0, r.width(), kTop - 4), Qt::AlignCenter,
                   r.width() >= 44 ? main->colLabel(c) : QString::number(c + 1));
    }
    for (int r = 0; r < ML.rows; ++r) {
        const QRectF c = cellRect(0, 0, r);
        p.drawText(QRectF(0, c.top(), kLeft - 8, c.height()), Qt::AlignRight | Qt::AlignVCenter, main->rowLabel(r));
    }
    for (int k = 0; k < int(m_src.size()); ++k) {
        const HeatLayout L = m_src[k]->layout();
        for (int r = 0; r < L.rows; ++r)
            for (int c = 0; c < L.cols; ++c) paintCell(p, k, c, r);
    }
    // Tiêu đề từng nguồn ở dải dưới (PSU, TRSU) và nhãn từng ô.
    for (int k = 1; k < int(m_src.size()); ++k) {
        const HeatLayout L = m_src[k]->layout();
        const QRectF first = cellRect(k, 0, 0), last = cellRect(k, L.cols - 1, 0);
        p.setPen(labelColor);
        p.drawText(QRectF(first.left(), first.top() - kStripTitle, last.right() - first.left(), kStripTitle), Qt::AlignLeft | Qt::AlignVCenter, m_src[k]->title());
        p.setPen(palette().color(QPalette::WindowText));
        for (int c = 0; c < L.cols; ++c) p.drawText(cellRect(k, c, 0), Qt::AlignCenter, m_src[k]->colLabel(c));
    }

    if (m_hl && m_hot.section < int(m_src.size())) {   // khoanh điểm nóng nhất
        const HeatLayout L = m_src[m_hot.section]->layout();
        const QRectF cr = cellRect(m_hot.section, m_hot.col, m_hot.row);
        const QRectF t = tileRect(cr, L, m_hot.subCol, m_hot.subRow).adjusted(-1, -1, 1, 1);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 3));
        p.drawRect(t);
        p.setPen(QPen(Qt::black, 1.5));
        p.drawRect(t);
        p.setPen(QPen(palette().color(QPalette::WindowText), 2));
        p.drawRoundedRect(cr.adjusted(-1, -1, 1, 1), 4, 4);
    }
}

void HeatmapView::mousePressEvent(QMouseEvent *e)
{
    int k, c, r, sc, sr;
    if (e->button() == Qt::LeftButton && hitTest(e->position(), k, c, r, sc, sr)) emit cellClicked(k, c, r);
}

bool HeatmapView::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {
        auto *he = static_cast<QHelpEvent *>(e);
        int k, c, r, sc, sr;
        if (hitTest(he->pos(), k, c, r, sc, sr)) {
            double v;
            const QString val = m_src[k]->value(c, r, sc, sr, v) ? QStringLiteral("%1 %2").arg(v, 0, 'f', 2).arg(m_src[k]->unit())
                                                                 : QStringLiteral("không có số liệu");
            QToolTip::showText(he->globalPos(), QStringLiteral("%1\n%2").arg(m_src[k]->pointName(c, r, sc, sr), val), this);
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
    // PSU và TRSU: chỉ giữ chỗ. Thay PlaceholderHeatSource bằng nguồn thật khi có số liệu nhiệt.
    m_sources.push_back(std::make_unique<PlaceholderHeatSource>(QStringLiteral("PSU"), QStringLiteral("PSU"), 5));
    m_sources.push_back(std::make_unique<PlaceholderHeatSource>(QStringLiteral("TRSU"), QStringLiteral("TRSU"), 1));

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
    m_view->setSources({m_sources[0].get(), m_sources[1].get(), m_sources[2].get()});

    auto *info = new QHBoxLayout;
    info->addWidget(m_hotLabel, 1);
    info->addWidget(m_statLabel);
    info->addSpacing(16);
    info->addWidget(m_legendLo);
    info->addWidget(m_legend);
    info->addWidget(m_legendHi);

    auto *l = new QVBoxLayout(this);
    l->addLayout(info);
    l->addWidget(m_view, 1);

    connect(m_view, &HeatmapView::cellClicked, this, [this](int section, int col, int row) {
        if (section == 0) emit trbClicked(col, row);   // lưới TRB: cột = MB, hàng = TRB
    });
    refresh();
}

void HeatmapPage::refresh()
{
    const QString unit = m_sources[0]->unit();
    HeatPoint hot;
    double lo = 0, hi = 0;
    int n = 0;
    const bool any = m_view->scan(&hot, &lo, &hi, &n);

    // Thang màu luôn tự động: mặc định 20-80 °C, mở rộng khi có điểm thấp hơn / cao hơn (có thể vượt 100 °C).
    double rlo = 20, rhi = 80;
    if (any) {
        rlo = qMin(rlo, std::floor(lo));
        rhi = qMax(rhi, std::ceil(hi));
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
    const HeatSource *hs = m_sources[hot.section].get();
    m_hotLabel->setText(QStringLiteral("Điểm nóng nhất: %1 %2  —  %3")
                            .arg(hot.value, 0, 'f', 2).arg(unit, hs->pointName(hot.col, hot.row, hot.subCol, hot.subRow)));
    m_statLabel->setText(QStringLiteral("Thấp nhất %1 %3 · %2 điểm đo").arg(lo, 0, 'f', 2).arg(n).arg(unit));
    m_view->setHighlight(true, hot);
}

} // namespace ui
