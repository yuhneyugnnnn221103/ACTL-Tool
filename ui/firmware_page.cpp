#include "firmware_page.h"
#include "../proto/psu_address.h"
#include "auth.h"
#include "theme.h"
#include <QCheckBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>

namespace ui {

using services::FpgaOta;

namespace {
QTableWidget *makeTable(const QStringList &headers, int rows)
{
    auto *t = new QTableWidget(rows, headers.size());
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    t->setSelectionMode(QAbstractItemView::NoSelection);
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < headers.size(); ++c) t->setItem(r, c, new QTableWidgetItem);
    return t;
}
QString hex32(quint32 v) { return QStringLiteral("0x%1").arg(v, 8, 16, QLatin1Char('0')).toUpper().replace("0X", "0x"); }
bool yes(QWidget *parent, const QString &title, const QString &text)
{
    return QMessageBox::question(parent, title, text) == QMessageBox::Yes;
}
}

FirmwarePage::FirmwarePage(const AppContext &ctx, QWidget *parent) : QWidget(parent), m_ctx(ctx)
{
    auto *tabs = new QTabWidget;
    tabs->addTab(buildFpgaTab(), QStringLiteral("FPGA trên TRB"));
    tabs->addTab(buildActlTab(), QStringLiteral("ACTL"));
    tabs->addTab(buildStmTab(), QStringLiteral("STM32 trên PSU"));

    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(tabs);
}

bool FirmwarePage::ready()
{
    m_ctx.auth->touch();
    if (m_ctx.serviceBusy()) {
        QMessageBox::information(this, QStringLiteral("Đang bận"),
                                 QStringLiteral("Đang có thao tác cấu hình hoặc nạp code khác đang chạy."));
        return false;
    }
    return true;
}

QByteArray FirmwarePage::pickFile(QWidget *parent, QLineEdit *edit, QLabel *info)
{
    const QString path = QFileDialog::getOpenFileName(parent, QStringLiteral("Chọn file firmware"), {}, "Binary (*.bin);;Tất cả (*)");
    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) return {};
    const QByteArray data = f.readAll();
    edit->setText(path);
    info->setText(QStringLiteral("%1 byte, %2 gói").arg(data.size()).arg((data.size() + 255) / 256));
    return data;
}

// ============================ FPGA ============================

