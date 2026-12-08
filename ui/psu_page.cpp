#include "psu_page.h"
#include "../proto/psu_address.h"
#include "overview_grid.h"
#include "status_pill.h"
#include "theme.h"
#include "time_text.h"
#include "../proto/psu_control_proto.h"
#include "../proto/psu_monitor_proto.h"
#include <QCheckBox>
#include <QDialog>
#include <QFrame>
#include <QMouseEvent>
#include <functional>
#include <QDateTime>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>

namespace ui {

using namespace proto;
using model::Status;

namespace {
const QString kDash = QStringLiteral("--");

QTableWidget *makeTable(int rows, const QStringList &columns, const QStringList &rowLabels)
{
    auto *t = new QTableWidget(rows, columns.size());
    t->setHorizontalHeaderLabels(columns);
    t->setVerticalHeaderLabels(rowLabels);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    t->setSelectionMode(QAbstractItemView::NoSelection);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    t->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns.size(); ++c) {
            auto *it = new QTableWidgetItem(kDash);
            it->setTextAlignment(Qt::AlignCenter);
            t->setItem(r, c, it);
        }
    return t;
}
}

namespace {
// Chỉ thị một nhóm trip: tên nhóm và số bit trip đang set (đỏ khi > 0, xám khi 0, gạch ngang khi chưa có dữ liệu). Bấm để xem chi tiết.
class TripChip : public QFrame {
public:
    explicit TripChip(const QString &name, QWidget *parent = nullptr) : QFrame(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setFrameShape(QFrame::StyledPanel);
        auto *l = new QHBoxLayout(this);
        l->setContentsMargins(8, 3, 4, 3);
        l->setSpacing(6);
        m_name = new QLabel(name);
        m_badge = new QLabel;
        m_badge->setAlignment(Qt::AlignCenter);
        m_badge->setMinimumWidth(24);
        l->addWidget(m_name);
        l->addWidget(m_badge);
        setCount(-1);
    }
    void setCount(int n)
    {
        m_badge->setText(n < 0 ? kDash : QString::number(n));
        const bool trip = n > 0;
        setStyleSheet(trip ? QStringLiteral("TripChip { background:#FEE2E2; border:1px solid #E24B4A; border-radius:6px; }")
                           : QStringLiteral("TripChip { background:#F1EFE8; border:1px solid #D3D1C7; border-radius:6px; }"));
        m_badge->setStyleSheet(trip ? QStringLiteral("background:#E24B4A; color:#ffffff; font-weight:bold; border-radius:8px; padding:0 6px;")
                                    : QStringLiteral("background:#D3D1C7; color:#444441; border-radius:8px; padding:0 6px;"));
        setToolTip(n < 0 ? QStringLiteral("Chưa có dữ liệu") : QStringLiteral("%1: %2 bit trip đang set. Bấm để xem chi tiết.").arg(m_name->text()).arg(n));
    }
    std::function<void()> onClick;

protected:
    void mousePressEvent(QMouseEvent *e) override { if (e->button() == Qt::LeftButton && onClick) onClick(); }

private:
    QLabel *m_name, *m_badge;
};
}

PsuPage::PsuPage(const AppContext &ctx, QWidget *parent)
    : QWidget(parent), m_ctx(ctx), m_addr(ctx.psuStore->firstAddr())
{
    auto *head = new QHBoxLayout;
    for (int i = 0; i < ctx.psuStore->count(); ++i) {
        const int addr = ctx.psuStore->firstAddr() + i;
        auto *b = new QPushButton(QStringLiteral("PSU %1").arg(proto::psuaddr::displayNo(addr)));
        connect(b, &QPushButton::clicked, this, [this, addr] { setDevice(addr); });
        m_selectors << b;
        head->addWidget(b);
    }
    m_pill = new StatusPill;
    m_status = new QLabel;
    theme::setRole(m_status, "muted");
    head->addSpacing(12);
    head->addWidget(m_pill);
    head->addWidget(m_status, 1);

    auto *body = new QHBoxLayout;
    body->addWidget(buildMonitor(), 1);
    body->addWidget(buildControl());

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(theme::kSpace);
    layout->addLayout(head);
    layout->addLayout(body, 1);
    refresh();
}

