#include "beam_eth_page.h"
#include "log_filter.h"
#include "plot_widget.h"
#include "theme.h"
#include "../proto/gateway_header_proto.h"
#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QUrl>
#include <QSignalBlocker>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTime>
#include <QTimer>

namespace ui {

using namespace proto::beameth;
using State = core::Transport::State;

namespace {
QDoubleSpinBox *angleBox()
{
    auto *b = new QDoubleSpinBox;
    b->setDecimals(1);                        // một chữ số sau dấu phẩy; bản tin gửi giá trị x 10
    b->setRange(kAngleMin, kAngleMax);
    b->setSingleStep(0.1);
    b->setAlignment(Qt::AlignRight);
    return b;
}
}

BeamEthPage::BeamEthPage(const AppContext &ctx, QWidget *parent) : QWidget(parent), m_ctx(ctx)
{
    // Ba cột ứng với ba mode (byte 10 của MODE = 01, 10, 11); mỗi cột nhập Esp, Beta, Freq, Mode riêng.
    auto *form = new QGroupBox(QStringLiteral("Bản tin beam"));
    auto *g = new QGridLayout(form);
    const QStringList rows{QStringLiteral("Esp"), QStringLiteral("Beta"), QStringLiteral("Freq"), QStringLiteral("Mode")};
    for (int r = 0; r < rows.size(); ++r) g->addWidget(new QLabel(rows.at(r)), r + 1, 0);
    for (int k = 0; k < kFrameCount; ++k) {
        auto *title = new QLabel(QStringLiteral("Mode %1").arg(modeByte(k), 2, 16, QLatin1Char('0')).toUpper());
        title->setAlignment(Qt::AlignCenter);
        QFont tf = title->font();
        tf.setBold(true);
        title->setFont(tf);
        g->addWidget(title, 0, k + 1);

        m_esp[k] = angleBox();
        m_beta[k] = angleBox();
        m_freq[k] = new QSpinBox;
        m_freq[k]->setRange(0, kFreqMax);
        m_freq[k]->setSuffix(QStringLiteral(" MHz"));
        m_freq[k]->setAlignment(Qt::AlignRight);
        m_modeValue[k] = new QSpinBox;
        m_modeValue[k]->setRange(0, kModeValueMax);
        m_modeValue[k]->setAlignment(Qt::AlignRight);
        m_esp[k]->setToolTip(QStringLiteral("Số thập phân có dấu, một chữ số sau dấu phẩy; bản tin gửi giá trị x 10 (16 bit có dấu)"));
        m_beta[k]->setToolTip(m_esp[k]->toolTip());
        m_freq[k]->setToolTip(QStringLiteral("Tần số, đơn vị MHz, số nguyên"));
        m_modeValue[k]->setToolTip(QStringLiteral("Byte 9 của MODE trong khung này; byte 10 do chương trình đặt = %1")
                                       .arg(modeByte(k), 2, 16, QLatin1Char('0')).toUpper());
        g->addWidget(m_esp[k], 1, k + 1);
        g->addWidget(m_beta[k], 2, k + 1);
        g->addWidget(m_freq[k], 3, k + 1);
        g->addWidget(m_modeValue[k], 4, k + 1);
        g->setColumnStretch(k + 1, 1);
        for (QAbstractSpinBox *b : {static_cast<QAbstractSpinBox *>(m_esp[k]), static_cast<QAbstractSpinBox *>(m_beta[k]),
                                    static_cast<QAbstractSpinBox *>(m_freq[k]), static_cast<QAbstractSpinBox *>(m_modeValue[k])}) {
            b->setMinimumWidth(130);
            if (auto *d = qobject_cast<QDoubleSpinBox *>(b)) connect(d, &QDoubleSpinBox::valueChanged, this, &BeamEthPage::updatePreview);
            else connect(static_cast<QSpinBox *>(b), &QSpinBox::valueChanged, this, &BeamEthPage::updatePreview);
        }
    }

    m_preview = new QLabel;
    m_preview->setFont(QFont(QStringLiteral("monospace")));
    m_preview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_preview->setWordWrap(true);
    m_send = new QPushButton(QStringLiteral("Gửi bản tin beam"));
    m_result = new QLabel;
    theme::setRole(m_result, "muted");
    auto *sendRow = new QHBoxLayout;
    m_periodic = new QCheckBox(QStringLiteral("Gửi liên tục, chu kỳ"));
    m_periodMs = new QSpinBox;
    m_periodMs->setRange(1, 60000);
    m_periodMs->setValue(10);
    m_periodMs->setSuffix(QStringLiteral(" ms"));
    m_timer = new QTimer(this);
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, [this] { send(true); });
    connect(m_periodMs, &QSpinBox::valueChanged, this, [this](int ms) { if (m_timer->isActive()) m_timer->setInterval(ms); });   // đổi chu kỳ khi đang chạy có hiệu lực ngay
    connect(m_periodic, &QCheckBox::toggled, this, [this](bool on) {
        if (!on && m_timer->isActive()) stopPeriodic(QStringLiteral("tắt chế độ gửi liên tục"));
        m_send->setText(on ? QStringLiteral("Bắt đầu gửi") : QStringLiteral("Gửi bản tin beam"));
    });
    m_apply = new QPushButton(QStringLiteral("Áp dụng"));
    m_apply->setToolTip(QStringLiteral("Khi đang gửi liên tục, giá trị sửa chỉ được gửi đi sau khi bấm nút này (sửa nhiều ô rồi áp dụng một lần)."));
    m_apply->setEnabled(false);
    connect(m_apply, &QPushButton::clicked, this, &BeamEthPage::applyPending);
    sendRow->addWidget(m_send);
    sendRow->addWidget(m_apply);
    sendRow->addWidget(m_periodic);
    sendRow->addWidget(m_periodMs);
    sendRow->addWidget(m_result, 1);
    connect(m_send, &QPushButton::clicked, this, &BeamEthPage::onSendClicked);

