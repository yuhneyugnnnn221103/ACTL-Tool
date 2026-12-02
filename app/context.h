#pragma once
// Mọi thứ giao diện cần, gom lại để thêm service mới không phải sửa chữ ký hàm ở nhiều nơi.
#include "../app/settings.h"
#include "../core/link.h"
#include "../core/serial_transport.h"
#include "../core/tcp_client_transport.h"
#include "../model/device_store.h"
#include "../model/psu_store.h"
#include "../model/thresholds.h"
#include "../services/log_recorder.h"
#include "../services/psu_control.h"
#include "../services/trb_control.h"

struct AppContext {
    Settings settings;
    model::DeviceStore *store = nullptr;
    model::Thresholds *thresholds = nullptr;
    model::PsuStore *psuStore = nullptr;
    model::Thresholds *psuThresholds = nullptr;
    // Các đường truyền (mỗi đường một Link riêng trên thread I/O; thêm đường mới = thêm Link + transport trong main.cpp):
    core::Link *monitorLink = nullptr;       // Ethernet: PC giả lập là TCP client nối tới ACTL (Gateway); giám sát và điều khiển TRB / PSU
    core::TcpClientTransport *tcp = nullptr; // nullptr khi đang phát lại file hex
    core::Link *beamLink = nullptr;          // RS422 COM: chỉ gửi bản tin beam 42 byte, không qua Ethernet
    core::SerialTransport *beamSerial = nullptr;
    services::TrbControl *trbControl = nullptr;
    services::PsuControl *psuControl = nullptr;
    services::LogRecorder *logger = nullptr;   // nullptr khi tắt log
};