QWidget *PsuPage::buildMonitor()
{
    auto titled = [](const QString &title, QWidget *content) {
        auto *g = new QGroupBox(title);
        auto *l = new QVBoxLayout(g);
        l->addWidget(content);
        return g;
    };

    QStringList clusterRows;
    for (int f = 0; f < psumon::kClusterFields; ++f) clusterRows << psumon::clusterFieldLabel(f);
    QStringList clusters;
    for (int c = 1; c <= psumon::kNumCluster; ++c) clusters << QStringLiteral("Cụm %1").arg(c);
    m_cluster = makeTable(psumon::kClusterFields, clusters, clusterRows);

    QStringList supplyRows;
    for (int i = 0; i < psumon::kNumSupply; ++i) supplyRows << psumon::supplyLabel(i);
    m_supply = makeTable(psumon::kNumSupply, {QStringLiteral("Giá trị")}, supplyRows);

    auto valueRow = [](int n, QList<QLabel *> &out, const QStringList &prefixes) {
        auto *w = new QWidget;
        auto *l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        for (int i = 0; i < n; ++i) {
            if (!prefixes.isEmpty()) l->addWidget(new QLabel(prefixes.at(i)));
            auto *v = new QLabel(kDash);
            v->setMinimumWidth(26);
            v->setAlignment(Qt::AlignCenter);
            v->setFrameShape(QFrame::StyledPanel);
            out << v;
            l->addWidget(v);
        }
        l->addStretch(1);
        return w;
    };
    QStringList rtcNames;
    for (int i = 0; i < psumon::kNumRtc; ++i) rtcNames << psumon::rtcLabel(i);

    auto *flags = new QGroupBox(QStringLiteral("Thời gian và trip"));
    auto *form = new QFormLayout(flags);
    form->addRow(QStringLiteral("RTC (thô)"), valueRow(psumon::kNumRtc, m_rtc, rtcNames));
    // Trip code theo nhóm: mỗi nhóm một chỉ thị kèm số bit trip đang set; bấm để xem bảng chi tiết (tên từng bit, chỉ bit có ý nghĩa).
    auto *chips = new QWidget;
    auto *cl = new QHBoxLayout(chips);
    cl->setContentsMargins(0, 0, 0, 0);
    for (int cat = 0; cat < psumon::kNumTripCategories; ++cat) {
        auto *chip = new TripChip(psumon::tripCategoryName(cat));
        chip->onClick = [this, cat] { showTripDetail(cat); };
        m_tripChips << chip;
        cl->addWidget(chip);
    }
    auto *other = new TripChip(QStringLiteral("Khác"));      // bit set nhưng chưa gán ý nghĩa: chỉ hiện khi có
    other->onClick = [this] { showTripDetail(psumon::kNumTripCategories); };
    m_otherChip = other;
    m_otherChip->hide();
    cl->addWidget(m_otherChip);
    cl->addStretch(1);
    form->addRow(QStringLiteral("Trip code"), chips);

    auto *tables = new QHBoxLayout;
    tables->addWidget(titled(QStringLiteral("4 cụm DCM"), m_cluster), 3);
    tables->addWidget(titled(QStringLiteral("Nguồn phụ (Supply, đã dịch phải 4 bit)"), m_supply), 1);

    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->addLayout(tables, 1);
    l->addWidget(flags);
    return w;
}

