#pragma once
// Mọi thứ giao diện cần, gom lại để thêm service mới không phải sửa chữ ký hàm ở nhiều nơi.
#include "../app/settings.h"
#include "../core/switch_transport.h"
#include "../services/beam_logger.h"
#include "../services/beam_monitor.h"
#include "../services/direct_poller.h"
#include "../services/log_recorder.h"
#include "../model/psu_store.h"
#include "../services/fpga_ota.h"
#include "../services/psu_config.h"
#include "../services/psu_control.h"
#include "../services/mode_control.h"
#include "../services/stm_ota.h"
#include "../services/trb_calib.h"
#include "../services/trb_config.h"
#include "../services/trb_control.h"

namespace ui { class Auth; }

struct AppContext {
    Settings settings;
    model::DeviceStore *store = nullptr;
    model::Thresholds *thresholds = nullptr;
    model::PsuStore *psuStore = nullptr;
    model::Thresholds *psuThresholds = nullptr;
    core::Link *monitorLink = nullptr;       // TCP: PC là client, Gateway là server; mọi bản tin (giám sát, điều khiển, cấu hình, nạp code, Calib) đi đường này
    core::SwitchTransport *sw = nullptr;     // chuyển Ethernet <-> COM trực tiếp (chế độ Debug COM); nullptr khi đang phát lại file hex
    core::TcpClientTransport *tcp = nullptr; // nullptr khi đang phát lại file hex
    core::SerialTransport *serial = nullptr; // cổng COM của chế độ Debug COM; nullptr khi đang phát lại file hex
    services::DirectPoller *directPoller = nullptr;
    services::TrbControl *trbControl = nullptr;
    services::TrbConfig *trbConfig = nullptr;
    services::TrbCalib *trbCalib = nullptr;
    services::PsuControl *psuControl = nullptr;
    services::ModeControl *modeControl = nullptr;   // gửi mode Normal / Debug cho ACTL (chọn luồng nhận lệnh điều khiển)
    services::PsuConfig *psuConfig = nullptr;
    services::FpgaOta *fpgaOta = nullptr;
    services::FpgaOta *actlOta = nullptr;   // nạp code cho ACTL (DEV 0x06, địa chỉ 00)
    services::StmOta *stmOta = nullptr;
    services::BeamLogger *beamLogger = nullptr;     // log CSV của beam nhận từ ACTL (null nếu tắt log)
    services::BeamMonitor *beamMonitor = nullptr;   // beam do ACTL forward lên (chế độ Normal)
    services::LogRecorder *logger = nullptr;   // nullptr khi tắt log
    ui::Auth *auth = nullptr;

    // Các chức năng hỏi-đáp (cấu hình, nạp code) dùng chung một hàng đợi, mỗi lúc chỉ một chức năng được chạy.
    bool serviceBusy() const { return trbConfig->busy() || fpgaOta->busy() || actlOta->busy() || stmOta->busy() || psuConfig->busy(); }
};
