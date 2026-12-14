# RDPU Sim

Phần mềm PC (Qt 6, C++17, QWidget) **giả lập khối điều khiển trung tâm (RDPU)** của hệ thống 20 mother board × 8 TRB và 5 PSU. Tách ra từ ACTL Tool (nhánh `claude/ecstatic-mayer-ds8syt`), chỉ giữ lại:

| Chức năng | Đường truyền |
|---|---|
| Giám sát TRB và PSU (tổng quan, chi tiết TRB, PSU, tỉ lệ lỗi bản tin) | Ethernet, nối tới ACTL (Gateway) |
| Điều khiển TRB (`A2 A2`, beam TRB `14 14`) và PSU (`01 01`) | Ethernet, nối tới ACTL |
| Gửi bản tin **beam RDPU 47 byte** (`AB CD 05 LEN` + 42 byte) | **RS422 COM** (không qua Ethernet) |
| Ghi log giám sát (`.alog`) và tab Xem log | |

Không còn: cấu hình TRB/PSU, nạp code FPGA/STM32, Calib, Debug COM, giả lập TRB phía thiết bị (đều nằm ở ACTL Tool).

Dự kiến thử: **hai luồng Ethernet cùng lúc tới một ACTL** (PC chạy ACTL Tool và RDPU chạy phần mềm này), cộng đường RS422 gửi beam. Phần mềm chỉ là một TCP client nên số kết nối đồng thời do ACTL quyết định. Mỗi đường truyền là một `Link` riêng trên thread I/O (xem "Kiến trúc"), thêm đường mới sau này = thêm một transport và một `Link` trong `main.cpp`.

Code đã biên dịch và chạy test trên Linux với Qt 6.4. Chưa thử trên Windows và chưa thử với ACTL, TRB, PSU, cổng RS422 thật.

## Kiến trúc hệ thống (RDPU / ACTL / PC)

ACTL kết nối với hai thành phần qua **hai đường Ethernet và một đường RS422**:

- **RDPU (phần mềm này)**: **luồng chính**, đại diện mode **Normal**. Một đường Ethernet (giám sát, điều khiển) và đường RS422 (beam 47 byte).
- **PC (ACTL Tool, nhánh `claude/ecstatic-mayer-ds8syt`)**: **luồng debug**, đại diện mode **Debug**, một đường Ethernet.

PC debug gửi **bản tin mode** cho ACTL (`AB CD 06 00 0D 01 01 Mode 00 CRC E1 E2`, Mode 0 = Normal, 1 = Debug); ACTL dựa vào đó quyết định nhận lệnh điều khiển từ RDPU (Normal) hay từ PC (Debug). Bản tin mode do PC gửi, **RDPU Sim không gửi**; khi ACTL đang ở mode Debug thì lệnh điều khiển từ RDPU Sim có thể bị ACTL bỏ qua.

## Kết nối

```
RDPU Sim ── TCP/Ethernet (ACTL là server) ─────────── ACTL ── MB 1..20 ── TRB 1..8
        │                                                └──── PSU
        └─ RS422 COM (chỉ gửi beam 47 byte) ───────────── RDPU/TRB nhận beam
```

Bấm thẻ kết nối ở góc trên bên trái để mở cửa sổ có hai dòng:

- **ACTL (ETH)**: IP và cổng của ACTL, nút Kết nối / Ngắt. App cũng tự nối khi mở và tự nối lại mỗi 2 giây khi mất kết nối. Nhớ trong `rdpu_sim.ini` (`monitor/gatewayAddress`, `monitor/gatewayPort`).
- **RS422 beam**: chọn cổng COM, baud (mặc định 115200), Kết nối / Ngắt. Nhớ trong `beam/port`, `beam/baud`. Mở cổng xong đặt RTS = true. Đường này chỉ gửi, không nhận bản tin nào.

Địa chỉ TRB là cặp (MB 0–19, TRB 0–7) trên đường truyền, hiển thị là MB1–MB20, TRB1–TRB8; `FF FF` là broadcast. Địa chỉ PSU trong bản tin là 0..4, hiển thị PSU 1..5.

## Biên dịch

Cần Qt 6 (Core, Network, SerialPort, Widgets, Test), CMake ≥ 3.16 và trình biên dịch C++17.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

File chạy là `build/RDPU_Sim`. Test: `trb_test` (bản tin, tách khung, giám sát, cảnh báo, điều khiển, ngưỡng, log nén), `psu_test` (phần PSU) và `beam_serial_test` (chỉ Unix: gửi 47 byte beam (`AB CD 05 LEN` + 42 byte) qua cổng COM giả bằng cặp pty, kiểm tra không thêm byte nào).

## Sử dụng