QWidget *PsuPage::buildControl()
{
    auto *ctl = new QGroupBox(QStringLiteral("Điều khiển"));
    auto *form = new QFormLayout(ctl);
    for (int c = 0; c < 4; ++c) {
        m_cluster4 << new QCheckBox(QStringLiteral("Bật cụm %1 (chân EN %1)").arg(c + 1));
        form->addRow(m_cluster4.last());
    }
    m_clearTrip = new QCheckBox(QStringLiteral("Clear trip (PSU xóa hết trip code)"));
    form->addRow(m_clearTrip);
    auto *send = new QPushButton(QStringLiteral("Gửi lệnh điều khiển"));
    form->addRow(send);
    connect(send, &QPushButton::clicked, this, &PsuPage::sendControl);

    // Trạng thái firmware theo từng cụm (an toàn, chân EN, số lần trip) + và slot; đặt ở cột phải để bảng DCM giữ đủ chiều cao.
    auto *st = new QGroupBox(QStringLiteral("Trạng thái PSU"));
    auto *fl = new QGridLayout(st);
    fl->setVerticalSpacing(4);
    auto card = [&](QList<QLabel *> &out, int minW) {
        auto *v = new QLabel(kDash);
        v->setAlignment(Qt::AlignCenter);
        v->setFrameShape(QFrame::StyledPanel);
        v->setMinimumWidth(minW);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        out << v;
        return v;
    };
    const char *cols[] = {"An toàn", "Chân EN", "FT", "Số trip"};
    for (int k = 0; k < 4; ++k) {
        auto *h = new QLabel(QString::fromUtf8(cols[k]));
        h->setAlignment(Qt::AlignCenter);
        theme::setRole(h, "muted");
        fl->addWidget(h, 0, k + 1);
        fl->setColumnStretch(k + 1, 1);
    }
    for (int c = 0; c < psumon::kNumCluster; ++c) {
        auto *name = new QLabel(QStringLiteral("Cụm %1").arg(c + 1));
        theme::setRole(name, "muted");
        fl->addWidget(name, c + 1, 0);
        fl->addWidget(card(m_safe, 70), c + 1, 1);
        fl->addWidget(card(m_en, 50), c + 1, 2);
        fl->addWidget(card(m_ft, 40), c + 1, 3);
        fl->addWidget(card(m_tripCount, 40), c + 1, 4);
    }
    auto *slotName = new QLabel(QStringLiteral("Slot"));
    theme::setRole(slotName, "muted");
    fl->addWidget(slotName, psumon::kNumCluster + 1, 0, 1, 2);
    fl->addWidget(card(m_fw, 30), psumon::kNumCluster + 1, 2);
    theme::addShadow(st);

    // Trip gần nhất (nguyên nhân giữ lại sau ClearTrip) và xác nhận trip phía giao diện.
    auto *tr = new QGroupBox(QStringLiteral("Trip gần nhất (từ lúc PSU reset)"));
    auto *tl = new QVBoxLayout(tr);
    for (int c = 0; c < psumon::kNumCluster; ++c) {
        auto *l = new QLabel(kDash);
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_cause << l;
        tl->addWidget(l);
    }
    m_tripBanner = new QLabel;
    m_tripBanner->setWordWrap(true);
    m_tripBanner->setStyleSheet(QStringLiteral("background:#FEE2E2; color:#B91C1C; font-weight:bold; padding:4px;"));
    m_ack = new QPushButton(QStringLiteral("Xác nhận trip"));
    m_ack->setToolTip(QStringLiteral("Tắt cảnh báo trip mới trên giao diện (không gửi gì tới PSU; Clear trip là lệnh riêng)."));
    connect(m_ack, &QPushButton::clicked, this, [this] { m_ctx.psuStore->acknowledgeTrips(m_addr); refresh(); });
    tl->addWidget(m_tripBanner);
    tl->addWidget(m_ack);
    theme::addShadow(tr);

    // Liên lạc và lệnh của PSU: bộ đếm chỉ xem theo độ tăng.
    auto *sys = new QGroupBox(QStringLiteral("Lệnh và liên lạc"));
    auto *sf = new QFormLayout(sys);
    const char *sysNames[] = {"Lệnh cuối", "Kết quả", "Số lệnh nhận", "rx_badcrc", "tx_skipped", "Uptime", "Giao thức"};
    for (const char *n : sysNames) {
        auto *v = new QLabel(kDash);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_sys << v;
        sf->addRow(QString::fromUtf8(n), v);
    }
    theme::addShadow(sys);

    theme::addShadow(ctl);   // thẻ tĩnh
    auto *w = new QWidget;
    w->setFixedWidth(350);
    auto *l = new QVBoxLayout(w);
    l->setContentsMargins(4, 4, 4, 12);   // chừa chỗ cho bóng đổ
    l->addWidget(ctl);
    l->addWidget(st);
    l->addWidget(tr);
    l->addWidget(sys);
    l->addStretch(1);
    return w;
}

