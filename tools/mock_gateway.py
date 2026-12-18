#!/usr/bin/env python3
"""Giả lập Gateway/TRB/PSU để thử ACTL Tool mà không cần phần cứng.

Các lệnh (python3 tools/mock_gateway.py <lệnh> -h để xem tùy chọn):

  list         Liệt kê các kịch bản.
  tcp          Giả Gateway: là TCP server (mặc định 0.0.0.0:5000), chờ app (TCP client) nối vào rồi bơm bản tin giám sát
               TRB (2323) và PSU (81) theo kịch bản. Trên cùng kết nối đó trả lời lệnh đọc cấu hình TRB (A3A3) và PSU (03 03),
               nhớ cấu hình đã ghi (A1A1, 04 04), in ra lệnh điều khiển / beam / Calib mà app gửi xuống (--drop, --corrupt, --delay
               để thử khi mất gói hoặc ghi sai).
  hex          Ghi file hex để app phát lại: đặt monitor/replayFile=<file> trong actl_tool.ini.
  thresholds   Ghi thresholds.json và psu_thresholds.json mẫu để kịch bản "warning" có giá trị vượt ngưỡng.
  selftest     Tự kiểm tra bộ dựng bản tin và cổng giả, không cần app.

Ví dụ:
  python3 tools/mock_gateway.py thresholds --dir build            # ngưỡng mẫu, chạy trước khi mở app
  python3 tools/mock_gateway.py tcp --scenario all --rate 2       # chạy trước, trong app nhập IP máy này (127.0.0.1) cổng 5000 rồi Kết nối
  python3 tools/mock_gateway.py tcp --drop 0.2 --corrupt 0.1     # thử cấu hình khi mất gói / ghi sai

Bản tin giám sát PSU theo PROTO_REV 2 (31 trip byte, byte 259..289). Mọi CMD phía PSU là 2 byte lặp (01 01, 03 03, 04 04, 81 81, 82 82, 90 90 .. 95 95), CRC phủ từ byte địa chỉ (ngay sau CMD).
Bố cục bản tin lấy theo proto/trb_monitor_proto.cpp, proto/psu_monitor_proto.cpp và các proto cấu hình;
nếu sửa bản tin bên C++ thì sửa hằng số tương ứng ở đây (selftest sẽ báo nếu độ dài không khớp).
"""
import argparse
import json
import os
import random
import select
import socket
import struct
import sys
import threading
import time

# ----------------------------------------------------------------------------- khung chung

H1, H2, T1, T2 = 0xAB, 0xCD, 0xE1, 0xE2