- **Tổng quan**: tab Trạng thái (mỗi ô là một TRB, bên dưới là lưới PSU 5 × 4 cụm DCM + Supply; bấm vào ô để mở trang chi tiết) và tab Tỉ lệ lỗi bản tin (khung trả lời rỗng toàn 00 trên tổng số trả lời, cửa sổ trượt 100 lần).
- **Chi tiết TRB**: toàn bộ số liệu giám sát, trip code, INIT DATA, bộ đếm bản tin lỗi; giá trị quá ngưỡng tô màu, rê chuột để xem min/max. Bên phải là lệnh điều khiển (PA, Start, chế độ, Clear trip, Beamsync) và beam TRB (`14 14`). Mỗi lệnh ghi đè cả PA, Start/Stop và chế độ; chỉ một TRB được ở chế độ Debug.
- **PSU**: số liệu thô của 4 cụm DCM, nguồn phụ, RTC và **trip code theo nhóm** (Cụm 1..4, INA1..4, Hệ thống; chỉ thị "Khác" chỉ hiện khi có bit set chưa gán ý nghĩa): mỗi nhóm một chỉ thị kèm số bit trip đang set, bấm để xem bảng chi tiết có tên từng bit (chỉ bit có ý nghĩa). Bản tin giám sát theo **PROTO_REV 2** (31 trip byte, PWR_EN/FT ở byte 259, từng cụm có safe_state + trip_count u16 + mã nguyên nhân, uptime...; app từ chối giải mã nếu byte 289 khác 2). Cột phải: lệnh điều khiển (bật cụm, Clear trip; mỗi lệnh ghi đè bật/tắt cả 4 cụm nên luôn có hộp xác nhận), trạng thái từng cụm, trip gần nhất (nguyên nhân giữ lại sau Clear trip), xác nhận trip mới, lệnh cuối và bộ đếm liên lạc (chỉ xem theo độ tăng). Trip mới được phát hiện bằng trip_count (kể cả trip lỡ, reset PSU) và ghi sự kiện kèm cả 31 trip byte vào log. Chi tiết: `docs/psu_messages.md`.
- **Giả lập beam RDPU**: nhập Esp, Beta, Freq, Mode riêng cho ba mode `01`, `10`, `11`, gửi một lần hoặc theo chu kỳ (mặc định 10 ms, `beam/periodMs`); nút **Áp dụng** để sửa nhiều ô rồi gửi giá trị mới một lần. Gửi qua RS422 COM, ô hex cho xem trước đúng 47 byte sẽ gửi (phần đầu `AB CD 05 00 2F` rồi 3 khung 14 byte) (định dạng ở `docs/control_frame.md`).
- **Xem log**: đọc file `.alog` (nhiều file cùng lúc trên một trục thời gian), mỗi trường tích là một đồ thị (tối đa 12 đồ thị, 16 đường), lăn chuột phóng to, kéo để dịch, nhấp đúp xem toàn bộ; vạch đỏ đánh dấu mỗi lần trip; bảng sự kiện bên dưới.
- **Khung log**: tab Sự kiện và Hex thô (bật bằng "Hiện bản tin hex"; nhãn `[monitor]` là Ethernet, `[beam]` là RS422); mỗi trang chỉ hiện log của mình. Nút Ghi log, Hẹn giờ, Mở thư mục log ở góc khung.

### Trạng thái X và ?

Gateway thay khung của TRB/PSU không phản hồi bằng **khung rỗng** (data và CRC toàn 00). **X chỉ khi nhận khung rỗng**; **? chỉ khi không nhận được khung nào** (kể cả rỗng) quá `system/staleMs` (mặc định 3000 ms): thiết bị chuyển Mất kết nối, giữ số liệu cuối. Màu ưu tiên Trip (đỏ) > Quá ngưỡng (cam) > Tốt (xanh lá). PG (Power Good) của TRM nào bằng 0 thì TRB tính là Trip.

### Ngưỡng cảnh báo và quy đổi

- Không còn trang cấu hình nên ngưỡng min/max đến từ file `thresholds.json` (TRB, khóa `"mb/trb"` hoặc `default`) và `psu_thresholds.json`, tạo ở lần chạy đầu. Có thể dùng chung file do ACTL Tool đã đọc từ thiết bị. File lưu **số thô** như trong cấu hình thiết bị; ngưỡng 0 ở một phía = tắt phía đó. `python3 tools/mock_gateway.py thresholds --dir build` ghi ngưỡng mẫu.
- Số thô được quy đổi khi hiển thị và so ngưỡng theo bảng công thức bên dưới; ngưỡng tương ứng được quy đổi cùng công thức. File log lưu byte thô, đồ thị áp công thức khi vẽ.

**Công thức quy đổi giám sát TRB** (theo sheet "Bản tin giám sát TRB" của file Tổng hợp bản tin; trang Chi tiết TRB, tooltip, ngưỡng và đồ thị Xem log đều hiện giá trị đã quy đổi, tên trường ghi đơn vị):

