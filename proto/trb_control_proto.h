#pragma once
// Bản tin PC -> TRB (theo cfg_protocol.h), CRC phủ từ byte địa chỉ:
//   Điều khiển 14 byte: [AB CD][A2 A2][MB][TRB][PA][CTRL][Dự phòng 2B][CRC][E1 E2]
//   CTRL (đánh số bit từ 0): bit0 clear trip, bit1 start, bit2 beamsync, bit3 dự phòng,
//        bit4-5 mode: 00 Normal, 01 Debug, 10 Calib;  bit6-7 mode ADC: 00 lấy mẫu liên tục có lọc, 01 lấy mẫu trigger theo TR có lọc
//   Beam       17 byte: [AB CD][14 14][MB][TRB][PhaseTX][PhaseRX][AmpTX][AmpRX][CH_EN][ADAR][Dự phòng][CRC][E1 E2]
#include <QByteArray>
#include <QString>

namespace proto::trbctl {

constexpr int kBroadcast = 0xFF; // dùng cho cả địa chỉ MB và TRB

enum class Mode : quint8 { Normal = 0, Debug = 1, Calib = 2 };        // bit4-5 byte CTRL
enum class AdcMode : quint8 { Continuous = 0, TriggerTr = 1 };        // bit6-7: 0 = liên tục có lọc, 1 = trigger theo TR có lọc

struct ControlCmd {
    quint8 paMask = 0;      // bit0..3 = PA TRM1..4, 1 = bật
    bool clearTrip = false; // bit0 byte CTRL
    bool start = false;     // bit1 (0 = stop)
    bool beamSync = false;  // bit2
    Mode mode = Mode::Normal;
    AdcMode adc = AdcMode::Continuous;
    bool debug() const { return mode == Mode::Debug; }   // chỉ một TRB được ở Debug (Calib không bị giới hạn này)
};
QString modeText(Mode m);
QString adcModeText(AdcMode m);

struct BeamCmd {
    quint8 phaseTx = 0, phaseRx = 0, ampTx = 0, ampRx = 0;
    quint8 chMask = 0;      // bit0..3 = CH0..3
    quint8 adarMask = 0;    // bit0..7 = ADAR1..8
};

QByteArray buildControl(int mb, int trb, const ControlCmd &c);
QByteArray buildBeam(int mb, int trb, const BeamCmd &b);

} // namespace proto::trbctl
