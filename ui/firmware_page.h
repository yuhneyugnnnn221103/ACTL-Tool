#pragma once
#include "../app/context.h"
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QStackedWidget;
class QTableWidget;

namespace ui {

// Nạp code: ACTL (một thiết bị, DEV 0x06, địa chỉ 00), FPGA trên TRB (broadcast hoặc gửi riêng) và STM32 trên PSU (lần lượt). Hỏi mật khẩu kỹ sư trước khi xóa flash, nạp hoặc boot.
class FirmwarePage : public QWidget {
    Q_OBJECT
public:
    explicit FirmwarePage(const AppContext &ctx, QWidget *parent = nullptr);

private:
    QWidget *buildFpgaTab();
    QWidget *buildActlTab();
    QWidget *buildStmTab();
    void actlShowNode();
    void actlSetBusy(bool busy);
    bool ready();
    services::FpgaOta::Options fpgaOptions() const;
    void fpgaShowNode(int index);
    void fpgaSetBusy(bool busy);
    static QByteArray pickFile(QWidget *parent, QLineEdit *edit, QLabel *info);

    AppContext m_ctx;

    QTableWidget *m_fpgaTable;
    QRadioButton *m_fpgaBroadcast;
    QSpinBox *m_fpgaEraseMin, *m_fpgaGap, *m_fpgaBootDelay;
    QLabel *m_fpgaPhase;
    QProgressBar *m_fpgaProgress;
    QList<QPushButton *> m_fpgaActions;
    QPushButton *m_fpgaSkip, *m_fpgaCancel;
    QByteArray m_fpgaImage, m_fpgaVersion; // version: 4 byte lấy từ tên file .bin

    QTableWidget *m_actlTable;
    QSpinBox *m_actlEraseMin, *m_actlGap, *m_actlBootDelay;
    QLabel *m_actlPhase;
    QProgressBar *m_actlProgress;
    QList<QPushButton *> m_actlActions;
    QPushButton *m_actlSkip, *m_actlCancel;
    QByteArray m_actlImage, m_actlVersion;

    QTableWidget *m_stmTable;
    proto::stmota::VersionName m_stmVersionName;   // chuỗi version lấy từ tên file .bin đã chọn
    QList<QPushButton *> m_stmActions;
    QPushButton *m_stmCancel;
    QByteArray m_stmImage;
};

} // namespace ui