def crc16(data: bytes) -> int:
    """CRC16-CCITT-FALSE (poly 0x1021, init 0xFFFF), giống core/frame.cpp."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def seal(frame: bytearray, crc_start: int) -> bytes:
    """Điền header, CRC (big-endian tại len-4) và tailer."""
    n = len(frame)
    frame[0], frame[1] = H1, H2
    crc = crc16(bytes(frame[crc_start:n - 4]))
    frame[n - 4], frame[n - 3] = crc >> 8, crc & 0xFF
    frame[n - 2], frame[n - 1] = T1, T2
    return bytes(frame)


def put(frame: bytearray, off: int, value: int, size: int) -> None:
    value = max(0, min(int(value), (1 << (8 * size)) - 1))
    frame[off:off + size] = value.to_bytes(size, "big")


# ----------------------------------------------------------------------------- bản tin TRB

TRB_LEN, TRB_CRC_START = 310, 4
TRB_TRM_OFF, TRB_TRM_SIZE = 6, 50          # 4 khối TRM x 50 byte
TRB_V, TRB_I, TRB_TEMP = 206, 208, 210
TRB_TRIP0, TRB_STATE0 = 212, 228
TRB_ADAR, TRB_PA, TRB_PG, TRB_MCU, TRB_HUM = 232, 233, 234, 235, 237
# Sau độ ẩm: INIT DATA 1 byte (239), rồi 12 bộ đếm bản tin lỗi x 2 byte (240..263), PERIOD TXEN 4 byte (264), PULSE TXEN 2 byte (268),
# PERIOD BEAMSYNC 4 byte (270), PULSE BEAMSYNC 2 byte (274), 17 trường debug 19 byte (276..294), 11 byte dự phòng, CRC, E1 E2.
TRB_INIT_DATA, TRB_ERR0, TRB_ERR_COUNT, TRB_PERIOD_TXEN, TRB_PULSE_TXEN, TRB_PERIOD_BEAM, TRB_PULSE_BEAM = 239, 240, 12, 264, 268, 270, 274
TRB_DEBUG0 = 276
TRB_DEBUG_SIZES = [1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1]   # BEAM_DONE_CNT và BEAM_LAST_TIME 2 byte
TRB_TRIP_COUNT = 16

# Trong khối TRM: I_SEN1..8 (+0), DET1..8 (+16), TEMP1..4 (+32), I_PA1..4 (+40), I_LNA (+48); mỗi trường 2 byte.


# Giá trị thô (code) của các trường có hệ số quy đổi (sheet "bản tin giám sát TRB"):
#   TEMP TRM / TEMP MCU = °C × 128 (signed16), TEMP POWER = (°C + 45) / 175 × 65535, ẩm = % / 100 × 65535 (SHT31),
#   TRB.V = V / 0,4, TRB.I = mA / 50, xung = µs × 50 (clock 50 MHz).
def sht_temp(c): return round((c + 45) / 175 * 65535)
def sht_hum(p): return round(p / 100 * 65535)


def trb_frame(mb, trb, rng, *, isen=None, v=70, i=20, power_temp=sht_temp(40), mcu=50 * 128, humidity=sht_hum(40),
              trips=None, state=None, adar=0xFF, pa=0x0F, pg=0x0F, trm_extra=None):
    """v, i, power_temp, mcu, humidity, isen: giá trị THÔ (code) như trên đường truyền; isen: {(trm 0..3, kênh 0..7): giá trị} ghi đè I_SEN; trips: list 16 byte; trm_extra: {(trm, offset): giá trị}."""
    f = bytearray(TRB_LEN)
    f[2] = f[3] = 0x23
    f[4], f[5] = mb, trb
    for trm in range(4):
        base = TRB_TRM_OFF + trm * TRB_TRM_SIZE
        for ch in range(8):
            put(f, base + 2 * ch, rng.randint(90, 110), 2)             # I_SEN
            put(f, base + 16 + 2 * ch, rng.randint(900, 1100), 2)      # DET
        for k in range(4):
            put(f, base + 32 + 2 * k, rng.randint(35 * 128, 45 * 128), 2)   # TEMP: °C × 128
            put(f, base + 40 + 2 * k, rng.randint(45, 55), 2)          # I_PA
        put(f, base + 48, rng.randint(15, 25), 2)                      # I_LNA
    for (trm, ch), val in (isen or {}).items():
        put(f, TRB_TRM_OFF + trm * TRB_TRM_SIZE + 2 * ch, val, 2)
    for (trm, off), val in (trm_extra or {}).items():
        put(f, TRB_TRM_OFF + trm * TRB_TRM_SIZE + off, val, 2)
    put(f, TRB_V, v + rng.randint(-2, 2), 2)
    put(f, TRB_I, i + rng.randint(-1, 1), 2)
    put(f, TRB_TEMP, power_temp, 2)
    for k, t in enumerate(trips or []):
        f[TRB_TRIP0 + k] = t & 0xFF
    for k, s in enumerate(state or [4, 10, 10, 11]):   # FSM TRM: 4 idle, 10 process, 11 trip độ rộng TR
        f[TRB_STATE0 + k] = s & 0xFF
    f[TRB_ADAR], f[TRB_PA], f[TRB_PG] = adar, pa, pg
    put(f, TRB_MCU, mcu, 2)
    put(f, TRB_HUM, humidity, 2)
    f[TRB_INIT_DATA] = 0x7F                      # bit 0..6 = đã khởi tạo xong
    for k, n in {2: 3, 7: 1}.items():            # mẫu: vài bộ đếm bản tin lỗi khác 0
        put(f, TRB_ERR0 + 2 * k, n, 2)
    put(f, TRB_PERIOD_TXEN, 50000, 4)            # 1000 µs
    put(f, TRB_PULSE_TXEN, 5000, 2)              # 100 µs
    put(f, TRB_PERIOD_BEAM, 100000, 4)           # 2000 µs
    put(f, TRB_PULSE_BEAM, 10000, 2)             # 200 µs
    off = TRB_DEBUG0
    for k, n in enumerate(TRB_DEBUG_SIZES):     # 17 trường debug: giá trị mẫu tăng dần
        put(f, off, k + 1, n)
        off += n
    return seal(f, TRB_CRC_START)


# ----------------------------------------------------------------------------- bản tin PSU

PSU_LEN, PSU_CRC_START, PSU_ADDR = 310, 4, 4      # CMD 2 byte (81 81), địa chỉ ở byte 4 (index), CRC từ byte địa chỉ như TRB
PSU_CLUSTER_OFF, PSU_CLUSTER_SIZE = 5, 48
PSU_SUPPLY_OFF, PSU_RTC_OFF, PSU_TRIP_OFF, PSU_TRIP_COUNT = 197, 221, 228, 31   # PROTO_REV 2: 31 trip byte (228..258)
PSU_PWR_FT, PSU_STATE_OFF, PSU_SLOT_OFF, PSU_UPTIME_OFF, PSU_PROTO_OFF = 259, 260, 276, 285, 289
PSU_START = time.time()

# Thứ tự trường trong một cụm: (tên, số byte), trùng psumon::ClusterField.
PSU_CLUSTER_FIELDS = [
    ("I_OUT_ADC1", 3), ("TEMP_ADC1", 3), ("I_OUT_ADC2", 3), ("TEMP_ADC2", 3), ("I_OUT_ADC3", 3), ("TEMP_ADC3", 3),
    ("I_IN_AMC", 3), ("V_IN_AMC", 3),
    ("V_IN_XDP", 2), ("V_IN_XDP_PEAK", 2), ("V_IN_XDP_VALLEY", 2), ("V_OUT_XDP", 2), ("V_OUT_XDP_PEAK", 2),
    ("V_OUT_XDP_VALLEY", 2), ("I_OUT_XDP", 2), ("I_OUT_XDP_PEAK", 2), ("I_OUT_XDP_VALLEY", 2), ("I_OUT_XDP_RMS", 2),
    ("TEMP_FET", 2), ("TEMP_XDP", 2),
]
PSU_SUPPLY_FIELDS = ["I_DCM", "V_DCM", "I_5V", "V_5V", "I_3V3_1", "V_3V3_1", "I_3V3_2", "V_3V3_2"]
# Giá trị thô "bình thường" (nằm trong ngưỡng mẫu do lệnh thresholds ghi).
PSU_NORMAL = {"TEMP_ADC1": 1000, "TEMP_ADC2": 1000, "TEMP_ADC3": 1000, "I_OUT_XDP": 2000, "V_IN_XDP": 3000,
              "V_OUT_XDP": 3000, "TEMP_FET": 1200, "TEMP_XDP": 1200}
PSU_SUPPLY_NORMAL = {"V_5V": 5000, "V_3V3_1": 3300, "V_3V3_2": 3300}


def psu_frame(addr, rng, *, over=None, supply_over=None, trips=None, now=None):
    """over: {(cụm 0..3, tên trường): giá trị}; supply_over: {tên: giá trị}; trips: list tối đa 31 trip byte (TRIP1..31 = byte 228..258)."""
    f = bytearray(PSU_LEN)
    f[2] = f[3] = 0x81
    f[PSU_ADDR] = addr
    for c in range(4):
        off = PSU_CLUSTER_OFF + c * PSU_CLUSTER_SIZE
        for name, size in PSU_CLUSTER_FIELDS:
            val = PSU_NORMAL.get(name, rng.randint(100, 900)) + rng.randint(-20, 20)
            if (c, name) in (over or {}):
                val = over[(c, name)]
            put(f, off, val, size)
            off += size
    off = PSU_SUPPLY_OFF
    for name in PSU_SUPPLY_FIELDS:
        val = PSU_SUPPLY_NORMAL.get(name, rng.randint(100, 900))
        if name in (supply_over or {}):
            val = supply_over[name]
        # Supply là thanh ghi INA228: dữ liệu ở bit 23..4 (val là giá trị đã dịch), dòng có dấu bù 2 24 bit
        f[off:off + 3] = ((val << 4) & 0xFFFFFF).to_bytes(3, "big")
        off += 3
    t = time.localtime(now or time.time())
    f[PSU_RTC_OFF:PSU_RTC_OFF + 7] = bytes([t.tm_year % 100, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, 0])
    t31 = (list(trips or []) + [0] * PSU_TRIP_COUNT)[:PSU_TRIP_COUNT]
    f[PSU_TRIP_OFF:PSU_TRIP_OFF + PSU_TRIP_COUNT] = bytes(b & 0xFF for b in t31)

    def lowest_id(byte_idx):                      # mã nguyên nhân = (byte - 228) * 8 + bit, lấy bit nhỏ nhất đang set
        ids = [i * 8 + b for i in byte_idx for b in range(8) if t31[i] >> b & 1]
        return min(ids) if ids else None
    tripped = {}
    for c in range(4):
        cid = lowest_id([2 * c, 9 + 2 * c])       # TRIP1/3/5/7 (DCM MAX) và TRIP10/12/14/16 (DCM MIN) của cụm c
        if cid is not None:
            tripped[c] = cid
    if any(t31) and not tripped:                  # trip không thuộc cụm nào (INA, hệ thống): gán cho cụm 1
        tripped[0] = lowest_id(range(PSU_TRIP_COUNT))
    pwr_ft = 0
    for c in range(4):
        if c not in tripped:
            pwr_ft |= 1 << c                      # PWR_EN bit c; cụm TRIPPED đã bị cắt EN
        if c in tripped and tripped[c] == 6 + 16 * c:      # bit FT của TRIP1/3/5/7 (bit 6) -> FT tức thời
            pwr_ft |= 1 << (4 + c)
    f[PSU_PWR_FT] = pwr_ft
    for c in range(4):                            # mỗi cụm 4 byte: safe_state, trip_count u16, mã nguyên nhân
        o = PSU_STATE_OFF + 4 * c
        f[o] = 4 if c in tripped else 3
        f[o + 1:o + 3] = (1 if c in tripped else 0).to_bytes(2, "big")
        f[o + 3] = tripped[c] if c in tripped else 0xFF
    f[PSU_SLOT_OFF] = ord("A")                    # slot đang chạy
    f[PSU_UPTIME_OFF:PSU_UPTIME_OFF + 4] = int((now or time.time()) - PSU_START).to_bytes(4, "big")
    f[PSU_PROTO_OFF] = 2                          # phiên bản giao thức; app từ chối giải mã nếu khác 2
    return seal(f, PSU_CRC_START)


# ----------------------------------------------------------------------------- kịch bản


class Ctx:
    def __init__(self, mb_count, trb_per_mb, psu_first, psu_count, seed):
        self.mb_count, self.trb_per_mb = mb_count, trb_per_mb
        self.psu_first, self.psu_count = psu_first, psu_count
        self.rng = random.Random(seed)
        self.t = 0.0                      # giây kể từ lúc bắt đầu
        self.tick = 0

    def trbs(self):
        return [(m, t) for m in range(self.mb_count) for t in range(self.trb_per_mb)]

    def psus(self):
        return list(range(self.psu_first, self.psu_first + self.psu_count))


def healthy(ctx, skip_trb=(), skip_psu=(), trb_over=None, psu_over=None):
    """Bản tin khỏe mạnh cho mọi thiết bị, trừ các thiết bị bị bỏ qua; *_over: {khóa thiết bị: dict tham số ghi đè}."""
    out = []
    for mb, trb in ctx.trbs():
        if (mb, trb) not in skip_trb:
            out.append(trb_frame(mb, trb, ctx.rng, **(trb_over or {}).get((mb, trb), {})))
    for a in ctx.psus():
        if a not in skip_psu:
            out.append(psu_frame(a, ctx.rng, **(psu_over or {}).get(a, {})))
    return out


def sc_normal(ctx):
    return healthy(ctx)


def sc_warning(ctx):
    """Cần thresholds mẫu. TRB 0/0 I_SEN1 TRM1 vượt max, TRB 1/1 áp dưới min, TRB 2/2 nhiệt MCU quá cao;
    PSU 2 nhiệt ADC1 cụm 2 vượt max, PSU 4 dòng XDP cụm 4 dưới min, PSU 5 áp 5V quá cao."""
    last = ctx.psu_first + ctx.psu_count - 1
    return healthy(ctx,
                   trb_over={(0, 0): dict(isen={(0, 0): 250}), (1, 1): dict(v=40), (2, 2): dict(mcu=112 * 128)},
                   psu_over={ctx.psu_first + 1: dict(over={(1, "TEMP_ADC1"): 2500}),
                             ctx.psu_first + 3: dict(over={(3, "I_OUT_XDP"): 50}),
                             last: dict(supply_over={"V_5V": 7000})})


def sc_trip(ctx):
    """Trip code: 0/1 Trip1 bit0,2 (TRM1 I_SEN1, I_SEN3 vượt max); 3/2 Trip5 bit4,7 (TRM2 PA1, PA4 vượt max);
    5/5 Trip7 system (temp max, V min, I max); 7/0 Trip10 bit1 (TRM1 I_SEN2 dưới min); 6/3 Trip14 (PA dưới min);
    PSU 3 có trip, PSU 1 sạch."""
    def trips(**kv):
        t = [0] * TRB_TRIP_COUNT
        for k, v in kv.items():
            t[int(k[1:]) - 1] = v
        return dict(trips=t)
    mb = ctx.mb_count
    ov = {(0, 1): trips(t1=0b101), (min(3, mb - 1), 2): trips(t5=0x90), (min(5, mb - 1), 5): trips(t7=0b010101),
          (min(7, mb - 1), 0): trips(t10=0b10), (min(6, mb - 1), 3): trips(t14=0x81)}
    p = ctx.psu_first + 2
    return healthy(ctx, trb_over=ov, psu_over={p: dict(trips=[0b101, 0, 0, 0, 0x80, 0, 0, 0, 0, 1])})


def sc_leds(ctx):
    """Đèn ADAR/PG/PA: 0/0 ADAR4 lỗi; 0/1 PG TRM3 lỗi; 0/2 PA chỉ TRM1, TRM3 bật; 0/3 tất cả bằng 0."""
    return healthy(ctx, trb_over={(0, 0): dict(adar=0xF7), (0, 1): dict(pg=0b1011), (0, 2): dict(pa=0b0101),
                                  (0, 3): dict(adar=0, pa=0, pg=0)})


def sc_lost(ctx):
    """Mất kết nối rồi hồi phục theo chu kỳ 24 s: MB0 và hai PSU đầu im lặng từ giây 6 đến giây 18 của chu kỳ."""
    phase = ctx.t % 24
    if 6 <= phase < 18:
        return healthy(ctx, skip_trb={(0, t) for t in range(ctx.trb_per_mb)}, skip_psu=set(ctx.psus()[:2]))
    return healthy(ctx)


def sc_flap(ctx):
    """Trạng thái nhảy liên tục: mỗi tick khoảng 10% thiết bị có trip, 10% trip bit ngẫu nhiên."""
    ov = {}
    for dev in ctx.trbs():
        if ctx.rng.random() < 0.10:
            t = [0] * TRB_TRIP_COUNT
            t[ctx.rng.randrange(TRB_TRIP_COUNT)] = 1 << ctx.rng.randrange(8)
            ov[dev] = dict(trips=t)
    pov = {a: dict(trips=[1] + [0] * 9) for a in ctx.psus() if ctx.rng.random() < 0.3}
    return healthy(ctx, trb_over=ov, psu_over=pov)


def sc_noise(ctx):
    """Bản tin tốt xen lẫn lỗi đường truyền: byte rác, sai CRC, sai tailer, khung cụt, CMD lạ, địa chỉ ngoài dải.
    Trả về cả (bytes, nghỉ giây) để gửi khung chia mảnh."""
    r = ctx.rng
    good = healthy(ctx)
    r.shuffle(good)
    out = good[:40]
    frame = trb_frame(1, 1, r)
    bad_crc = bytearray(frame); bad_crc[100] ^= 0x55
    bad_tail = bytearray(frame); bad_tail[-1] = 0x00
    out += [bytes(r.randrange(256) for _ in range(r.randint(1, 30))),             # byte rác
            bytes(bad_crc), bytes(bad_tail),
            bytes([H1, H2, 0x77, 0x77]) + bytes(20),                              # CMD lạ
            bytes([H1, H2]),                                                      # header cụt
            trb_frame(ctx.mb_count + 5, 0, r),                                    # MB ngoài dải
            trb_frame(0, ctx.trb_per_mb + 2, r),                                  # TRB ngoài dải
            psu_frame(ctx.psu_first + ctx.psu_count + 3, r)]                      # PSU ngoài dải
    whole = trb_frame(2, 2, r)                                                    # khung tốt bị chia 3 mảnh
    out += [(whole[:100], 0.05), (whole[100:200], 0.05), whole[200:]]
    cut = psu_frame(ctx.psu_first, r)                                             # khung cụt rồi khung tốt đè lên
    out += [cut[:120], psu_frame(ctx.psu_first, r)]
    return out


SCENARIOS = {
    "normal": (sc_normal, "mọi thiết bị khỏe, không trip"),
    "warning": (sc_warning, "giá trị vượt ngưỡng min/max (chạy lệnh thresholds trước)"),
    "trip": (sc_trip, "các trip code: I_SEN, PA, system, dưới min; PSU có trip"),
    "leds": (sc_leds, "đèn ADAR/PG/PA lỗi hoặc tắt"),
    "lost": (sc_lost, "một số thiết bị im lặng rồi hồi phục (thử trạng thái Mất kết nối)"),
    "flap": (sc_flap, "trạng thái đổi liên tục"),
    "noise": (sc_noise, "rác, sai CRC/tailer, khung cụt/chia mảnh, địa chỉ ngoài dải"),
    "stress": (sc_normal, "như normal, dùng với --rate cao (ví dụ 20) để thử tải"),
}
ALL_ORDER = ["normal", "warning", "trip", "leds", "noise", "lost", "flap"]
ALL_PHASE_SECONDS = 12


def scenario_frames(name, ctx):
    if name == "all":
        name = ALL_ORDER[int(ctx.t // ALL_PHASE_SECONDS) % len(ALL_ORDER)]
    return name, SCENARIOS[name][0](ctx)


# ----------------------------------------------------------------------------- TCP (giả Gateway)


# Bản tin điều khiển là các bản tin độc lập (không còn khung tổng 107 byte có mask); qua Gateway có thêm DEV + LEN sau AB CD.
# Loại theo độ dài khung gốc và CMD: 0 = TRB A2 (14 byte), 1 = TRB beam 14 14 (17), 2 = beam RDPU (42, ba khung 14 byte, đuôi EF FF), 3 = PSU 01 01 (13).


def decode_section(bit, f):
    if bit == 0:
        ctl = f[7]
        return (f"điều khiển TRB MB{f[4] + 1}/TRB{f[5] + 1}: PA={f[6]:04b} start={ctl >> 1 & 1} clear={ctl & 1} "
                f"beamsync={ctl >> 2 & 1} mode={["normal","debug","calib","?"][ctl >> 4 & 3]} adc={ctl >> 6 & 3}" + (" (broadcast)" if f[4] == 0xFF else ""))
    if bit == 1:
        return f"beam TRB MB{f[4] + 1}/TRB{f[5] + 1}: phaseTX={f[6]} phaseRX={f[7]} ampTX={f[8]} ampRX={f[9]} CH={f[10]:04b} ADAR={f[11]:08b}"
    if bit == 2:
        parts, crc_ok = [], True
        for k in range(3):                              # ba khung 14 byte, mỗi khung một mode với giá trị riêng
            g = f[k * 14:(k + 1) * 14]
            s16 = lambda lo: int.from_bytes(g[lo:lo + 2], "little", signed=True)
            parts.append(f"[{g[9]:02X}] Esp={s16(2) / 10:.1f} Beta={s16(4) / 10:.1f} Freq={int.from_bytes(g[6:8], 'little')} MHz Mode={g[8]}")
            crc_ok = crc_ok and crc16(bytes(g[:10])) == int.from_bytes(g[10:12], "little")
        return "điều khiển beam: " + "; ".join(parts) + f", CRC (từ header) {'đúng' if crc_ok else 'SAI'}"
    return f"điều khiển PSU {f[4]}: bật cụm={f[5]:04b} clearTrip={f[6]}"


def control_kind(f):
    """Loại bản tin điều khiển của khung gốc (đã bỏ DEV + LEN), hoặc None nếu không phải."""
    if len(f) == 14 and f[2:4] == b"\xA2\xA2":
        return 0
    if len(f) == 17 and f[2:4] == b"\x14\x14":
        return 1
    if len(f) == 42 and f[12:14] == b"\xEF\xFF" and f[26:28] == b"\xEF\xFF" and f[40:42] == b"\xEF\xFF":
        return 2
    if len(f) == 13 and f[2:4] == b"\x01\x01":
        return 3
    return None


def cmd_tcp(args):
    """Giả Gateway: là TCP server, chờ app (TCP client) nối vào rồi bơm bản tin giám sát."""
    ctx = Ctx(args.mb, args.trb, args.psu_first, args.psu_count, args.seed)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.host, args.port))
    srv.listen(1)
    print(f"giả Gateway đang chờ app nối vào {args.host}:{args.port} (trong app nhập IP máy này và cổng {args.port}, bấm Kết nối). Ctrl+C để dừng.")
    try:
        while True:
            sock, peer = srv.accept()
            print(f"app {peer[0]}:{peer[1]} đã nối vào")
            if tcp_session(args, ctx, sock) is False:
                break
            print("chờ app nối lại...")
    except KeyboardInterrupt:
        pass
    finally:
        srv.close()


def empty_frame(mb, t):
    """Khung Gateway tạo cho TRB không phản hồi: AB CD 23 23 MB TRB, data và CRC toàn 0x00, E1 E2."""
    f = bytearray(TRB_LEN)
    f[0], f[1], f[2], f[3], f[4], f[5] = H1, H2, 0x23, 0x23, mb, t
    f[-2], f[-1] = T1, T2
    return bytes(f)


def burst_frames(frames, mb_count, trb_count):
    """Như Gateway thật: gom 8 TRB của mỗi MB thành một lần gửi (8 x TRB_LEN byte). TRB không có khung
    (không phản hồi / sai CRC / lỗi) được thay bằng khung rỗng (chỉ có địa chỉ, data và CRC là 0x00)."""
    trb, rest = {}, []
    for item in frames:
        data, pause = item if isinstance(item, tuple) else (item, 0)
        if len(data) > 5 and data[2:4] == b"\x23\x23" and not pause:
            trb[(data[4], data[5])] = data
        else:
            rest.append((data, pause))
    out = [(b"".join(trb.get((mb, t), empty_frame(mb, t)) for t in range(trb_count)), 0) for mb in range(mb_count)]
    return out + rest


def crc16(data, crc=0xFFFF):
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def beam_forward(t):
    """Bản tin beam do ACTL forward lên PC (chế độ Normal): AB CD 05 LEN(47) + 3 khung 14 byte (mode 01, 10, 11), little endian, CRC từ AB, đuôi EF FF."""
    import math
    out = bytearray(b"\xAB\xCD\x05\x00\x2F")
    for k, mode in enumerate((0x01, 0x10, 0x11)):
        esp = round(30 * math.sin(t / 5 + k) * 10)
        beta = round((20 * math.cos(t / 7 + k) + 5 * k) * 10)
        freq = 2000 + 50 * k + int(t // 4) % 5 * 10
        f = bytearray(b"\xAB\xCD") + (esp & 0xFFFF).to_bytes(2, "little") + (beta & 0xFFFF).to_bytes(2, "little") \
            + freq.to_bytes(2, "little") + bytes([k + 1, mode])
        f += crc16(f).to_bytes(2, "little") + b"\xEF\xFF"
        out += f
    return bytes(out)


def tcp_session(args, ctx, sock):
    sock.settimeout(0.01)
    print(f"kịch bản '{args.scenario}', {args.rate} lượt/giây, mỗi lần gửi dồn 8 bản tin TRB của một MB (TRB không phản hồi thay bằng khung rỗng chỉ có địa chỉ).")

    stop = threading.Event()
    send_lock = threading.Lock()
    resp = ConfigResponder(args.drop, args.corrupt, args.delay / 1000.0, random.Random(args.seed), log=lambda l: print("  <- app:", l.strip()))

    def reader():
        while not stop.is_set():
            try:
                data = sock.recv(4096)
                if not data:
                    print("app đã đóng kết nối")
                    stop.set()
                    return
                for reply in resp.feed(data):
                    with send_lock:
                        sock.sendall(reply)
            except socket.timeout:
                continue
            except OSError:
                stop.set()
                return

    threading.Thread(target=reader, daemon=True).start()
    start, last_name = time.time(), None
    try:
        while not stop.is_set() and (args.duration <= 0 or time.time() - start < args.duration):
            ctx.t, ctx.tick = time.time() - start, ctx.tick + 1
            name, frames = scenario_frames(args.scenario, ctx)
            if name != last_name:
                print(f"[{ctx.t:6.1f}s] kịch bản: {name} - {SCENARIOS[name][1]}")
                last_name = name
            for item in burst_frames(frames, args.mb, args.trb):
                data, pause = item if isinstance(item, tuple) else (item, 0)
                with send_lock:
                    sock.settimeout(5)
                    sock.sendall(data)
                    sock.settimeout(0.01)
                if pause:
                    time.sleep(pause)
            with send_lock:                                     # beam RDPU do ACTL forward
                sock.settimeout(5)
                sock.sendall(beam_forward(ctx.t))
                sock.settimeout(0.01)
            time.sleep(max(0.0, 1.0 / args.rate))
    except KeyboardInterrupt:
        return False
    except (BrokenPipeError, ConnectionResetError):
        print("app đã ngắt kết nối")
    finally:
        stop.set()
        sock.close()
    return True


# ----------------------------------------------------------------------------- file hex / ngưỡng


def cmd_hex(args):
    ctx = Ctx(args.mb, args.trb, args.psu_first, args.psu_count, args.seed)
    lines = 0
    with open(args.out, "w") as fh:
        for tick in range(args.ticks):
            ctx.t, ctx.tick = tick * args.tick_seconds, tick
            _, frames = scenario_frames(args.scenario, ctx)
            for item in frames:
                data = item[0] if isinstance(item, tuple) else item
                fh.write(" ".join(f"{b:02X}" for b in data) + "\n")
                lines += 1
    print(f"đã ghi {lines} dòng vào {args.out}. Đặt [monitor] replayFile={os.path.abspath(args.out)} trong actl_tool.ini.")


def cmd_thresholds(args):
    os.makedirs(args.dir, exist_ok=True)
    trb = {"TRB.V": [60, 90], "TRB.TEMP POWER": [sht_temp(10), sht_temp(80)], "TEMP MCU": [10 * 128, 90 * 128]}   # số thô (code); app quy đổi khi so ngưỡng
    for trm in range(1, 5):
        for ch in range(1, 9):
            trb[f"TRM{trm}.I SEN{ch}"] = [20, 200]
    psu = {}
    for c in range(1, 5):
        for k in (1, 2, 3):
            psu[f"C{c}.TEMP_ADC{k}"] = [100, 2000]
        psu[f"C{c}.I_OUT_XDP"] = [100, 5000]
    psu["SUPPLY.V_5V"] = [4500 << 4, 5500 << 4]      # ngưỡng cùng đơn vị thô như bản tin (chưa dịch phải 4 bit)
    for name, doc in (("thresholds.json", {"default": trb}), ("psu_thresholds.json", {"default": psu})):
        path = os.path.join(args.dir, name)
        with open(path, "w") as fh:
            json.dump(doc, fh, indent=2)
        print("đã ghi", path)
    print("Đặt hai file này cạnh file chạy của app (hoặc đổi alarm/thresholdsFile, alarm/psuThresholdsFile trong actl_tool.ini).")


# ----------------------------------------------------------------------------- RS485 giả (pty)

CALIB_LEN = 150
TRB_CFG_LEN, TRB_CFG_READ_LEN = 520, 10
PSU_CFG_LEN, PSU_CFG_READ_LEN = 915, 13


class ConfigResponder:
    """Trả lời cấu hình qua một luồng byte (cùng kết nối TCP với giám sát); nhớ cấu hình đã ghi theo thiết bị."""

    def __init__(self, drop=0.0, corrupt=0.0, delay=0.0, rng=None, log=print):
        self.drop, self.corrupt, self.delay = drop, corrupt, delay
        self.rng, self.log = rng or random.Random(), log
        self.trb, self.psu = {}, {}
        self.buf = bytearray()

    @staticmethod
    def _crc_ok(frame, start):
        n = len(frame)
        return frame[n - 2] == T1 and frame[n - 1] == T2 and crc16(bytes(frame[start:n - 4])) == (frame[n - 4] << 8 | frame[n - 3])

    def feed(self, data):
        """Nhận byte từ app, trả về danh sách bytes cần gửi lại: bản tin điều khiển (TRB A2, 14 14, beam, PSU) chỉ in ra,
        cấu hình TRB / PSU và Calib xử lý như thiết bị thật; mọi bản tin có DEV + LEN sau AB CD, bỏ đi trước khi xử lý."""
        self.buf += data
        replies = []
        unwrapped = False                                     # khung đầu buffer vừa được bỏ DEV + LEN: không xét DEV nữa (CMD 03 03 trông giống DEV 03)
        while len(self.buf) >= 4:
            b = self.buf
            if b[0] != H1 or b[1] != H2:
                del b[0]
                continue
            if b[2] == 5 and not unwrapped:                   # beam RDPU: AB CD 05 LEN(2, BE) + khối 42 byte; Gateway bỏ 5 byte đầu
                if len(b) < 5:
                    break
                n = b[3] << 8 | b[4]
                if n < 9 or n > 8192:
                    del b[0]
                    continue
                if len(b) < n:
                    break
                inner = bytes(b[5:n])
                self.log(f"  [TYPE 05, LEN {n}] -> khối beam {n - 5} byte")
                kind = control_kind(inner)
                if kind is not None:
                    self.log(f"  {decode_section(kind, inner)}")
                del b[:n]
                continue
            if b[2] == 6 and not unwrapped:                   # mode ACTL (PC debug): AB CD 06 LEN(2, BE = 13) 01 01 Mode 00 CRC E1 E2
                if len(b) < 5:
                    break
                n = b[3] << 8 | b[4]
                if n != 13:
                    del b[0]
                    continue
                if len(b) < n:
                    break
                ok = b[11] == T1 and b[12] == T2 and b[5:7] == b"\x01\x01" and crc16(bytes(b[7:9])) == (b[9] << 8 | b[10])
                mode = {0: "Normal", 1: "Debug"}.get(b[7], f"không rõ ({b[7]})")
                self.log(f"  [TYPE 06, LEN {n}] mode ACTL = {mode} ({'CRC đúng' if ok else 'CRC SAI'}); Normal: nhận lệnh từ RDPU, Debug: nhận lệnh từ PC")
                del b[:n]
                continue
            if b[2] in (1, 2, 3) and not unwrapped:           # DEV (01 TRB, 02 PSU, 03 TRSU) + LEN 2 byte big-endian = tổng độ dài khung
                if len(b) < 5:
                    break
                n = b[3] << 8 | b[4]
                if n < 9 or n > 8192:
                    del b[0]
                    continue
                if len(b) < n:
                    break
                dev = b[2]
                inner = bytes(b[:2]) + bytes(b[5:n])             # Gateway bỏ DEV + LEN, ghép lại khung gốc; CRC (từ byte địa chỉ) không đổi
                self.log(f"  [DEV {dev:02X}, LEN {n}] -> khung gốc {n - 3} byte")
                kind = control_kind(inner)
                if kind is not None:                             # bản tin điều khiển: không có trả lời, chỉ in ra
                    self.log(f"  {decode_section(kind, inner)}")
                    del b[:n]
                    continue
                b[:n] = inner
                unwrapped = True
                continue
            unwrapped = False
            cmd2 = bytes(b[2:4])
            if cmd2 == b"\xA1\xA1":
                n, kind = TRB_CFG_LEN, "ghi TRB"
            elif cmd2 == b"\xA3\xA3":
                n, kind = TRB_CFG_READ_LEN, "đọc TRB"
            elif cmd2 == b"\x18\x18":
                n, kind = CALIB_LEN, "calib TRB"
            elif cmd2 == b"\x04\x04":
                n, kind = PSU_CFG_LEN, "ghi PSU"
            elif cmd2 == b"\x03\x03":
                n, kind = PSU_CFG_READ_LEN, "đọc PSU"
            else:
                del b[0]
                continue
            if len(b) < n:
                break
            frame = bytes(b[:n])
            if not self._crc_ok(frame, 4):                    # CRC từ byte địa chỉ cho mọi khung
                self.log(f"  khung {kind} sai CRC/tailer, bỏ qua 1 byte")
                del b[0]
                continue
            del b[:n]
            replies += self._handle(kind, frame)
        return replies

    def _handle(self, kind, f):
        if kind == "calib TRB":                           # không có ACK: chỉ ghi nhận
            rx = int.from_bytes(f[6:10], "big")
            tx = int.from_bytes(f[10:14], "big")
            self.log(f"  calib MB{f[4]}/TRB{f[5]}: RX_EN={rx:08X} TX_EN={tx:08X} kênh0 phaseTX={f[14]} phaseRX={f[15]} ampTX={f[16]} ampRX={f[17]}")
            return []
        is_trb = kind.endswith("TRB")
        key = (f[4], f[5]) if is_trb else f[PSU_ADDR]
        name = f"MB{key[0]}/TRB{key[1]}" if is_trb else f"PSU {key}"
        store = self.trb if is_trb else self.psu
        if kind.startswith("ghi"):
            body = bytearray(f)
            if self.rng.random() < self.corrupt:
                pos = self.rng.randrange(8, len(f) - 8)
                body[pos] ^= 0xFF
                self.log(f"  {kind} {name}: lưu SAI một byte (offset {pos}) để thử đọc lại không khớp")
            store[key] = bytes(body)
            self.log(f"  {kind} {name}: đã lưu {len(f)} byte")
            if is_trb and f[4] != 0xFF and f[5] != 0xFF:       # TRB ghi flash xong thì phản hồi A4 (bản đang lưu); PSU không phản hồi lệnh ghi
                reply = bytearray(store[key])
                reply[2] = reply[3] = 0xA4
                self.log(f"  {kind} {name}: phản hồi A4 sau khi ghi")
                return [seal(reply, 4)]
            return []
        if self.rng.random() < self.drop:
            self.log(f"  {kind} {name}: bỏ không trả lời")
            return []
        if is_trb:
            reply = bytearray(store.get(key, bytes(TRB_CFG_LEN)))
            reply[2] = reply[3] = 0xA4
            reply[4], reply[5] = key
            crc_start, = (4,)
        else:
            reply = bytearray(store.get(key, bytes(PSU_CFG_LEN)))
            reply[2] = reply[3] = 0x82
            reply[PSU_ADDR] = key
            reply[5] = reply[6] = 0                      # Config Mask: không dùng khi trả lời
            crc_start = 4
        self.log(f"  {kind} {name}: trả lời {len(reply)} byte")
        if self.delay:
            time.sleep(self.delay)
        return [seal(reply, crc_start)]


# ----------------------------------------------------------------------------- tự kiểm tra


def check(cond, msg):
    print(("  ok   " if cond else "  LỖI  ") + msg)
    if not cond:
        check.failed += 1


check.failed = 0


def cmd_selftest(_args):
    rng = random.Random(1)
    print("bản tin giám sát:")
    t = trb_frame(3, 5, rng, trips=[1] * 16)
    check(len(t) == TRB_LEN and t[:4] == bytes([H1, H2, 0x23, 0x23]), "TRB 310 byte, CMD 2323")
    check(crc16(t[4:TRB_LEN - 4]) == (t[TRB_LEN - 4] << 8 | t[TRB_LEN - 3]) and t[TRB_LEN - 2:] == bytes([T1, T2]), "TRB CRC từ byte 4, tailer E1 E2")
    check(t[4] == 3 and t[5] == 5 and t[TRB_TRIP0:TRB_TRIP0 + 16] == bytes([1] * 16), "địa chỉ và trip code đúng vị trí")
    p = psu_frame(2, rng, trips=[0xAA] * 10)
    check(len(p) == PSU_LEN and p[2:4] == b"\x81\x81" and p[PSU_ADDR] == 2, "PSU 310 byte, CMD 81 81, địa chỉ ở byte 4")
    check(crc16(p[4:306]) == (p[306] << 8 | p[307]), "PSU CRC từ byte địa chỉ (index 4), giống TRB")
    check(p[PSU_TRIP_OFF:PSU_TRIP_OFF + 10] == bytes([0xAA] * 10), "PSU trip code đúng vị trí")
    check(PSU_CLUSTER_OFF + 4 * PSU_CLUSTER_SIZE == PSU_SUPPLY_OFF and sum(s for _, s in PSU_CLUSTER_FIELDS) == PSU_CLUSTER_SIZE,
          "cụm PSU 48 byte, Supply ngay sau 4 cụm")

    print("kịch bản:")
    ctx = Ctx(20, 8, 1, 5, 1)
    for name in list(SCENARIOS) + ["all"]:
        ctx.t = 0
        _, frames = scenario_frames(name, ctx)
        check(len(frames) > 0, f"'{name}' sinh {len(frames)} bản tin")
    ctx.t = 10
    check(len(sc_lost(ctx)) == len(sc_normal(ctx)) - 8 - 2, "'lost' bỏ 8 TRB của MB0 và 2 PSU trong giai đoạn mất kết nối")

    print("giải mã lệnh app gửi xuống (bản tin độc lập, có DEV + LEN sau AB CD):")
    def env(dev, f):
        f = bytes(f)
        n = len(f) + 3
        return f[:2] + bytes([dev]) + n.to_bytes(2, "big") + f[2:]
    def decoded(dev, f):
        lines = []
        ConfigResponder(rng=random.Random(9), log=lines.append).feed(env(dev, f))
        return [l for l in lines if "DEV" not in l]
    ctl = bytearray(14); ctl[2] = ctl[3] = 0xA2; ctl[4], ctl[5], ctl[6], ctl[7] = 7, 3, 5, 0x03
    lines = decoded(1, seal(ctl, 4))
    check(len(lines) == 1 and "MB8/TRB4" in lines[0], "điều khiển TRB A2 (14 byte + DEV 01 + LEN)")
    bt = bytearray(17); bt[2] = bt[3] = 0x14; bt[4], bt[5], bt[6], bt[10] = 1, 2, 9, 0b0101
    lines = decoded(1, seal(bt, 4))
    check(len(lines) == 1 and "beam TRB MB2/TRB3" in lines[0] and "phaseTX=9" in lines[0], "beam TRB 14 14 (17 byte)")
    pc = bytearray(13); pc[2] = pc[3] = 0x01; pc[4], pc[5], pc[6] = 4, 0b1010, 1
    lines = decoded(2, seal(pc, 4))
    check(len(lines) == 1 and "PSU 4" in lines[0] and "1010" in lines[0], "điều khiển PSU 01 01 (13 byte + DEV 02 + LEN)")
    bm = bytearray()
    for m, (esp, beta, freq, mode) in zip((0x01, 0x10, 0x11), ((123, -45, 2400, 5), (-10, 0, 100, 6), (32767, -32768, 65535, 255))):
        k = bytearray(14); k[0], k[1] = H1, H2; k[2:4] = esp.to_bytes(2, "little", signed=True); k[4:6] = beta.to_bytes(2, "little", signed=True)
        k[6:8] = freq.to_bytes(2, "little"); k[8], k[9] = mode, m
        k[10:12] = crc16(bytes(k[:10])).to_bytes(2, "little"); k[12], k[13] = 0xEF, 0xFF
        bm += k
    bw = b"\xAB\xCD\x05\x00\x2F" + bytes(bm)
    check(len(bw) == 47, "beam 42 byte: AB CD 05 LEN=47 đặt trước khối 42 byte")
    lines = []
    ConfigResponder(rng=random.Random(9), log=lines.append).feed(bw)
    lines = [l for l in lines if "TYPE" not in l]
    check(len(lines) == 1 and "[01] Esp=12.3 Beta=-4.5 Freq=2400 MHz Mode=5" in lines[0] and "[10] Esp=-1.0" in lines[0]
          and "[11] Esp=3276.7 Beta=-3276.8 Freq=65535 MHz Mode=255" in lines[0] and "đúng" in lines[0], "điều khiển beam (giá trị riêng từng mode, CRC từ header)")

    mode_lines = []
    for m in (1, 0):
        fr = bytearray(b"\xAB\xCD\x06\x00\x0D\x01\x01" + bytes([m, 0]))
        fr += crc16(bytes(fr[7:9])).to_bytes(2, "big") + b"\xE1\xE2"
        ConfigResponder(rng=random.Random(9), log=mode_lines.append).feed(bytes(fr))
    check(len(mode_lines) == 2 and "Debug" in mode_lines[0] and "Normal" in mode_lines[1] and all("CRC đúng" in l for l in mode_lines), "mode ACTL (TYPE 06): giải mã Normal / Debug, CRC phủ Mode + dự phòng")

    print("cấu hình, Calib qua cùng kết nối TCP (có DEV + LEN sau AB CD):")
    r = ConfigResponder(rng=random.Random(2), log=lambda *_: None)
    w = bytearray(TRB_CFG_LEN); w[2] = w[3] = 0xA1; w[4], w[5] = 6, 2; w[10:14] = b"\x01\x02\x03\x04"
    out = r.feed(env(1, seal(w, 4)))
    check(len(out) == 1 and out[0][2:4] == b"\xA4\xA4" and out[0][10:14] == b"\x01\x02\x03\x04", "ghi TRB: TRB phản hồi A4 sau khi ghi")
    rd = bytearray(TRB_CFG_READ_LEN); rd[2] = rd[3] = 0xA3; rd[4], rd[5] = 6, 2
    out = r.feed(env(1, seal(rd, 4)))
    check(len(out) == 1 and len(out[0]) == TRB_CFG_LEN and out[0][2:4] == b"\xA4\xA4" and out[0][10:14] == b"\x01\x02\x03\x04"
          and crc16(out[0][4:516]) == (out[0][516] << 8 | out[0][517]), "đọc TRB trả đúng cấu hình đã ghi (A4A4)")
    w = bytearray(PSU_CFG_LEN); w[2] = w[3] = 0x04; w[PSU_ADDR] = 3; w[5] = w[6] = 0xFF; w[500:504] = b"\xDE\xAD\xBE\xEF"
    r.feed(env(2, seal(w, 4)))
    rd = bytearray(PSU_CFG_READ_LEN); rd[2] = rd[3] = 0x03; rd[PSU_ADDR] = 3
    out = r.feed(env(2, seal(rd, 4)))
    check(len(out) == 1 and len(out[0]) == PSU_CFG_LEN and out[0][2:4] == b"\x82\x82" and out[0][500:504] == b"\xDE\xAD\xBE\xEF"
          and crc16(out[0][4:911]) == (out[0][911] << 8 | out[0][912]), "đọc PSU trả đúng cấu hình đã ghi (82 82)")
    noisy = ConfigResponder(drop=1.0, rng=random.Random(3), log=lambda *_: None)
    check(noisy.feed(env(2, seal(bytearray(rd), 4))) == [], "--drop 1.0: không trả lời")
    chunks = env(2, seal(bytearray(rd), 4))
    split = [r.feed(chunks[:5]), r.feed(chunks[5:])]
    check(split[0] == [] and len(split[1]) == 1, "nhận khung bị chia mảnh")
    logged = []
    ctl_r = ConfigResponder(rng=random.Random(4), log=logged.append)
    cal = bytearray(CALIB_LEN); cal[2] = cal[3] = 0x18; cal[4], cal[5] = 2, 5; cal[6] = 0x80; cal[13] = 0x01; cal[14:18] = bytes([11, 12, 13, 14])
    logged.clear()
    check(ctl_r.feed(env(1, seal(cal, 4))) == [] and any("calib MB2/TRB5: RX_EN=80000000 TX_EN=00000001" in l and "phaseTX=11" in l for l in logged), "nhận bản tin Calib 18 18 (150 byte)")
    junk = r.feed(b"\x00\xFF\xAB" + env(2, seal(bytearray(rd), 4)))
    check(len(junk) == 1, "bỏ qua byte rác phía trước")

    print("không có lỗi" if not check.failed else f"{check.failed} lỗi")
    return 1 if check.failed else 0


# ----------------------------------------------------------------------------- dòng lệnh


def cmd_list(_args):
    for name, (_, doc) in SCENARIOS.items():
        print(f"  {name:8s} {doc}")
    print(f"  {'all':8s} lần lượt {', '.join(ALL_ORDER)}, mỗi giai đoạn {ALL_PHASE_SECONDS} s")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p):
        p.add_argument("--scenario", default="normal", choices=list(SCENARIOS) + ["all"])
        p.add_argument("--mb", type=int, default=20, help="số mother board (system/mbCount)")
        p.add_argument("--trb", type=int, default=8, help="số TRB mỗi MB (system/trbPerMb)")
        p.add_argument("--psu-first", type=int, default=0, help="địa chỉ PSU đầu trong bản tin (psu/firstAddrRaw), 0..4 hiển thị là PSU 1..5")
        p.add_argument("--psu-count", type=int, default=5, help="số PSU (psu/count)")
        p.add_argument("--seed", type=int, default=1)

    p = sub.add_parser("list"); p.set_defaults(fn=cmd_list)
    p = sub.add_parser("tcp"); common(p); p.set_defaults(fn=cmd_tcp)
    p.add_argument("--host", default="0.0.0.0", help="địa chỉ lắng nghe"); p.add_argument("--port", type=int, default=5000)
    p.add_argument("--rate", type=float, default=2.0, help="số lượt gửi đủ mọi thiết bị mỗi giây")
    p.add_argument("--duration", type=float, default=0, help="giây; 0 = chạy mãi")
    p.add_argument("--drop", type=float, default=0.0, help="xác suất bỏ không trả lời lệnh đọc cấu hình")
    p.add_argument("--corrupt", type=float, default=0.0, help="xác suất lưu sai một byte khi ghi cấu hình (thử đọc lại không khớp)")
    p.add_argument("--delay", type=float, default=0.0, help="ms trễ trước khi trả lời cấu hình")
    p = sub.add_parser("hex"); common(p); p.set_defaults(fn=cmd_hex)
    p.add_argument("out"); p.add_argument("--ticks", type=int, default=10, help="số lượt")
    p.add_argument("--tick-seconds", type=float, default=1.0, help="thời gian mô phỏng mỗi lượt (cho 'lost', 'all')")
    p = sub.add_parser("thresholds"); p.set_defaults(fn=cmd_thresholds)
    p.add_argument("--dir", default=".", help="thư mục ghi (cạnh file chạy của app)")
    p = sub.add_parser("selftest"); p.set_defaults(fn=cmd_selftest)

    args = ap.parse_args()
    sys.exit(args.fn(args) or 0)


if __name__ == "__main__":
    main()