QWidget *FirmwarePage::buildFpgaTab()
{
    const int perMb = m_ctx.store->trbPerMb(), total = m_ctx.store->mbCount() * perMb;
    m_fpgaTable = makeTable({QStringLiteral("TRB"), QStringLiteral("Kết quả"), QStringLiteral("CODE"),
                             QStringLiteral("STAT"), QStringLiteral("BOOTSTS"), QStringLiteral("WBSTAR"), QStringLiteral("Phiên bản code")}, total);
    for (int r = 0; r < total; ++r) {
        QTableWidgetItem *it = m_fpgaTable->item(r, 0);
        it->setText(QStringLiteral("MB%1 / TRB%2").arg(r / perMb + 1).arg(r % perMb + 1));
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(Qt::Checked);
    }

    auto *file = new QLineEdit;
    file->setReadOnly(true);
    auto *fileInfo = new QLabel;
    auto *browse = new QPushButton(QStringLiteral("Chọn file .bin…"));
    theme::setRole(browse, "secondary");
    connect(browse, &QPushButton::clicked, this, [=] {
        const QByteArray d = pickFile(this, file, fileInfo);
        if (d.isEmpty()) return;
        const quint32 v = proto::fpgaota::versionFromFileName(file->text());
        m_fpgaImage = d;
        m_fpgaVersion = proto::fpgaota::versionBytes(v);
        fileInfo->setText(v ? fileInfo->text() + QStringLiteral(", version %1").arg(v)
                            : fileInfo->text() + QStringLiteral(", tên file không phải số nguyên dương (≤ 4294967294): sẽ KHÔNG ghi version"));
    });

    m_fpgaBroadcast = new QRadioButton(QStringLiteral("Broadcast: nạp cho MỌI TRB trong hệ thống"));
    auto *unicast = new QRadioButton(QStringLiteral("Gửi riêng: chỉ các TRB được đánh dấu"));
    m_fpgaBroadcast->setChecked(true);
    m_fpgaEraseMin = new QSpinBox;
    m_fpgaEraseMin->setRange(0, 30);
    m_fpgaEraseMin->setValue(m_ctx.settings.fpgaEraseWaitSec / 60);
    m_fpgaEraseMin->setSuffix(QStringLiteral(" phút"));
    m_fpgaGap = new QSpinBox;
    m_fpgaGap->setRange(0, 1000);
    m_fpgaGap->setValue(m_ctx.settings.fpgaPacketGapMs);
    m_fpgaGap->setSuffix(QStringLiteral(" ms"));
    m_fpgaBootDelay = new QSpinBox;
    m_fpgaBootDelay->setRange(0, 600);
    m_fpgaBootDelay->setValue(m_ctx.settings.fpgaBootWaitSec);
    m_fpgaBootDelay->setSuffix(QStringLiteral(" s"));
    m_fpgaBootDelay->setToolTip(QStringLiteral("Sau khi gửi lệnh boot, chờ chừng này (FPGA nạp lại bitstream) rồi mới dùng lệnh 88 hỏi lại. Mặc định 10 s."));

    auto button = [this](const QString &text, auto slot) {
        auto *b = new QPushButton(text);
        connect(b, &QPushButton::clicked, this, slot);
        m_fpgaActions << b;
        return b;
    };
    auto selected = [this, perMb] {
        QList<FpgaOta::Device> d;
        for (int r = 0; r < m_fpgaTable->rowCount(); ++r)
            if (m_fpgaBroadcast->isChecked() || m_fpgaTable->item(r, 0)->checkState() == Qt::Checked)
                d.append({r / perMb, r % perMb});
        return d;
    };

    auto *check = button(QStringLiteral("1. Kiểm tra kết nối"), [=] {
        if (!ready()) return;
        const auto devs = selected();
        if (devs.isEmpty()) return;
        for (int r = 0; r < m_fpgaTable->rowCount(); ++r)
            for (int c = 1; c < m_fpgaTable->columnCount(); ++c) m_fpgaTable->item(r, c)->setText({});
        m_ctx.fpgaOta->setNodes(devs);
        fpgaSetBusy(true);
        m_ctx.fpgaOta->checkOnline();
    });
    auto who = [this] {
        return m_fpgaBroadcast->isChecked() ? QStringLiteral("MỌI TRB trong hệ thống (broadcast)")
                                            : QStringLiteral("%1 TRB đã kiểm tra ở bước 1").arg(m_ctx.fpgaOta->nodes().size());
    };
    auto *erase = button(QStringLiteral("2. Xóa flash"), [=] {
        if (!ready()) return;
        if (m_ctx.fpgaOta->nodes().isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp FPGA"), QStringLiteral("Hãy chạy bước 1 trước.")); return; }
        if (!yes(this, QStringLiteral("Xóa flash"), QStringLiteral("Xóa vùng flash cập nhật của %1?").arg(who()))) return;
        if (!m_ctx.auth->unlock(this)) return; // chỉ hỏi mật khẩu khi thật sự xóa flash / nạp / boot / nạp STM32
        fpgaSetBusy(true);
        m_ctx.fpgaOta->erase(fpgaOptions());
    });
    auto *load = button(QStringLiteral("3. Nạp code"), [=] {
        if (!ready()) return;
        if (m_fpgaImage.isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp FPGA"), QStringLiteral("Chưa chọn file .bin.")); return; }
        if (m_ctx.fpgaOta->nodes().isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp FPGA"), QStringLiteral("Hãy chạy bước 1 trước.")); return; }
        QString text = QStringLiteral("Nạp %1 byte (%2) cho %3?").arg(m_fpgaImage.size())
                           .arg(proto::fpgaota::versionValue(m_fpgaVersion) ? QStringLiteral("version %1").arg(proto::fpgaota::versionText(m_fpgaVersion)) : QStringLiteral("không ghi version"), who());
        if (!m_ctx.fpgaOta->erased()) text += QStringLiteral("\n\nChưa xóa flash ở bước 2 (hoặc đã nạp xong lần trước). Nạp lên vùng chưa xóa có thể ghi sai.");
        if (!yes(this, QStringLiteral("Nạp code"), text)) return;
        if (!m_ctx.auth->unlock(this)) return;
        fpgaSetBusy(true);
        m_ctx.fpgaOta->load(m_fpgaImage, fpgaOptions());
    });
    auto *boot = button(QStringLiteral("4. Boot và xác nhận"), [=] {
        if (!ready() || m_ctx.fpgaOta->nodes().isEmpty()) return;
        int failed = 0;
        for (const FpgaOta::Node &n : m_ctx.fpgaOta->nodes()) failed += n.failed;
        QString text = QStringLiteral("Gửi lệnh boot sang bitstream mới?");
        if (failed) text += QStringLiteral("\n\nCó %1 TRB báo lỗi khi nạp.").arg(failed)
                          + (m_fpgaBroadcast->isChecked() ? QStringLiteral(" Lệnh boot broadcast vẫn tới cả các TRB này.") : QString());
        if (!yes(this, QStringLiteral("Boot"), text)) return;
        if (!m_ctx.auth->unlock(this)) return;
        fpgaSetBusy(true);
        m_ctx.fpgaOta->bootAndVerify(fpgaOptions());
    });
    m_fpgaSkip = new QPushButton(QStringLiteral("Bỏ qua thời gian chờ xóa"));
    m_fpgaCancel = new QPushButton(QStringLiteral("Hủy"));
    connect(m_fpgaSkip, &QPushButton::clicked, this, [this] { m_ctx.fpgaOta->skipEraseWait(); });
    connect(m_fpgaCancel, &QPushButton::clicked, this, [this] { m_ctx.fpgaOta->cancel(); });
    m_fpgaPhase = new QLabel;
    m_fpgaProgress = new QProgressBar;
    m_fpgaProgress->setMaximum(1);
    m_fpgaProgress->setValue(0);

    auto *fileRow = new QHBoxLayout;
    fileRow->addWidget(file, 1);
    fileRow->addWidget(fileInfo);
    fileRow->addWidget(browse);
    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Bitstream"), fileRow);
    form->addRow(QStringLiteral("Chế độ"), m_fpgaBroadcast);
    form->addRow(QString(), unicast);
    form->addRow(QStringLiteral("Chờ sau khi xóa flash"), m_fpgaEraseMin);
    form->addRow(QStringLiteral("Nghỉ giữa các gói"), m_fpgaGap);
    form->addRow(QStringLiteral("Thời gian chờ boot"), m_fpgaBootDelay);
    auto *buttons = new QHBoxLayout;
    for (QPushButton *b : {check, erase, load, boot, m_fpgaSkip, m_fpgaCancel}) buttons->addWidget(b);
    theme::setRole(erase, "danger");
    theme::setRole(load, "danger");   // xóa flash / nạp / boot: màu riêng để không bấm nhầm
    theme::setRole(boot, "danger");
    theme::setRole(m_fpgaSkip, "secondary");
    theme::setRole(m_fpgaCancel, "secondary");
    buttons->addWidget(m_fpgaProgress, 1);

    // Chọn nhanh: tất cả / bỏ hết / đảo, và nút theo từng MB (bấm để chọn cả MB, bấm lại để bỏ cả MB).
    auto *pick = new QHBoxLayout;
    auto *count = new QLabel;
    auto updateCount = [=] {
        int n = 0;
        for (int r = 0; r < total; ++r) n += m_fpgaTable->item(r, 0)->checkState() == Qt::Checked;
        count->setText(QStringLiteral("Đã chọn %1 / %2 TRB").arg(n).arg(total));
    };
    auto setRows = [=](int first, int last, int mode) { // mode: 1 chọn, 0 bỏ, -1 đảo
        QSignalBlocker block(m_fpgaTable);
        for (int r = first; r <= last; ++r) {
            QTableWidgetItem *it = m_fpgaTable->item(r, 0);
            const bool on = mode < 0 ? it->checkState() != Qt::Checked : mode == 1;
            it->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        }
        updateCount();
    };
    auto *selectAll = button(QStringLiteral("Chọn tất cả"), [=] { setRows(0, total - 1, 1); });
    auto *selectNone = button(QStringLiteral("Bỏ chọn tất cả"), [=] { setRows(0, total - 1, 0); });
    auto *invert = button(QStringLiteral("Đảo chọn"), [=] { setRows(0, total - 1, -1); });
    pick->addWidget(new QLabel(QStringLiteral("Chọn nhanh:")));
    for (QPushButton *b : {selectAll, selectNone, invert}) {
        theme::setRole(b, "secondary");
        pick->addWidget(b);
    }
    pick->addStretch(1);
    pick->addWidget(count);
    auto *mbRow = new QHBoxLayout;
    auto *mbLabel = new QLabel(QStringLiteral("Theo MB:"));
    mbRow->addWidget(mbLabel);
    for (int mb = 0; mb < m_ctx.store->mbCount(); ++mb) {
        auto *b = button(QStringLiteral("MB%1").arg(mb + 1), [=] {
            bool all = true;
            for (int t = 0; t < perMb; ++t) all = all && m_fpgaTable->item(mb * perMb + t, 0)->checkState() == Qt::Checked;
            setRows(mb * perMb, mb * perMb + perMb - 1, all ? 0 : 1);
        });
        b->setToolTip(QStringLiteral("Chọn / bỏ chọn cả %1 TRB của MB%2").arg(perMb).arg(mb + 1));
        theme::setRole(b, "chip");
        mbRow->addWidget(b);
    }
    mbRow->addStretch(1);
    connect(m_fpgaTable, &QTableWidget::itemChanged, this, [=] { updateCount(); });
    updateCount();

    // Broadcast gửi tới mọi TRB nên danh sách chọn không có tác dụng: ẩn cả khối chọn, thay bằng một dòng gợi ý.
    auto *pickBox = new QWidget;
    auto *pickBoxLayout = new QVBoxLayout(pickBox);
    pickBoxLayout->setContentsMargins(0, 0, 0, 0);
    pickBoxLayout->addLayout(pick);
    pickBoxLayout->addLayout(mbRow);
    auto *pickHint = new QLabel(QStringLiteral("Đang ở chế độ Broadcast: nạp cho MỌI TRB. Chọn \"Gửi riêng\" để chọn từng TRB hoặc từng MB."));
    theme::setRole(pickHint, "muted");
    auto syncMode = [=](bool broadcast) { pickBox->setVisible(!broadcast); pickHint->setVisible(broadcast); };
    connect(m_fpgaBroadcast, &QRadioButton::toggled, this, syncMode);
    syncMode(m_fpgaBroadcast->isChecked());

    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    l->addLayout(form);
    l->addLayout(buttons);
    l->addWidget(pickBox);
    l->addWidget(pickHint);
    l->addWidget(m_fpgaPhase);
    l->addWidget(m_fpgaTable, 1);
    fpgaSetBusy(false);

    FpgaOta *ota = m_ctx.fpgaOta;
    connect(ota, &FpgaOta::nodeChanged, this, &FirmwarePage::fpgaShowNode);
    connect(ota, &FpgaOta::phaseChanged, m_fpgaPhase, &QLabel::setText);
    connect(ota, &FpgaOta::progress, this, [this](int done, int total) {
        m_fpgaProgress->setMaximum(qMax(1, total));
        m_fpgaProgress->setValue(done);
    });
    connect(ota, &FpgaOta::finished, this, [this] {
        fpgaSetBusy(false);
        for (int i = 0; i < m_ctx.fpgaOta->nodes().size(); ++i) fpgaShowNode(i);
    });
    return w;
}

FpgaOta::Options FirmwarePage::fpgaOptions() const
{
    FpgaOta::Options o;
    o.broadcast = m_fpgaBroadcast->isChecked();
    o.eraseWaitSec = m_fpgaEraseMin->value() * 60;
    o.packetGapMs = m_fpgaGap->value();
    o.bootWaitMs = m_fpgaBootDelay->value() * 1000;
    o.version = m_fpgaVersion;
    return o;
}

void FirmwarePage::fpgaShowNode(int index)
{
    const FpgaOta::Node &n = m_ctx.fpgaOta->nodes().at(index);
    const int row = n.dev.first * m_ctx.store->trbPerMb() + n.dev.second;
    m_fpgaTable->item(row, 1)->setText(n.note);
    m_fpgaTable->item(row, 1)->setBackground(n.failed || !n.online ? QBrush(QColor(0xF09595)) : QBrush(QColor(0xC0DD97)));
    if (!n.online) return;
    m_fpgaTable->item(row, 2)->setText(QStringLiteral("0x%1").arg(n.status.code, 2, 16, QLatin1Char('0')));
    m_fpgaTable->item(row, 3)->setText(hex32(n.status.stat));
    m_fpgaTable->item(row, 4)->setText(hex32(n.status.bootsts));
    m_fpgaTable->item(row, 5)->setText(hex32(n.status.wbstar));
    m_fpgaTable->item(row, 6)->setText(proto::fpgaota::versionText(n.status.version));
}

void FirmwarePage::fpgaSetBusy(bool busy)
{
    for (QPushButton *b : m_fpgaActions) b->setEnabled(!busy);
    m_fpgaSkip->setEnabled(busy);
    m_fpgaCancel->setEnabled(busy);
}

// ============================ ACTL ============================
// Cùng bản tin và cùng quy trình với FPGA trên TRB, khác: chỉ có một ACTL nên địa chỉ trong bản tin luôn là 00 (không chọn thiết bị,
// không broadcast) và byte DEV gửi xuống là 0x06.

QWidget *FirmwarePage::buildActlTab()
{
    m_actlTable = makeTable({QStringLiteral("Thiết bị"), QStringLiteral("Kết quả"), QStringLiteral("CODE"),
                             QStringLiteral("STAT"), QStringLiteral("BOOTSTS"), QStringLiteral("WBSTAR"), QStringLiteral("Phiên bản code")}, 1);
    m_actlTable->item(0, 0)->setText(QStringLiteral("ACTL"));
    m_actlTable->setMaximumHeight(m_actlTable->horizontalHeader()->height() + 2 * m_actlTable->rowHeight(0) + 4);

    auto *file = new QLineEdit;
    file->setReadOnly(true);
    auto *fileInfo = new QLabel;
    auto *browse = new QPushButton(QStringLiteral("Chọn file .bin…"));
    theme::setRole(browse, "secondary");
    connect(browse, &QPushButton::clicked, this, [=] {
        const QByteArray d = pickFile(this, file, fileInfo);
        if (d.isEmpty()) return;
        const quint32 v = proto::fpgaota::versionFromFileName(file->text());
        m_actlImage = d;
        m_actlVersion = proto::fpgaota::versionBytes(v);
        fileInfo->setText(v ? fileInfo->text() + QStringLiteral(", version %1").arg(v)
                            : fileInfo->text() + QStringLiteral(", tên file không phải số nguyên dương (≤ 4294967294): sẽ KHÔNG ghi version"));
    });

    m_actlEraseMin = new QSpinBox;
    m_actlEraseMin->setRange(0, 30);
    m_actlEraseMin->setValue(m_ctx.settings.fpgaEraseWaitSec / 60);
    m_actlEraseMin->setSuffix(QStringLiteral(" phút"));
    m_actlGap = new QSpinBox;
    m_actlGap->setRange(0, 1000);
    m_actlGap->setValue(m_ctx.settings.fpgaPacketGapMs);
    m_actlGap->setSuffix(QStringLiteral(" ms"));
    m_actlBootDelay = new QSpinBox;
    m_actlBootDelay->setRange(0, 600);
    m_actlBootDelay->setValue(m_ctx.settings.fpgaBootWaitSec);
    m_actlBootDelay->setSuffix(QStringLiteral(" s"));

    auto options = [this] {
        FpgaOta::Options o;
        o.broadcast = false;
        o.eraseWaitSec = m_actlEraseMin->value() * 60;
        o.packetGapMs = m_actlGap->value();
        o.bootWaitMs = m_actlBootDelay->value() * 1000;
        o.version = m_actlVersion;
        return o;
    };
    auto button = [this](const QString &text, auto slot) {
        auto *b = new QPushButton(text);
        connect(b, &QPushButton::clicked, this, slot);
        m_actlActions << b;
        return b;
    };
    FpgaOta *ota = m_ctx.actlOta;

    auto *check = button(QStringLiteral("1. Kiểm tra kết nối"), [=] {
        if (!ready()) return;
        for (int c = 1; c < m_actlTable->columnCount(); ++c) m_actlTable->item(0, c)->setText({});
        ota->setNodes({{0, 0}});
        actlSetBusy(true);
        ota->checkOnline();
    });
    auto *erase = button(QStringLiteral("2. Xóa flash"), [=] {
        if (!ready()) return;
        if (ota->nodes().isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp ACTL"), QStringLiteral("Hãy chạy bước 1 trước.")); return; }
        if (!yes(this, QStringLiteral("Xóa flash"), QStringLiteral("Xóa vùng flash cập nhật của ACTL?"))) return;
        if (!m_ctx.auth->unlock(this)) return;
        actlSetBusy(true);
        ota->erase(options());
    });
    auto *load = button(QStringLiteral("3. Nạp code"), [=] {
        if (!ready()) return;
        if (m_actlImage.isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp ACTL"), QStringLiteral("Chưa chọn file .bin.")); return; }
        if (ota->nodes().isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp ACTL"), QStringLiteral("Hãy chạy bước 1 trước.")); return; }
        QString text = QStringLiteral("Nạp %1 byte (%2) cho ACTL?").arg(m_actlImage.size())
                           .arg(proto::fpgaota::versionValue(m_actlVersion) ? QStringLiteral("version %1").arg(proto::fpgaota::versionText(m_actlVersion)) : QStringLiteral("không ghi version"));
        if (!ota->erased()) text += QStringLiteral("\n\nChưa xóa flash ở bước 2 (hoặc đã nạp xong lần trước). Nạp lên vùng chưa xóa có thể ghi sai.");
        if (!yes(this, QStringLiteral("Nạp code"), text)) return;
        if (!m_ctx.auth->unlock(this)) return;
        actlSetBusy(true);
        ota->load(m_actlImage, options());
    });
    auto *boot = button(QStringLiteral("4. Boot và xác nhận"), [=] {
        if (!ready() || ota->nodes().isEmpty()) return;
        QString text = QStringLiteral("Gửi lệnh boot ACTL sang bitstream mới?");
        if (ota->nodes().at(0).failed) text += QStringLiteral("\n\nACTL báo lỗi khi nạp.");
        if (!yes(this, QStringLiteral("Boot"), text)) return;
        if (!m_ctx.auth->unlock(this)) return;
        actlSetBusy(true);
        ota->bootAndVerify(options());
    });
    m_actlSkip = new QPushButton(QStringLiteral("Bỏ qua thời gian chờ xóa"));
    m_actlCancel = new QPushButton(QStringLiteral("Hủy"));
    connect(m_actlSkip, &QPushButton::clicked, this, [ota] { ota->skipEraseWait(); });
    connect(m_actlCancel, &QPushButton::clicked, this, [ota] { ota->cancel(); });
    m_actlPhase = new QLabel;
    m_actlProgress = new QProgressBar;
    m_actlProgress->setMaximum(1);
    m_actlProgress->setValue(0);

    auto *fileRow = new QHBoxLayout;
    fileRow->addWidget(file, 1);
    fileRow->addWidget(fileInfo);
    fileRow->addWidget(browse);
    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Bitstream"), fileRow);
    form->addRow(QStringLiteral("Thiết bị"), new QLabel(QStringLiteral("ACTL: chỉ một thiết bị, địa chỉ 00, DEV 0x06 (không broadcast)")));
    form->addRow(QStringLiteral("Chờ sau khi xóa flash"), m_actlEraseMin);
    form->addRow(QStringLiteral("Nghỉ giữa các gói"), m_actlGap);
    form->addRow(QStringLiteral("Thời gian chờ boot"), m_actlBootDelay);
    auto *buttons = new QHBoxLayout;
    for (QPushButton *b : {check, erase, load, boot, m_actlSkip, m_actlCancel}) buttons->addWidget(b);
    theme::setRole(erase, "danger");
    theme::setRole(load, "danger");
    theme::setRole(boot, "danger");
    theme::setRole(m_actlSkip, "secondary");
    theme::setRole(m_actlCancel, "secondary");
    buttons->addWidget(m_actlProgress, 1);

    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    l->addLayout(form);
    l->addLayout(buttons);
    l->addWidget(m_actlPhase);
    l->addWidget(m_actlTable);
    l->addStretch(1);
    actlSetBusy(false);

    connect(ota, &FpgaOta::nodeChanged, this, [this] { actlShowNode(); });
    connect(ota, &FpgaOta::phaseChanged, m_actlPhase, &QLabel::setText);
    connect(ota, &FpgaOta::progress, this, [this](int done, int total) {
        m_actlProgress->setMaximum(qMax(1, total));
        m_actlProgress->setValue(done);
    });
    connect(ota, &FpgaOta::finished, this, [this] {
        actlSetBusy(false);
        actlShowNode();
    });
    return w;
}

void FirmwarePage::actlShowNode()
{
    if (m_ctx.actlOta->nodes().isEmpty()) return;
    const FpgaOta::Node &n = m_ctx.actlOta->nodes().at(0);
    m_actlTable->item(0, 1)->setText(n.note);
    m_actlTable->item(0, 1)->setBackground(n.failed || !n.online ? QBrush(QColor(0xF09595)) : QBrush(QColor(0xC0DD97)));
    if (!n.online) return;
    m_actlTable->item(0, 2)->setText(QStringLiteral("0x%1").arg(n.status.code, 2, 16, QLatin1Char('0')));
    m_actlTable->item(0, 3)->setText(hex32(n.status.stat));
    m_actlTable->item(0, 4)->setText(hex32(n.status.bootsts));
    m_actlTable->item(0, 5)->setText(hex32(n.status.wbstar));
    m_actlTable->item(0, 6)->setText(proto::fpgaota::versionText(n.status.version));
}

void FirmwarePage::actlSetBusy(bool busy)
{
    for (QPushButton *b : m_actlActions) b->setEnabled(!busy);
    m_actlSkip->setEnabled(busy);
    m_actlCancel->setEnabled(busy);
}

// ============================ STM32 ============================

QWidget *FirmwarePage::buildStmTab()
{
    const int count = m_ctx.settings.psuCount, first = m_ctx.settings.psuFirstAddr;
    m_stmTable = makeTable({QStringLiteral("PSU"), QStringLiteral("Đang chạy"), QStringLiteral("Version"),
                            QStringLiteral("Tiến độ"), QStringLiteral("Kết quả")}, count);
    for (int r = 0; r < count; ++r) {
        QTableWidgetItem *it = m_stmTable->item(r, 0);
        it->setText(QStringLiteral("PSU %1").arg(proto::psuaddr::displayNo(first + r)));
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(Qt::Checked);
    }
    auto row = [=](int addr) { return addr - first; };
    auto selected = [=] {
        QList<int> a;
        for (int r = 0; r < count; ++r)
            if (m_stmTable->item(r, 0)->checkState() == Qt::Checked) a << first + r;
        return a;
    };

    auto *form = new QFormLayout;
    {
        auto *edit = new QLineEdit;
        edit->setReadOnly(true);
        auto *info = new QLabel;
        auto *browse = new QPushButton(QStringLiteral("Chọn file .bin…"));
        theme::setRole(browse, "secondary");
        connect(browse, &QPushButton::clicked, this, [=] {
            const QByteArray d = pickFile(this, edit, info);
            if (d.isEmpty()) return;
            m_stmImage = d;
            m_stmVersionName = proto::stmota::versionFromFileName(edit->text());   // version = tên file bỏ đuôi (ASCII, tối đa 32 ký tự)
            const proto::stmota::VersionName &v = m_stmVersionName;
            info->setText(info->text() + (!v.error.isEmpty() ? QStringLiteral(", KHÔNG dùng được làm version: %1").arg(v.error)
                                          : QStringLiteral(", version \"%1\"").arg(v.text) + (v.replaced ? QStringLiteral(" (có ký tự lạ đã đổi thành _)") : QString())));
        });
        auto *h = new QHBoxLayout;
        h->addWidget(edit, 1);
        h->addWidget(info);
        h->addWidget(browse);
        form->addRow(QStringLiteral("File firmware (.bin, tối đa 639 KB)"), h);
    }

    auto button = [this](const QString &text, auto slot) {
        auto *b = new QPushButton(text);
        connect(b, &QPushButton::clicked, this, slot);
        m_stmActions << b;
        return b;
    };
    auto setBusy = [this](bool busy) {
        for (QPushButton *b : m_stmActions) b->setEnabled(!busy);
        m_stmCancel->setEnabled(busy);
    };
    m_stmCancel = new QPushButton(QStringLiteral("Hủy"));
    connect(m_stmCancel, &QPushButton::clicked, this, [this] { m_ctx.stmOta->cancel(); });
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(button(QStringLiteral("Đọc slot và version"), [=] {
        if (!ready() || selected().isEmpty()) return;
        setBusy(true);
        m_ctx.stmOta->queryInfo(selected());
    }));
    buttons->addWidget(button(QStringLiteral("Nạp các PSU đã đánh dấu"), [=] {
        if (!ready() || selected().isEmpty()) return;
        if (m_stmImage.isEmpty()) { QMessageBox::information(this, QStringLiteral("Nạp STM32"), QStringLiteral("Chưa chọn file .bin.")); return; }
        if (!m_stmVersionName.error.isEmpty()) { QMessageBox::warning(this, QStringLiteral("Nạp STM32"), QStringLiteral("Tên file không dùng được làm version: %1").arg(m_stmVersionName.error)); return; }
        if (m_stmImage.size() > proto::stmota::kMaxImageBytes) { QMessageBox::warning(this, QStringLiteral("Nạp STM32"), QStringLiteral("File .bin %1 byte vượt giới hạn 639 KB.").arg(m_stmImage.size())); return; }
        if (!yes(this, QStringLiteral("Nạp STM32"),
                 QStringLiteral("Nạp firmware version \"%1\" cho %2 PSU, lần lượt từng thiết bị?\n\nMỗi PSU sẽ RESET vào recovery, xóa vùng app rồi nạp lại; trong lúc này PSU không chạy app. Chỉ thực hiện được khi mọi cụm DCM đã OFF.\nApp treo: cấp nguồn lại PSU, phần mềm sẽ hỏi INFO lặp lại để bắt cửa sổ 300 ms đầu.")
                     .arg(m_stmVersionName.text).arg(selected().size()))) return;
        if (m_stmVersionName.replaced && !yes(this, QStringLiteral("Nạp STM32"), QStringLiteral("Tên file có ký tự ngoài ASCII in được, đã đổi thành \"_\" trong version \"%1\". Tiếp tục?").arg(m_stmVersionName.text))) return;
        if (!m_ctx.auth->unlock(this)) return;
        for (int r = 0; r < count; ++r) { m_stmTable->item(r, 3)->setText({}); m_stmTable->item(r, 4)->setText({}); m_stmTable->item(r, 4)->setBackground({}); }
        setBusy(true);
        m_ctx.stmOta->start(selected(), m_stmImage, m_stmVersionName.text);
    }));
    buttons->addWidget(m_stmCancel);
    for (QPushButton *b : m_stmActions) theme::setRole(b, b->text().startsWith(QStringLiteral("Nạp")) ? "danger" : "secondary");
    theme::setRole(m_stmCancel, "secondary");
    buttons->addStretch(1);

    services::StmOta *ota = m_ctx.stmOta;
    connect(ota, &services::StmOta::deviceInfo, this, [=](int addr, char slot, quint8 trial) {
        const QString state = slot == 'R' ? QStringLiteral("Recovery (bootloader)")
                            : QStringLiteral("App") + (trial & 0x80 ? QStringLiteral(" (đã xác nhận)") : QStringLiteral(" (đang thử, lần boot %1)").arg(trial & 0x7F));
        m_stmTable->item(row(addr), 1)->setText(state);
    });
    connect(ota, &services::StmOta::deviceVersion, this, [=](int addr, const QString &version) {
        m_stmTable->item(row(addr), 2)->setText(version.isEmpty() ? QStringLiteral("(chưa đặt)") : version);
    });
    connect(ota, &services::StmOta::deviceProgress, this, [=](int addr, int percent, const QString &text) {
        m_stmTable->item(row(addr), 3)->setText(QStringLiteral("%1% · %2").arg(percent).arg(text));
    });
    connect(ota, &services::StmOta::deviceFinished, this, [=](int addr, bool ok, const QString &m) {
        m_stmTable->item(row(addr), 4)->setText(m);
        m_stmTable->item(row(addr), 4)->setBackground(QBrush(ok ? QColor(0xC0DD97) : QColor(0xF09595)));
    });
    connect(ota, &services::StmOta::finished, this, [=] { setBusy(false); });

    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    l->addLayout(form);
    l->addLayout(buttons);
    l->addWidget(m_stmTable, 1);
    setBusy(false);
    return w;
}

} // namespace ui