void PsuPage::setDevice(int addr)
{
    if (!m_ctx.psuStore->contains(addr)) return;
    m_addr = addr;
    // Điền sẵn các ô bật theo chân EN từng cụm firmware báo, để lệnh "Clear trip" không vô tình tắt nguồn đang bật.
    const model::PsuState &st = m_ctx.psuStore->psu(addr);
    if (st.frames > 0) {
        for (int c = 0; c < m_cluster4.size(); ++c) m_cluster4[c]->setChecked(psumon::enOn(st.values, c));
    }
    refresh();
}

void PsuPage::refresh()
{
    const model::PsuStore *store = m_ctx.psuStore;
    for (int i = 0; i < m_selectors.size(); ++i) {
        const int addr = store->firstAddr() + i;
        const Status st = store->psu(addr).status;
        QString style = QStringLiteral("background:%1; color:%2;")
                            .arg(OverviewGrid::statusColor(st).name(),
                                 st == Status::NoData ? QStringLiteral("#444441") : QStringLiteral("#ffffff"));
        if (addr == m_addr) style += QStringLiteral(" border:3px solid #185FA5; font-weight:bold;");
        m_selectors[i]->setStyleSheet(style);
    }

    const model::PsuState &s = store->psu(m_addr);
    const bool has = s.frames > 0;
    m_pill->setPill(QStringLiteral("PSU %1: %2%3").arg(proto::psuaddr::displayNo(m_addr)).arg(theme::statusMark(s.status) + (theme::statusMark(s.status).isEmpty() ? QString() : QStringLiteral(" ")),
                                                      statusText(s.status)),
                    OverviewGrid::statusColor(s.status), theme::statusTextColor(s.status));
    QString text;
    if (has)
        text = QStringLiteral("Cập nhật %1 trước · %2 bản tin")
                   .arg(elapsedText(QDateTime::currentMSecsSinceEpoch() - s.lastSeenMs)).arg(s.frames);
    if (s.status == Status::Lost) text += QStringLiteral(" · SỐ LIỆU BÊN DƯỚI LÀ SỐ LIỆU CŨ");
    m_status->setText(text);

    auto num = [](double v) { return QString::number(v, 'g', 10); };   // giá trị thô 24 bit không được hiện dạng 1.2e+06
    auto val = [&](int idx) { return has ? num(s.values.at(idx)) : kDash; };
    auto limitText = [&](int field) {
        const model::Limit l = m_ctx.psuThresholds->get(m_addr, 0, field);
        return l.isSet() ? QStringLiteral("Ngưỡng: %1 … %2").arg(num(l.min), num(l.max))
                         : QStringLiteral("Không có ngưỡng (chỉ hiển thị)");
    };
    auto fill = [&](QTableWidgetItem *it, int field) {
        it->setText(val(field));
        it->setToolTip(limitText(field));
        const bool bad = s.alarms.contains(field);
        it->setBackground(bad ? QBrush(QColor(0xEF9F27)) : QBrush());
        QFont font = it->font();
        font.setBold(bad);
        it->setFont(font);
    };
    for (int c = 0; c < psumon::kNumCluster; ++c)
        for (int f = 0; f < psumon::kClusterFields; ++f)
            fill(m_cluster->item(f, c), psumon::clusterField(c, psumon::ClusterField(f)));
    for (int i = 0; i < psumon::kNumSupply; ++i) {
        // Supply là thanh ghi INA228 (dữ liệu ở bit 23..4): hiện đã dịch phải 4 bit, dòng có dấu; tooltip giữ số thô và ngưỡng thô.
        QTableWidgetItem *it = m_supply->item(i, 0);
        const int field = psumon::kIdxSupply0 + i;
        fill(it, field);
        if (has) {
            it->setText(num(psumon::supplyShown(s.values.at(field))));
            it->setToolTip(QStringLiteral("Thô: %1 (dịch phải 4 bit để hiện)\n%2").arg(num(s.values.at(field)), limitText(field)));
        }
    }

    for (int i = 0; i < m_rtc.size(); ++i) m_rtc[i]->setText(val(psumon::kIdxRtc0 + i));
    if (has) {
        for (int c = 0; c < psumon::kNumCluster; ++c) {
            const int st = int(s.values.at(psumon::kIdxSafeState(c)));
            const bool en = psumon::enOn(s.values, c), ft = psumon::ftOn(s.values, c);
            m_safe[c]->setText(psumon::safeStateText(st));
            m_safe[c]->setStyleSheet(st == psumon::SafeTripped ? QStringLiteral("background:#E24B4A; color:#ffffff; font-weight:bold;")
                                     : st == psumon::SafeOn ? QStringLiteral("background:#639922; color:#ffffff;") : QString());
            m_en[c]->setText(en ? QStringLiteral("Bật") : QStringLiteral("Tắt"));
            m_en[c]->setToolTip(QStringLiteral("PWR_EN = %1 (byte 259, bit %2)").arg(en ? 1 : 0).arg(c));
            m_ft[c]->setText(ft ? QStringLiteral("Lỗi") : QStringLiteral("OK"));
            m_ft[c]->setStyleSheet(ft ? QStringLiteral("background:#E24B4A; color:#ffffff; font-weight:bold;") : QString());
            m_ft[c]->setToolTip(QStringLiteral("Chân FT của DCM cụm %1, mức tức thời (byte 259, bit %2; bản latch nằm trong trip byte)").arg(c + 1).arg(4 + c));
            m_tripCount[c]->setText(num(s.values.at(psumon::kIdxTripCount(c))));
            m_tripCount[c]->setToolTip(QStringLiteral("Tổng số lần trip từ lúc PSU reset (u16, tràn quay vòng); ClearTrip không xóa"));
            const int cause = int(s.values.at(psumon::kIdxCause(c)));
            const QString ct = psumon::causeText(cause);   // nguyên nhân DCM đã có "Cụm n:" ở đầu
            m_cause[c]->setText(QStringLiteral("%1%2%3").arg(ct.startsWith(QStringLiteral("Cụm")) ? QString() : QStringLiteral("Cụm %1: ").arg(c + 1), ct,
                                    store->tripUnacked(m_addr, c) ? QStringLiteral("  ← MỚI") : QString()));
            m_cause[c]->setToolTip(QStringLiteral("Mã nguyên nhân %1 = (byte - 228) × 8 + bit; là bit có id nhỏ nhất đang set khi trip được phân loại, không nhất thiết bit xảy ra sớm nhất. Giữ lại sau ClearTrip.").arg(cause));
        }
        const int slot = int(s.values.at(psumon::kIdxSlot));
        m_fw[0]->setText(slot == 'A' || slot == 'R' ? QString(QChar(slot)) : QStringLiteral("?"));
        const quint32 up = quint32(s.values.at(psumon::kIdxUptime));
        m_sys[0]->setText(psumon::lastCmdText(int(s.values.at(psumon::kIdxLastCmd))));
        m_sys[1]->setText(psumon::lastResultText(int(s.values.at(psumon::kIdxLastResult))));
        m_sys[2]->setText(num(s.values.at(psumon::kIdxCmdCount)));
        m_sys[3]->setText(QStringLiteral("%1 (+%2)").arg(num(s.values.at(psumon::kIdxRxBadCrc))).arg(store->rxBadCrcDelta(m_addr)));
        m_sys[4]->setText(QStringLiteral("%1 (+%2)").arg(num(s.values.at(psumon::kIdxTxSkipped))).arg(store->txSkippedDelta(m_addr)));
        m_sys[5]->setText(QStringLiteral("%1 g %2 p %3 s").arg(up / 3600).arg(up / 60 % 60).arg(up % 60));
        m_sys[6]->setText(QStringLiteral("PROTO_REV %1").arg(int(s.values.at(psumon::kIdxProtoRev))));
        m_sys[3]->setToolTip(QStringLiteral("Số trong ngoặc là độ tăng từ lúc app thấy PSU này (hoặc từ lần PSU reset gần nhất)"));
        m_sys[4]->setToolTip(m_sys[3]->toolTip());
        const bool unacked = store->anyTripUnacked(m_addr);
        m_tripBanner->setVisible(unacked);
        m_ack->setVisible(unacked);
        if (unacked) m_tripBanner->setText(QStringLiteral("Có trip mới chưa xác nhận. PSU chỉ giữ trip tới ClearTrip; cảnh báo này giữ tới khi bạn bấm Xác nhận."));
    } else {
        for (QList<QLabel *> *g : {&m_safe, &m_en, &m_ft, &m_tripCount, &m_fw, &m_sys, &m_cause})
            for (QLabel *l : *g) { l->setText(kDash); l->setToolTip({}); l->setStyleSheet({}); }
        m_tripBanner->hide();
        m_ack->hide();
    }
    for (int cat = 0; cat < m_tripChips.size(); ++cat)
        static_cast<TripChip *>(m_tripChips[cat])->setCount(has ? psumon::tripCategoryActive(s.values, cat) : -1);
    const int other = has ? int(psumon::tripUnassignedSet(s.values).size()) : 0;
    m_otherChip->setVisible(other > 0);
    static_cast<TripChip *>(m_otherChip)->setCount(other);
    if (m_tripDialog && m_tripDialog->isVisible()) fillTripDetail();
}

