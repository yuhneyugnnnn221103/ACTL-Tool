#pragma once
#include "../app/context.h"
#include <QWidget>

class QCheckBox;
class QDialog;
class QFrame;
class QLabel;
class QPushButton;
class QTableWidget;

namespace ui { class BitCells; class StatusPill; }

namespace ui {

// Giám sát và điều khiển PSU: chọn PSU ở hàng nút trên cùng, số liệu thô theo 4 cụm DCM, nguồn phụ, trip code.
class PsuPage : public QWidget {
    Q_OBJECT
public:
    explicit PsuPage(const AppContext &ctx, QWidget *parent = nullptr);

    void setDevice(int addr);
    void refresh();

private:
    QWidget *buildMonitor();
    QWidget *buildControl();
    void sendControl();
    void showTripDetail(int cat);   // cat = nhóm trip; kNumTripCategories = bit chưa gán
    void fillTripDetail();

    AppContext m_ctx;
    int m_addr;
    QList<QPushButton *> m_selectors;
    StatusPill *m_pill;
    QLabel *m_status;
    QTableWidget *m_cluster, *m_supply;
    QList<QLabel *> m_rtc;
    QList<QFrame *> m_tripChips;                 // chỉ thị theo nhóm trip (TripChip)
    QFrame *m_otherChip = nullptr;               // bit set chưa gán ý nghĩa
    QDialog *m_tripDialog = nullptr;
    QLabel *m_tripHead = nullptr;
    QTableWidget *m_tripTable = nullptr;
    int m_tripCat = 0;
    QList<QCheckBox *> m_cluster4;
    QCheckBox *m_clearTrip;
    QList<QLabel *> m_safe, m_en, m_ft, m_tripCount, m_cause;   // theo cụm DCM 1..4 (cause: trip gần nhất)
    QList<QLabel *> m_fw;                        // slot
    QList<QLabel *> m_sys;                       // lệnh cuối, kết quả, bộ đếm lệnh, rx_badcrc, tx_skipped, uptime, phiên bản giao thức
    QLabel *m_tripBanner;                        // trip mới chưa xác nhận
    QPushButton *m_ack;
};

} // namespace ui
