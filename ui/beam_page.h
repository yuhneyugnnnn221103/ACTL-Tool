#pragma once
#include "../app/context.h"
#include "../proto/beam_proto.h"
#include <QWidget>

class QCheckBox;
class QDoubleSpinBox;
class QTimer;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace ui {

// Giả lập beam RDPU (điều khiển beam), gửi qua đường RS422 COM riêng (ctx.beamLink), không qua Ethernet: nhập Esp, Beta, Freq, Mode riêng cho từng mode 01, 10, 11 (3 cột) rồi gửi một bản tin 42 byte (3 khung 14 byte) (xem proto/beam_proto.h).
class BeamPage : public QWidget {
    Q_OBJECT
public:
    explicit BeamPage(const AppContext &ctx, QWidget *parent = nullptr);

signals:
    void logEvent(const QString &text);   // dòng sự kiện đã gắn mã [CTRL] / [NET]

private:
    proto::beam::Params params() const;
    void showState(core::Transport::State s);
    void updatePreview();
    bool send(bool quiet = false);   // quiet: lần gửi theo chu kỳ, không ghi từng lần vào nhật ký
    void onSendClicked();
    void applyPending();
    void updatePending();   // so giá trị đang nhập với giá trị đang gửi: bật nút Áp dụng khi khác nhau
    void stopPeriodic(const QString &why);

    AppContext m_ctx;
    core::Transport::State m_state = core::Transport::State::Closed;
    QSpinBox *m_freq[proto::beam::kFrameCount], *m_modeValue[proto::beam::kFrameCount];   // mỗi cột một mode (01, 10, 11)
    QDoubleSpinBox *m_esp[proto::beam::kFrameCount], *m_beta[proto::beam::kFrameCount];
    QPushButton *m_send;
    QCheckBox *m_periodic;
    QPushButton *m_apply = nullptr;
    proto::beam::Params m_active;   // giá trị đang được gửi theo chu kỳ; chỉ đổi khi bấm Áp dụng
    QSpinBox *m_periodMs;
    QTimer *m_timer = nullptr;
    quint64 m_sentCount = 0;
    QLabel *m_preview, *m_result, *m_hint;
};

} // namespace ui