// Bảng chi tiết trip của một nhóm: mọi bit có ý nghĩa (đang set được tô đỏ), kèm tên; cập nhật theo bản tin mới khi đang mở.
void PsuPage::showTripDetail(int cat)
{
    m_tripCat = cat;
    if (!m_tripDialog) {
        m_tripDialog = new QDialog(this);
        auto *l = new QVBoxLayout(m_tripDialog);
        m_tripHead = new QLabel;
        m_tripTable = new QTableWidget(0, 4);
        m_tripTable->setHorizontalHeaderLabels({QStringLiteral("Trip byte"), QStringLiteral("Bit"), QStringLiteral("Ý nghĩa"), QStringLiteral("Trạng thái")});
        m_tripTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_tripTable->setSelectionMode(QAbstractItemView::NoSelection);
        m_tripTable->verticalHeader()->hide();
        m_tripTable->horizontalHeader()->setStretchLastSection(true);
        auto *note = new QLabel(QStringLiteral("Trip latch: giữ tới khi gửi Clear trip. Bảng cập nhật theo bản tin giám sát khi đang mở."));
        theme::setRole(note, "muted");
        l->addWidget(m_tripHead);
        l->addWidget(m_tripTable, 1);
        l->addWidget(note);
        m_tripDialog->resize(640, 460);
    }
    fillTripDetail();
    m_tripDialog->show();
    m_tripDialog->raise();
}