    auto *l = new QVBoxLayout(this);
    m_hint = new QLabel(QStringLiteral("Chưa kết nối đường giám sát (Ethernet tới Gateway): bấm thẻ kết nối ở góc trên bên trái để nhập IP, cổng và kết nối. Bản tin beam đi chung đường này."));
    theme::setRole(m_hint, "muted");
    l->addWidget(m_hint);
    l->addWidget(form);
    l->addWidget(new QLabel(QStringLiteral("Bản tin sẽ gửi (hex):")));
    l->addWidget(m_preview);
    l->addLayout(sendRow);
    l->addWidget(buildReceivePanel());
    l->addStretch(1);

    connect(ctx.monitorLink, &core::Link::stateChanged, this, &BeamEthPage::showState);   // beam đi chung đường giám sát (Ethernet tới Gateway)
    showState(State::Closed);
    updatePreview();
}

namespace {
const QColor kModeColor[kFrameCount] = {QColor(0x378ADD), QColor(0xEF9F27), QColor(0x639922)};
}

// Chế độ Normal: RDPU gửi beam qua RS422 cho ACTL, ACTL forward lên PC qua Ethernet. Phần này bóc tách và vẽ lại theo thời gian.
QWidget *BeamEthPage::buildReceivePanel()
{
    auto *box = new QGroupBox(QStringLiteral("Beam nhận từ ACTL (RDPU → RS422 → ACTL → Ethernet)"));
    m_rxStatus = new QLabel;
    theme::setRole(m_rxStatus, "muted");
    m_rxLatest = new QLabel;
    m_rxLatest->setFont(QFont(QStringLiteral("monospace")));

    m_window = new QComboBox;
    m_window->addItem(QStringLiteral("30 giây"), 30'000);
    m_window->addItem(QStringLiteral("2 phút"), 120'000);
    m_window->addItem(QStringLiteral("10 phút"), 600'000);
    m_window->addItem(QStringLiteral("Toàn bộ"), 0);
    m_follow = new QCheckBox(QStringLiteral("Theo thời gian thực"));
    m_follow->setChecked(true);
    m_follow->setToolTip(QStringLiteral("Bỏ tích (hoặc kéo / lăn chuột trên đồ thị) để xem lại đoạn cũ; nhấp đúp vào đồ thị để quay lại theo thời gian thực."));
    auto *clear = new QPushButton(QStringLiteral("Xóa đồ thị"));
    theme::setRole(clear, "secondary");
    clear->setToolTip(QStringLiteral("Chỉ xóa dữ liệu đang vẽ; file log CSV không bị ảnh hưởng."));
    m_rxLog = new QLabel;
    theme::setRole(m_rxLog, "muted");
    auto *openLog = new QPushButton(QStringLiteral("Mở thư mục log beam"));
    theme::setRole(openLog, "secondary");
    connect(openLog, &QPushButton::clicked, this, [this] {
        if (!m_ctx.beamLogger) return;
        QDir().mkpath(m_ctx.beamLogger->dir());
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_ctx.beamLogger->dir()));
    });
    openLog->setEnabled(m_ctx.beamLogger != nullptr);

    auto *bar = new QHBoxLayout;
    bar->addWidget(new QLabel(QStringLiteral("Cửa sổ:")));
    bar->addWidget(m_window);
    bar->addWidget(m_follow);
    bar->addSpacing(12);
    for (int k = 0; k < kFrameCount; ++k) {
        m_modeShow[k] = new QCheckBox(QStringLiteral("Mode %1").arg(modeByte(k), 2, 16, QLatin1Char('0')).toUpper());
        m_modeShow[k]->setChecked(true);
        m_modeShow[k]->setStyleSheet(QStringLiteral("QCheckBox { color: %1; font-weight: bold; }").arg(kModeColor[k].name()));
        bar->addWidget(m_modeShow[k]);
        connect(m_modeShow[k], &QCheckBox::toggled, this, [this] { refreshReceive(); });
    }
    bar->addStretch(1);
    bar->addWidget(openLog);
    bar->addWidget(clear);

    m_plotEsp = new PlotWidget;
    m_plotBeta = new PlotWidget;
    m_plotFreq = new PlotWidget;
    m_plotEsp->setTitle(QStringLiteral("Esp (°)"));
    m_plotBeta->setTitle(QStringLiteral("Beta (°)"));
    m_plotFreq->setTitle(QStringLiteral("Freq (MHz)"));
    const QList<PlotWidget *> plots{m_plotEsp, m_plotBeta, m_plotFreq};
    for (PlotWidget *p : plots) {
        p->setMinimumHeight(170);
        // Kéo / lăn chuột ở một đồ thị: ngừng theo thời gian thực và đồng bộ khoảng nhìn cho cả ba.
        connect(p, &PlotWidget::rangeChanged, this, [this, plots, p](qint64 t0, qint64 t1) {
            if (m_follow->isChecked()) { QSignalBlocker b(m_follow); m_follow->setChecked(false); }
            for (PlotWidget *q : plots) if (q != p) q->setRange(t0, t1);
        });
        connect(p, &PlotWidget::resetRequested, this, [this] { m_follow->setChecked(true); refreshReceive(); });
        connect(p, &PlotWidget::cursorChanged, this, [plots, p](qint64 t) { for (PlotWidget *q : plots) if (q != p) q->setCursorTime(t); });
    }
    connect(m_follow, &QCheckBox::toggled, this, [this] { refreshReceive(); });
    connect(m_window, &QComboBox::currentIndexChanged, this, [this] { m_follow->setChecked(true); refreshReceive(); });
    connect(clear, &QPushButton::clicked, this, [this] { m_ctx.beamMonitor->clear(); });

    auto *l = new QVBoxLayout(box);
    l->addWidget(m_rxStatus);
    l->addWidget(m_rxLog);
    l->addLayout(bar);
    l->addWidget(m_rxLatest);
    for (PlotWidget *p : plots) l->addWidget(p);

    m_rxTimer = new QTimer(this);
    connect(m_rxTimer, &QTimer::timeout, this, [this] { if (isVisible()) refreshReceive(); });
    m_rxTimer->start(300);
    connect(m_ctx.beamMonitor, &services::BeamMonitor::cleared, this, [this] { refreshReceive(); });
    refreshReceive();
    return box;
}

void BeamEthPage::refreshReceive()
{
    const services::BeamMonitor *bm = m_ctx.beamMonitor;
    QVector<PlotLine> esp, beta, freq;
    qint64 first = 0, last = 0;
    QStringList latest;
    for (int k = 0; k < kFrameCount; ++k) {
        const auto &s = bm->series(k);
        const QString name = QStringLiteral("Mode %1").arg(modeByte(k), 2, 16, QLatin1Char('0')).toUpper();
        if (!s.t.isEmpty()) {
            first = first ? qMin(first, s.t.first()) : s.t.first();
            last = qMax(last, s.t.last());
            latest << QStringLiteral("[%1] Esp %2  Beta %3  Freq %4 MHz  Mode %5").arg(name.right(2))
                          .arg(s.esp.last(), 7, 'f', 1).arg(s.beta.last(), 7, 'f', 1).arg(int(s.freq.last()), 5).arg(s.modeValue);
        }
        if (!m_modeShow[k]->isChecked()) continue;
        auto line = [&](const QVector<double> &v) { return PlotLine{name, kModeColor[k], s.t, v, 10'000}; };
        esp << line(s.esp);
        beta << line(s.beta);
        freq << line(s.freq);
    }
    m_plotEsp->setLines(esp);
    m_plotBeta->setLines(beta);
    m_plotFreq->setLines(freq);
    if (m_follow->isChecked() && last) {
        const int win = m_window->currentData().toInt();
        const qint64 t0 = win ? qMax(first, last - win) : first, t1 = qMax(last, t0 + 1000);   // mép phải bám bản tin mới nhất
        for (PlotWidget *p : {m_plotEsp, m_plotBeta, m_plotFreq}) p->setRange(t0, t1);
    }
    if (!m_ctx.beamLogger) m_rxLog->setText(QStringLiteral("Log beam: tắt (log/enabled = false)."));
    else if (!m_ctx.beamLogger->recording()) m_rxLog->setText(QStringLiteral("Log beam: đang dừng (theo nút \"Ghi log\" ở thanh trên), không ghi bản tin nhận được."));
    else m_rxLog->setText(m_ctx.beamLogger->currentFile().isEmpty()
                              ? QStringLiteral("Log beam: sẵn sàng, file CSV tạo khi có bản tin đầu tiên (%1).").arg(m_ctx.beamLogger->dir())
                              : QStringLiteral("Log beam: đang ghi %1 (%2 dòng từ lúc mở app).").arg(m_ctx.beamLogger->currentFile()).arg(m_ctx.beamLogger->rows()));
    m_rxLatest->setText(latest.isEmpty() ? QString() : latest.join(QLatin1Char('\n')));
    if (!bm->frames()) {
        m_rxStatus->setText(QStringLiteral("Chưa nhận bản tin beam nào từ ACTL. Chế độ Normal: RDPU gửi qua RS422, ACTL forward lên đường Ethernet này (AB CD 05 LEN + 42 byte)."));
    } else {
        const qint64 ago = QDateTime::currentMSecsSinceEpoch() - bm->lastMs();
        m_rxStatus->setText(QStringLiteral("Đã nhận %1 bản tin, %2 khung con lỗi (CRC / đuôi / mode). Bản tin gần nhất cách đây %3 s.")
                                .arg(bm->frames()).arg(bm->badSubFrames()).arg(ago / 1000.0, 0, 'f', 1));
    }
}

Params BeamEthPage::params() const
{
    Params p;
    for (int k = 0; k < kFrameCount; ++k) {
        p.frame[k].esp = m_esp[k]->value();
        p.frame[k].beta = m_beta[k]->value();
        p.frame[k].freqMhz = m_freq[k]->value();
        p.frame[k].modeValue = m_modeValue[k]->value();
    }
    return p;
}

void BeamEthPage::updatePreview()
{
    const QByteArray frame = buildFrame(params());
    m_preview->setText(frame.isEmpty() ? validate(params()) : QString::fromLatin1(frame.toHex(' ').toUpper()));
    updatePending();
}

void BeamEthPage::updatePending()
{
    if (!m_timer || !m_apply) return;
    const bool running = m_timer->isActive();
    const QByteArray now = buildFrame(params()), active = buildFrame(m_active);
    const bool pending = running && now != active;
    m_apply->setEnabled(pending && !now.isEmpty());
    if (running && pending) m_result->setText(QStringLiteral("Có giá trị chưa áp dụng: bản tin đang gửi vẫn là giá trị cũ. Bấm Áp dụng để đổi."));
}

void BeamEthPage::applyPending()
{
    const QString error = validate(params());
    if (!error.isEmpty()) { m_result->setText(error); return; }
    m_active = params();
    m_apply->setEnabled(false);
    m_result->setText(QStringLiteral("Đã áp dụng giá trị mới, đã gửi %1 bản tin").arg(m_sentCount));
    emit logEvent(tagged(EventKind::Ctrl, QStringLiteral("Beam RDPU: áp dụng giá trị mới cho gửi liên tục [%1]")
                                              .arg(QString::fromLatin1(buildFrame(m_active).toHex(' ').toUpper()))));
}

void BeamEthPage::showState(State s)
{
    m_send->setEnabled(s == State::Connected);
    if (s != State::Connected && m_timer->isActive()) stopPeriodic(QStringLiteral("mất kết nối"));
    m_hint->setVisible(s != State::Connected);
}

void BeamEthPage::onSendClicked()
{
    if (!m_periodic->isChecked()) { send(); return; }
    if (m_timer->isActive()) { stopPeriodic(QStringLiteral("người dùng dừng")); return; }
    m_sentCount = 0;
    m_active = params();
    if (!send(true)) return;
    m_timer->start(m_periodMs->value());
    m_send->setText(QStringLiteral("Dừng"));
    emit logEvent(tagged(EventKind::Ctrl, QStringLiteral("Beam RDPU: bắt đầu gửi liên tục, chu kỳ %1 ms").arg(m_periodMs->value())));
}

void BeamEthPage::stopPeriodic(const QString &why)
{
    m_timer->stop();
    m_apply->setEnabled(false);
    m_send->setText(m_periodic->isChecked() ? QStringLiteral("Bắt đầu gửi") : QStringLiteral("Gửi bản tin beam"));
    m_result->setText(QStringLiteral("Đã dừng gửi liên tục (%1), tổng %2 bản tin").arg(why).arg(m_sentCount));
    emit logEvent(tagged(EventKind::Ctrl, QStringLiteral("Beam RDPU: dừng gửi liên tục (%1), đã gửi %2 bản tin").arg(why).arg(m_sentCount)));
}

bool BeamEthPage::send(bool quiet)
{
    const Params p = quiet ? m_active : params();   // theo chu kỳ: gửi giá trị đã áp dụng, không phải giá trị đang nhập dở
    const QString error = validate(p);
    if (!error.isEmpty()) {
        m_result->setText(error);
        if (m_timer->isActive()) stopPeriodic(QStringLiteral("giá trị không hợp lệ"));
        return false;
    }
    core::Request r;
    r.data = proto::gwhdr::addBeam(buildFrame(p));                      // bản tin độc lập, không có trả lời: gửi xong là xong
    m_ctx.monitorLink->send(r);
    ++m_sentCount;
    if (quiet) {   // theo chu kỳ: chỉ cập nhật bộ đếm, nhật ký đã ghi lúc bắt đầu và dừng
        m_result->setText(QStringLiteral("Đang gửi liên tục, đã gửi %1 bản tin").arg(m_sentCount));
        return true;
    }
    QStringList parts;
    for (int k = 0; k < kFrameCount; ++k) {
        const FrameParams &f = p.frame[k];
        parts << QStringLiteral("[%1] Esp %2, Beta %3, Freq %4 MHz, Mode %5").arg(modeByte(k), 2, 16, QLatin1Char('0'))
                     .arg(f.esp, 0, 'f', 1).arg(f.beta, 0, 'f', 1).arg(f.freqMhz).arg(f.modeValue);
    }
    const QString text = parts.join(QStringLiteral("; "));
    m_result->setText(QStringLiteral("Đã gửi lúc %1: %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), text));
    emit logEvent(tagged(EventKind::Ctrl, QStringLiteral("Đã gửi (không chờ ACK): Beam Ethernet, %1 [%2]")
                                              .arg(text, QString::fromLatin1(r.data.toHex(' ').toUpper()))));
    return true;
}

} // namespace ui