| Trường | Công thức | Đơn vị |
|---|---|---|
| I SEN1..8 (mỗi TRM) | `raw × 2500 / 4096 / 0,6` (shunt 30 mΩ × INA4290 20 V/V; ≈ 1,0173 mA/LSB) | mA |
| DET1..8 (ADC detector) | `raw × 2,5 / 4096` (AD7490, VREF 2,5 V, 12 bit) | V |
| TEMP1..4 (mỗi TRM), TEMP MCU | `signed16(raw) × 0,0078125` (TMP117) | °C |
| I PA1..4 | `raw × 2500 / 4096 / 0,337` (IMON 246 µA/A × 1,37 kΩ; ≈ 1,8110 mA/LSB) | mA |
| I LNA | `raw × 2500 / 4096 / 2` (0,1 Ω × 20 V/V; ≈ 0,3052 mA/LSB) | mA |
| TRB.V (điện áp TRB) | `raw × 0,4` (LTC4260 SOURCE, mã 8 bit ở byte thấp) | V |
| TRB.I (dòng TRB) | `raw × 50` (LTC4260 SENSE 0,3 mV/LSB trên 6 mΩ) | mA |
| TEMP POWER (SHT31) | `-45 + 175 × raw / 65535` | °C |
| HUMIDITY POWER (SHT31) | `100 × raw / 65535` | % |
| PERIOD / PULSE TXEN, BEAMSYNC | `raw × 20 ns = raw / 50` (clock 50 MHz); tần số = 50000 / raw kHz; PULSE bão hòa FFFF = 1,31 ms | µs |

Trip code, trạng thái, bộ đếm bản tin lỗi và các trường debug giữ giá trị thô. Cấu hình và `thresholds.json` vẫn lưu/nhập **số thô**; ngưỡng được quy đổi cùng công thức khi so sánh và hiển thị. File `.alog` lưu byte thô, quy đổi lúc vẽ nên log cũ cũng hiện đúng đơn vị. Công suất detector (dBm) cần bảng calib riêng nên chỉ hiện điện áp.

## File cấu hình và dữ liệu

Nằm cạnh file chạy, tạo ở lần chạy đầu.

| File | Nội dung |
|---|---|
| `rdpu_sim.ini` | Địa chỉ ACTL, cổng COM beam, số lượng thiết bị, log |
| `thresholds.json`, `psu_thresholds.json` | Ngưỡng min/max (số thô) |
| `logs/RDPU_....alog` | Log nhị phân nén, mỗi lần ghi một file chứa mọi TRB, PSU và sự kiện; tự chia file khi đạt `log/maxFileMb` (mặc định 100 MB). Định dạng ở `services/log_file.h` |

## Thử khi chưa có ACTL

`tools/mock_gateway.py` (Python 3) giả ACTL: là TCP server cổng 5000, bơm bản tin giám sát giả (kịch bản `normal`, `warning`, `trip`, `lost`, `noise`, ...) và in ra các lệnh điều khiển nhận được:

```
python3 tools/mock_gateway.py tcp --scenario all --rate 2
python3 tools/mock_gateway.py hex replay.hex --scenario trip   # file hex cho monitor/replayFile
python3 tools/mock_gateway.py selftest
```

Đường beam thử bằng cặp cổng COM ảo (ví dụ `socat -d -d pty,raw,echo=0 pty,raw,echo=0`), đọc đầu kia để xem 47 byte.

## Kiến trúc

```
ui/        Giao diện, chỉ đọc model và gọi service
services/  trb_monitor, trb_control, psu_monitor, psu_control, alarm_engine, log_recorder, log_file
model/     device_store (TRB), psu_store (PSU), thresholds
proto/     Định nghĩa bản tin; field_table mô tả trường dùng chung cho giải mã, đóng gói, hiển thị, log, ngưỡng
core/      transport (TCP client, serial, phát lại file), frame_parser, link
app/       settings, context   (main.cpp ở gốc)
tests/     Test cho từng lớp, dùng transport giả
```

Mỗi `Link` gồm một transport, bộ tách khung và hàng đợi gửi có ưu tiên, timeout và gửi lại. Hiện có hai link chạy trên một thread I/O: `monitor` (TCP tới ACTL) và `beam` (COM, registry rỗng). Service và giao diện chạy trên thread chính.

- **Thêm đường truyền**: tạo transport và `Link` trong `main.cpp`, thêm vào `AppContext` và một dòng trong cửa sổ kết nối (`ui/main_window.cpp`, `watchLink`).
- **Thêm chức năng**: viết một service, đăng ký các CMD nhận của nó vào `FrameRegistry`, thêm một trang trong `ui/`.
- **Thêm trường vào bản tin**: thêm một dòng trong bảng trường ở `proto/`.

## Việc còn lại

- ACK cho lệnh điều khiển TRB và PSU; bảng trip code PSU; công thức quy đổi của PSU (TRB đã có đủ).
- Các đường truyền khác ngoài Ethernet và RS422 (theo kế hoạch).
- Chưa kiểm tra với ACTL thật khi hai luồng Ethernet chạy đồng thời.