void PsuPage::fillTripDetail()
{
    const model::PsuState &s = m_ctx.psuStore->psu(m_addr);
    const bool has = s.frames > 0;
    const bool other = m_tripCat >= psumon::kNumTripCategories;
    const QString name = other ? QStringLiteral("Khác (bit chưa gán ý nghĩa)") : psumon::tripCategoryName(m_tripCat);
    QList<psumon::TripBit> bits = other ? (has ? psumon::tripUnassignedSet(s.values) : QList<psumon::TripBit>()) : psumon::tripCategoryBits(m_tripCat);
    int active = 0;
    m_tripTable->setRowCount(bits.size());
    for (int r = 0; r < bits.size(); ++r) {
        const psumon::TripBit &b = bits.at(r);
        const bool on = has && (int(s.values.at(psumon::kIdxTrip0 + b.byte)) >> b.bit & 1);
        active += on;
        const QString cells[4] = {QStringLiteral("TRIP%1 (byte %2)").arg(b.byte + 1).arg(228 + b.byte), QString::number(b.bit), b.name,
                                  !has ? kDash : on ? QStringLiteral("TRIP") : QStringLiteral("OK")};
        for (int c = 0; c < 4; ++c) {
            auto *it = new QTableWidgetItem(cells[c]);
            if (c != 2) it->setTextAlignment(Qt::AlignCenter);
            if (on) { it->setBackground(QColor(0xF7C1C1)); QFont f = it->font(); f.setBold(true); it->setFont(f); }
            m_tripTable->setItem(r, c, it);
        }
    }
    m_tripTable->resizeColumnsToContents();
    m_tripHead->setText(QStringLiteral("PSU %1 · %2: %3 bit trip đang set / %4 bit").arg(proto::psuaddr::displayNo(m_addr)).arg(name).arg(active).arg(bits.size()));
    m_tripDialog->setWindowTitle(QStringLiteral("Trip code · PSU %1 · %2").arg(proto::psuaddr::displayNo(m_addr)).arg(name));
}

void PsuPage::sendControl()
{
    const model::PsuState &st = m_ctx.psuStore->psu(m_addr);
    const bool known = st.frames > 0;
    quint8 mask = 0;
    for (int c = 0; c < m_cluster4.size(); ++c) if (m_cluster4.at(c)->isChecked()) mask |= quint8(1 << c);
    const bool on = mask != 0, clear = m_clearTrip->isChecked();
    auto state = [&](int c) { return known ? int(st.values.at(psumon::kIdxSafeState(c))) : -1; };

    // Firmware APSU: TRIPPED từ chối lệnh bật cho tới khi Clear trip (và lệnh bật phải ở khung sau Clear trip).
    QStringList needClear;
    bool twoStep = false;
    for (int c = 0; c < 4; ++c) {
        if (!(mask >> c & 1)) continue;
        if (state(c) == psumon::SafeTripped) { if (clear) twoStep = true; else needClear << QString::number(c + 1); }
    }
    if (!needClear.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Điều khiển PSU"),
                             QStringLiteral("PSU %1 cụm %2 đang TRIPPED: lệnh bật bị từ chối cho tới khi Clear trip. Hãy chọn Clear trip rồi gửi lại.")
                                 .arg(proto::psuaddr::displayNo(m_addr)).arg(needClear.join(QStringLiteral(", "))));
        return;
    }

    // PSU là nguồn công suất nên luôn cho người vận hành xem lại trước khi gửi.
    QString text = QStringLiteral("Gửi tới PSU %1:\n  • %2").arg(proto::psuaddr::displayNo(m_addr)).arg(on ? QStringLiteral("BẬT chân EN cụm: %1").arg([&] { QStringList l; for (int c = 0; c < 4; ++c) if (mask >> c & 1) l << QString::number(c + 1); return l.join(QStringLiteral(", ")); }()) : QStringLiteral("TẮT nguồn"));
    if (clear) text += QStringLiteral("\n  • Clear trip");
    if (twoStep) text += QStringLiteral("\n\nPSU có cụm đang TRIPPED: app gửi Clear trip trước, rồi gửi lệnh bật ở khung sau.");
    if (QMessageBox::question(this, QStringLiteral("Điều khiển PSU"), text) != QMessageBox::Yes) return;

    if (twoStep) {
        m_ctx.psuControl->sendClearTripThenOn(m_addr, mask);
    } else {
        psuctl::ControlCmd c;
        c.clusterMask = mask;
        c.clearTrip = clear;
        m_ctx.psuControl->sendControl(m_addr, c);
    }
    m_clearTrip->setChecked(false); // lệnh một lần
}

} // namespace ui
