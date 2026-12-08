# Bản tin PSU chi tiết

Tài liệu này tổng hợp mọi bản tin liên quan tới PSU trong ACTL Tool: giám sát, điều khiển, cấu hình và nạp code STM32. Bảng trường được sinh trực tiếp từ bảng định nghĩa trong mã nguồn (`proto/psu_*_proto.cpp`, `proto/stm_ota_proto.cpp`) nên khớp với phần mềm.

## 1. Quy ước chung

| Mục | Nội dung |
|---|---|
| Khung | `AB CD` + **CMD 2 byte** + địa chỉ PSU + dữ liệu + **CRC16** (2 byte) + `E1 E2` |
| CRC | CRC16-CCITT-FALSE (đa thức 0x1021, khởi tạo 0xFFFF), **tính từ byte địa chỉ (ngay sau CMD, bỏ CMD ra như TRB) đến hết dữ liệu**, ghi **byte cao trước** |
| Thứ tự byte | Mọi số nhiều byte đều **big-endian** (byte cao trước), **không dấu**, trừ dòng Supply (`I_*`) và ngưỡng dòng Supply có dấu bù 2 |
| Vị trí byte | Trong tài liệu này byte đếm **từ 1**: `AB` = 1, `CD` = 2, CMD = 3-4, địa chỉ = 5 |
| Địa chỉ PSU | 1 byte, **trong bản tin là 0 đến 4**; giao diện, nhật ký và thông báo hiển thị **PSU 1 đến 5** (hiển thị = địa chỉ + 1, như MB/TRB). Cài đặt `psu/count`, `psu/firstAddrRaw` (mặc định 0) |
| Giá trị | Giá trị giám sát là **số thô** (chưa có công thức quy đổi); riêng Supply là thanh ghi INA228 và được dịch phải 4 bit khi hiển thị (mục 2.2) |
| ACK | Điều khiển và ghi cấu hình **không có ACK**; ACK chỉ có trong nạp code STM32 |

### Đường truyền

| Chức năng | Đường | Ghi chú |
|---|---|---|
| Giám sát `81 81` | Ethernet (TCP, app là client, Gateway là server) | Gateway chuyển tiếp lên app |
| Điều khiển `01 01` | Ethernet (cùng đường giám sát) | Ưu tiên cao hơn mọi lệnh khác trong hàng đợi |
| Hỏi/ghi cấu hình `03 03`, `04 04`, `82 82` | Ethernet (cùng đường giám sát) | Hỏi đáp: mỗi lúc chỉ một chức năng cấu hình hoặc nạp code chạy |
| Nạp code STM32 `90`-`98` | Ethernet (cùng đường giám sát) | Lần lượt từng PSU |

### Bảng tổng hợp bản tin

| Bản tin | CMD | Hướng | Độ dài (byte) | Ghi chú |
|---|---|---|---|---|
| Giám sát PSU | `81 81` | PSU → app | 310 | Số liệu 4 cụm DCM, nguồn phụ, RTC, trip |
| Điều khiển PSU | `01 01` | app → PSU | 13 | Bật/tắt 4 cụm, Clear trip; không ACK |
| Hỏi giám sát PSU | `02 02` | app/Gateway → PSU | 13 | Trả lời `81 81`; app có hàm dựng khung nhưng chưa tự gửi |
| Hỏi cấu hình PSU | `03 03` | app → PSU | 13 | Trả lời bằng `82 82` |
| Trả lời cấu hình PSU | `82 82` | PSU → app | 915 | Cùng bố cục khung ghi |
| Ghi cấu hình PSU | `04 04` | app → PSU | 915 | Không ACK; app đọc lại để kiểm tra |
| STM32 BEGIN | `90 90` | app → PSU | 17 | Kích thước, CRC32 (không còn version u32) |
| STM32 DATA | `91 91` | app → PSU | 269 | Mỗi gói 256 byte |
| STM32 END | `92 92` | app → PSU | 9 | PSU kiểm CRC32 toàn ảnh |
| STM32 COMMIT | `93 93` | app → PSU | 9 | Kích hoạt ảnh mới, PSU reset |
| STM32 ACK | `94 94` | PSU → app | 17 | Trả lời ERASE/BEGIN/DATA/END/COMMIT/INFO/ENTER_REC |
| STM32 INFO | `95 95` | app → PSU | 9 | Hỏi slot (`A` app / `R` recovery) và trạng thái trial (Info = 0) |
| STM32 GET_VERSION | `99 99` | app → PSU | 9 | Hỏi chuỗi version (app và recovery đều trả lời) |
| STM32 SET_VERSION | `9A 9A` | app → PSU | 41 | Đặt chuỗi version ASCII 32 byte; chỉ ở recovery, sau ERASE và trước END |
| STM32 trả lời version | `A9 A9` | PSU → app | 41 | Chuỗi version (rỗng = chưa đặt) |
| STM32 ERASE | `96 96` | app → PSU | 9 | Xóa vùng app (chỉ ở recovery); một ACK duy nhất khi xóa xong |
| STM32 ENTER_REC | `98 98` | app → PSU | 9 | Vào recovery: ACK rồi reset ~50 ms sau |

Firmware PSU **không tự phát**: chỉ trả lời, và trả ra đúng cổng đã nhận lệnh. Khung hỏi giám sát `02 02` (13 byte: `AB CD 02 02 Addr 00 00 00 00 CRC E1 E2`) do Gateway gửi; app chỉ nhận khung `81 81` Gateway chuyển lên (có sẵn hàm dựng `02 02` trong `proto/psu_monitor_proto`). Khung gửi sai địa chỉ thì PSU bỏ qua, không phản hồi.

## 2. Giám sát `81 81` (310 byte)

Bố cục: `[AB CD][81 81][Addr][CỤM 1..4: 4 x 48 B][SUPPLY 24 B][RTC 7 B][TRIP 31 B][PWR_EN/FT 1 B][Từng cụm 4 x 4 B][Slot, lệnh cuối, bộ đếm, uptime, PROTO_REV][Dự phòng 16 B][CRC 2 B][E1 E2]`

**Bản tin PROTO_REV 2** (nguồn chuẩn: `PC_MONITOR_GUIDE`, `PSU_Message_Spec_newTripCodeMonitor_v4`): chỉ đổi nội dung từ byte 229 (đếm từ 1; hướng dẫn gốc đếm từ 0, nên nhỏ hơn 1). Khung vẫn 310 byte, CRC vẫn từ byte 5 đến 306. Offset cũ (từ byte 239) không còn đúng; app **từ chối giải mã** khi PROTO_REV (byte 290) khác 2.

| Byte | Đoạn | Nội dung |
|---|---|---|
| 1-2 | Header | `AB CD` |
| 3-4 | CMD | `81 81` |
| 5 | Địa chỉ | Địa chỉ PSU |
| 6-53 | Cụm 1 | 48 byte (xem bảng bên dưới) |
| 54-101 | Cụm 2 | Cùng bố cục cụm 1, mọi byte cộng thêm 48 |
| 102-149 | Cụm 3 | Cộng thêm 96 |
| 150-197 | Cụm 4 | Cộng thêm 144 |
| 198-221 | Supply | 8 giá trị x 3 byte |
| 222-228 | RTC | 7 byte, mỗi trường 1 byte |
| 229-259 | Trip | 31 trip byte (TRIPn = byte 228 + n), mục 2.4 |
| 260-290 | Trạng thái firmware | PWR_EN/FT, từng cụm (safe_state, trip_count, nguyên nhân), slot, lệnh cuối, bộ đếm, uptime, PROTO_REV; mục 2.5 |
| 291-306 | Dự phòng | 16 byte (`00`) |
| 307-308 | CRC | CRC16 từ byte 5 (địa chỉ) đến byte 306 |
| 309-310 | Đuôi | `E1 E2` |

### 2.1 Một cụm DCM (cụm 1, byte 6-53)

Mỗi cụm có 8 giá trị 3 byte (6 giá trị ADC và 2 giá trị AMC) rồi 12 giá trị 2 byte (XDP). Với cụm n, tên trường là `Cn.<tên>` và vị trí cộng thêm 48 x (n - 1).

| Byte | Dài | Tên trường | Nhãn giao diện |
|---|---|---|---|
| 6-8 | 3 | I_OUT_ADC1 | Dòng Output ADC 1 |
| 9-11 | 3 | TEMP_ADC1 | Nhiệt độ ADC 1 |
| 12-14 | 3 | I_OUT_ADC2 | Dòng Output ADC 2 |
| 15-17 | 3 | TEMP_ADC2 | Nhiệt độ ADC 2 |
| 18-20 | 3 | I_OUT_ADC3 | Dòng Output ADC 3 |
| 21-23 | 3 | TEMP_ADC3 | Nhiệt độ ADC 3 |
| 24-26 | 3 | I_IN_AMC | Dòng Input AMC |
| 27-29 | 3 | V_IN_AMC | Áp Input AMC |
| 30-31 | 2 | V_IN_XDP | Áp XDP (VIN) |
| 32-33 | 2 | V_IN_XDP_PEAK | Áp XDP PEAK (VIN) |
| 34-35 | 2 | V_IN_XDP_VALLEY | Áp XDP VALLEY (VIN) |
| 36-37 | 2 | V_OUT_XDP | Áp XDP (VOUT) |
| 38-39 | 2 | V_OUT_XDP_PEAK | Áp XDP PEAK (VOUT) |
| 40-41 | 2 | V_OUT_XDP_VALLEY | Áp XDP VALLEY (VOUT) |
| 42-43 | 2 | I_OUT_XDP | Dòng tổng XDP (IOUT) |
| 44-45 | 2 | I_OUT_XDP_PEAK | Dòng tổng XDP PEAK (IOUT) |
| 46-47 | 2 | I_OUT_XDP_VALLEY | Dòng tổng XDP VALLEY (IOUT) |
| 48-49 | 2 | I_OUT_XDP_RMS | Dòng tổng XDP RMS (IOUT) |
| 50-51 | 2 | TEMP_FET | Nhiệt độ FET |
| 52-53 | 2 | TEMP_XDP | Nhiệt độ XDP |

### 2.2 Nguồn phụ (Supply, byte 198-221)

Supply lấy từ 4 INA228: INA1 = `I_DCM`/`V_DCM`, INA2 = `I_5V`/`V_5V`, INA3 = `I_3V3_1`/`V_3V3_1`, INA4 = `I_3V3_2`/`V_3V3_2`. Mỗi giá trị là **3 byte thanh ghi CURRENT / VBUS nguyên bản** của INA228, dữ liệu nằm ở **bit 23..4**: giao diện **dịch phải 4 bit** để hiển thị; **dòng (`I_*`) có dấu** (bù 2, 24 bit), áp (`V_*`) không dấu. Kênh INA mất dữ liệu gửi `00 00 00`. App lưu và so ngưỡng bằng giá trị thô đủ 24 bit (cùng đơn vị với ngưỡng Supply trong cấu hình); tooltip ô Supply ghi cả giá trị thô.

| Byte | Dài | Tên trường | Nhãn giao diện |
|---|---|---|---|
| 198-200 | 3 | SUPPLY.I_DCM | Dòng DCM Supply |
| 201-203 | 3 | SUPPLY.V_DCM | Áp DCM Supply |
| 204-206 | 3 | SUPPLY.I_5V | Dòng 5V |
| 207-209 | 3 | SUPPLY.V_5V | Áp 5V |
| 210-212 | 3 | SUPPLY.I_3V3_1 | Dòng 3V3_1 |
| 213-215 | 3 | SUPPLY.V_3V3_1 | Áp 3V3_1 |
| 216-218 | 3 | SUPPLY.I_3V3_2 | Dòng 3V3_2 |
| 219-221 | 3 | SUPPLY.V_3V3_2 | Áp 3V3_2 |

### 2.3 RTC (byte 222-228)

| Byte | Dài | Tên trường | Nhãn giao diện |
|---|---|---|---|
| 222 | 1 | RTC.YEAR | Năm |
| 223 | 1 | RTC.MONTH | Tháng |
| 224 | 1 | RTC.DAY | Ngày |
| 225 | 1 | RTC.HOUR | Giờ |
| 226 | 1 | RTC.MINUTE | Phút |
| 227 | 1 | RTC.SECOND | Giây |
| 228 | 1 | RTC.MS | Mili giây |

### 2.4 Trip code (31 byte, byte 229-259)

Mọi trip đều **latch**: cụm vào TRIPPED, PWR_EN cắt, giữ tới khi PC gửi ClearTrip (chưa có tự phục hồi, chưa phân loại cắt/cảnh báo). Bit của phần cứng chưa có (cụm 2..4, AMC, XDP, INA4, Supply) luôn 0. Trang PSU không hiện 31 byte thô mà hiện theo **nhóm**: Cụm 1..4 (DCM MAX + MIN + FT của cụm, 13 bit mỗi cụm), INA1..4 (5 bit mỗi INA), Hệ thống (TRIP31, 7 bit), mỗi nhóm một chỉ thị kèm **số bit trip đang set** (đỏ khi > 0). Bấm vào nhóm thì mở bảng chi tiết: byte, bit, tên, trạng thái (TRIP/OK), chỉ liệt kê bit có ý nghĩa; bảng tự cập nhật theo bản tin. Bit set nhưng chưa gán ý nghĩa (ví dụ bit 7 dự phòng, byte chưa dùng) hiện ở chỉ thị "Khác" (chỉ hiện khi có).

| Byte | Ý nghĩa |
|---|---|
| TRIP1/3/5/7 (229/231/233/235) | DCM **MAX** cụm 1/2/3/4: bit 0..2 = I_OUT_ADC1..3 vượt MAX, bit 3..5 = TEMP_ADC1..3 vượt MAX, **bit 6 = FT**, bit 7 dự phòng |
| TRIP10/12/14/16 (238/240/242/244) | DCM **MIN** cụm 1..4: bit 0..5 như trên (dưới MIN), bit 6..7 = 0 |
| TRIP2/4/6/8, TRIP9, TRIP11/13/15/17, TRIP18 | AMC/XDP, Supply: chưa dùng (00) |
| TRIP19..22 (247..250) | INA1..4: bit0 TMPOL, bit1 SHNTOL, bit2 SHNTUL, bit3 BUSOL, bit4 BUSUL (không còn POL) |
| TRIP23..30 (251..258) | XDP1..4: chưa dùng (00) |
| TRIP31 (259) | bit0 cấu hình INA sai; bit1..4 không đọc được INA1..4 (đã gán, **firmware chưa phát sinh**); bit5 mất I²C; bit6 ALERT cắt nhưng không rõ nguyên nhân |

**Mã nguyên nhân** `id = (byte − 228) × 8 + bit` với byte đếm từ 0 (0..247; app dựng bảng id → chuỗi từ bảng trên, `proto::psumon::causeText`). Ví dụ: I_OUT_ADC1 vượt MAX cụm 1 = 0; FT cụm 1 = 6; I_OUT_ADC1 dưới MIN cụm 1 = 72; INA1 SHNTOL = 145; INA3 BUSOL = 163; ALERT không rõ = 246. Là bit có id nhỏ nhất đang set của cụm khi trip được phân loại (~100 ms sau lúc cắt), **không** phải bit xảy ra sớm nhất; một lần trip có thể set nhiều bit nên app hiển thị mọi bit đang set trong 31 byte.

### 2.5 Trạng thái firmware (byte 260-290, đếm từ 1)

| Byte | Dài | Tên trường | Ý nghĩa |
|---|---|---|---|
| 260 | 1 | `FW.PWR_EN_FT` | bit 0..3 = PWR_EN cụm 1..4; bit 4..7 = FT cụm 1..4 (mức **tức thời**, không latch; bản latch là bit 6 của TRIP1/3/5/7) |
| 261 / 265 / 269 / 273 | 1 | `FW.SAFE_STATE1..4` | 0 BOOT, 1 OFF, 2 ARMING, 3 ON, 4 TRIPPED |
| 262-263 / 266-267 / 270-271 / 274-275 | 2 | `FW.TRIP_COUNT1..4` | u16, **tổng** số lần trip từ lúc reset, tràn quay vòng. ClearTrip **không** xóa |
| 264 / 268 / 272 / 276 | 1 | `FW.CAUSE1..4` | mã nguyên nhân lần trip gần nhất của cụm (FF = chưa có); ClearTrip không xóa |
| 277 | 1 | `FW.SLOT` | slot đang chạy `A` (app) |
| 278 | 1 | `FW.LAST_CMD` | lệnh cuối: 01 điều khiển, 04 ghi cấu hình |
| 279 | 1 | `FW.LAST_RESULT` | 0 OK, 2 bật bị từ chối (cụm đang TRIPPED), 3 Flash lỗi, 4 hoãn |
| 280-281 | 2 | `FW.CMD_COUNT` | bộ đếm lệnh (u16) |
| 282-283 | 2 | `FW.RX_BADCRC` | u16; chỉ xem theo độ tăng |
| 284-285 | 2 | `FW.TX_SKIPPED` | u16, đã gộp tx_error + tx_stuck; chỉ xem theo độ tăng |
| 286-289 | 4 | `FW.UPTIME` | giây (u32); **giảm = PSU vừa reset** (mọi bộ đếm về 0, nguyên nhân = FF) |
| 290 | 1 | `FW.PROTO_REV` | phiên bản giao thức = 2 |

Đã **bỏ** so với bản cũ: PWR_EN riêng từng byte, các bộ đếm rx_frames, rx_badaddr, rx_uart_err, rx_overrun, tx_sent, tx_error, tx_stuck, 4 byte version u32.

Trang PSU hiện các giá trị này ở cột phải: "Trạng thái PSU" (an toàn, chân EN, FT, số trip theo cụm), "Trip gần nhất" (nguyên nhân từng cụm, đánh dấu MỚI nếu chưa xác nhận) và "Lệnh và liên lạc" (lệnh cuối, kết quả, số lệnh, rx_badcrc / tx_skipped kèm độ tăng, uptime, giao thức). Trạng thái **TRIPPED** ảnh hưởng tới điều khiển (mục 3): lệnh bật cụm đang TRIPPED bị PSU bỏ qua (không ACK, `FW.LAST_RESULT` = 2).

### 2.5a Khung rỗng (X) và quá hạn (?)

Như TRB: PSU không phản hồi thì Gateway thay bằng **khung rỗng** 310 byte `AB CD 81 81 ADDR`, dữ liệu và CRC toàn `00`, `E1 E2` (giả định cùng quy ước với TRB). **X chỉ khi nhận khung rỗng**: ô PSU hiện X ngay từ khung đầu, kể cả khi chưa có dữ liệu; có bản tin thật thì X mất. **? chỉ khi không nhận được khung nào** (kể cả khung rỗng) quá `system/staleMs`: PSU chuyển Mất kết nối, giữ số liệu cuối. **Không còn cơ chế "đủ N khung rỗng liên tiếp thì thành ?"** (cài đặt `system/emptyFramesToLost` đã bỏ, TRB cũng làm như PSU); còn nhận khung rỗng thì vẫn là X, không bao giờ thành ?. Ở chế độ Debug COM, hỏi hết thời gian chờ không đặt X (không có khung nào), chỉ tính vào thống kê lỗi; sau `staleMs` mà vẫn không có khung thì thành **?**.

### 2.5b Trạng thái từng cụm trên trang tổng quan

Mỗi cụm DCM (và ô Supply) có trạng thái riêng, dựa vào `safe_state` và PWR_EN của cụm (byte 260-261):

| Điều kiện của cụm | Hiện |
|---|---|
| `safe_state` là TRIPPED (kể cả khi chân EN đã về 0; **cụm OFF vẫn có thể trip**, lúc đó hiện Trip, không hiện OFF) | **Trip** (đỏ) |
| Chân EN tắt và không TRIPPED | **OFF** (xám nhạt, chữ "OFF"); không so ngưỡng, không tính vào cảnh báo của PSU |
| Chân EN bật, có giá trị của cụm vượt ngưỡng | **Quá ngưỡng** (cam) |
| Chân EN bật, trong ngưỡng | **Tốt** (xanh) |

- Ô **Supply** luôn so ngưỡng, không phụ thuộc EN.
- Ô tên PSU là **Trip** khi có một cụm TRIPPED hoặc có trip code khác 0, còn lại theo cảnh báo của các cụm đang bật và Supply.
- Trip theo cụm lấy từ `safe_state`; nguyên nhân chi tiết (bit trip, mã nguyên nhân) xem ở trang PSU.

### 2.6 Cách app xử lý

- **Trip:** có bất kỳ trong 31 trip byte khác 0, hoặc một cụm ở TRIPPED, thì PSU ở trạng thái Trip (ưu tiên hơn Quá ngưỡng).
- **Phát hiện trip mới** (`PsuMonitor::detectTrips`): so `trip_count` của từng cụm giữa hai bản tin (so **khác nhau**, không phải lớn hơn, vì u16 quay vòng). Khi đổi, ghi sự kiện `[TRIP]` (thời điểm PC nhận, vì PSU không gửi thời gian trip), cụm, nguyên nhân, mã và **cả 31 trip byte**, nên log có đủ trước khi người vận hành ClearTrip. Nếu tăng ≥ 2 giữa hai lần đọc thì ghi thêm "MẤT ≥ n−1 lần trip" (chỉ có nguyên nhân của lần cuối). Lần đầu thấy PSU không tính là trip mới (trip_count là lịch sử từ lúc reset); uptime giảm thì báo PSU reset và lấy lại mốc, không báo trip.
- **Xác nhận trip phía giao diện:** trip_count của cụm khác giá trị đã xác nhận thì trang PSU hiện cảnh báo (đánh dấu MỚI cạnh nguyên nhân, thanh đỏ, và dòng trong tooltip ô cụm ở tổng quan) cho tới khi bấm "Xác nhận trip"; việc này độc lập với ClearTrip gửi tới PSU.
- **Phiên bản giao thức:** PROTO_REV (byte 290) khác 2 thì từ chối giải mã bản tin đó (tính là khung lỗi, không đụng dữ liệu đang có) và ghi sự kiện `[ERR]` một lần cho mỗi giá trị lạ.
- **Sức khỏe liên lạc:** rx_badcrc, tx_skipped chỉ hiển thị theo độ tăng từ lúc thấy PSU hoặc từ lần reset gần nhất.
- **Quá ngưỡng:** giá trị nào có ngưỡng trong cấu hình (xem mục 4.4) được so với ngưỡng đã lưu phía app; vượt thì PSU ở trạng thái Quá ngưỡng. Các giá trị PEAK, VALLEY, RMS, nhiệt độ FET/XDP, RTC, trip và vùng firmware chỉ hiển thị, không so sánh. Giá trị `0` ở một cận ngưỡng nghĩa là **tắt cận đó** (không so phía đó).
- **Mất kết nối:** quá `system/staleMs` (mặc định 3000 ms) không có khung mới thì PSU bị đánh dấu mất kết nối (hiện `?`), số liệu cuối vẫn được giữ.
- **Địa chỉ ngoài dải:** khung có địa chỉ không thuộc `psu/firstAddrRaw` đến `psu/firstAddrRaw + psu/count - 1` bị bỏ và đếm là "địa chỉ sai".
- **CRC:** kiểm CRC mỗi khung, bật tắt bằng `psu/checkCrc` (mặc định bật). Khung sai CRC bị bỏ và đếm vào "Lỗi CRC".

## 3. Điều khiển `01 01` (13 byte)

`[AB CD][01 01][Addr][Mask][ClearTrip][Dự phòng 2 B][CRC 2 B][E1 E2]`

| Byte | Dài | Trường | Ý nghĩa |
|---|---|---|---|
| 1-2 | 2 | Header | `AB CD` |
| 3-4 | 2 | CMD | `01 01` |
| 5 | 1 | Addr | Địa chỉ PSU |
| 6 | 1 | Mask | Bit 0..3 = cụm 1..4; **1 = bật, 0 = tắt**. Mỗi cụm (3 DCM) có một chân EN riêng, bit k điều khiển EN cụm k+1 (firmware APSU hiện tại mới lấy bit0, chờ cập nhật theo cụm). App gửi mask theo 4 ô đã tích |
| 7 | 1 | ClearTrip | `0x01` = PSU xóa các trip code trong bản tin giám sát; `0x00` = không |
| 8-9 | 2 | Dự phòng | `00 00` |
| 10-11 | 2 | CRC | CRC16 từ byte 5 (địa chỉ) đến byte 9 |
| 12-13 | 2 | Đuôi | `E1 E2` |

- Mỗi lệnh **ghi đè trạng thái bật/tắt**, nên giao diện luôn hỏi xác nhận trước khi gửi. Mỗi cụm DCM (3 DCM) có một chân EN riêng; bit k của Mask điều khiển chân EN cụm k+1. Khi chọn PSU, 4 ô "Bật cụm" được điền sẵn theo `FW.EN1..4` bit0. ****
- **ClearTrip = `01`:** đang TRIPPED thì xóa trip code và các cờ, về OFF; **lệnh bật trong cùng khung bị bỏ qua** (phải gửi ở khung sau). App tự gửi Clear trip (tắt) rồi, sau 300 ms, gửi lệnh bật ở khung riêng khi PSU đang TRIPPED. Ở trạng thái khác thì xóa trip code và bật/tắt theo Mask trong một khung.
- Lệnh bật bị từ chối (đang TRIPPED hoặc đang nạp code) thì PSU bỏ qua im lặng.
- Không có ACK: app chỉ báo "đã gửi", không biết PSU đã thực hiện hay chưa; kết quả thấy qua bản tin giám sát kế tiếp.

## 4. Cấu hình

### 4.1 Hỏi cấu hình `03 03` (13 byte)

`[AB CD][03 03][Addr][Dự phòng 4 B][CRC 2 B][E1 E2]`: byte 5 là địa chỉ, byte 6-9 là `00 00 00 00`, CRC từ byte 5 (địa chỉ) đến byte 9.

### 4.2 Ghi `04 04` và trả lời `82 82` (915 byte)

`[AB CD][CMD][Addr][Mask 2 B][CỤM 1..4: 4 x 192 B][INA 72 B][Ngưỡng Supply 48 B][Dự phòng 16 B][CRC 2 B][E1 E2]`

| Byte | Đoạn | Nội dung |
|---|---|---|
| 1-2 | Header | `AB CD` |
| 3-4 | CMD | `04 04` (ghi) hoặc `82 82` (trả lời) |
| 5 | Địa chỉ | Địa chỉ PSU |
| 6-7 | Mask | Config Mask; khi ghi luôn gửi `FF FF` (ghi mọi nhóm); khi trả lời không dùng |
| 8-199 | Cụm 1 | 192 byte: ngưỡng ADC/AMC/XDP (60) + cấu hình XDP (38) + cấu hình ADS (94) |
| 200-391 | Cụm 2 | Cùng bố cục, cộng thêm 192 |
| 392-583 | Cụm 3 | Cộng thêm 384 |
| 584-775 | Cụm 4 | Cộng thêm 576 |
| 776-847 | INA | 4 INA x 9 thanh ghi x 2 byte = 72 byte |
| 848-895 | Ngưỡng Supply | 8 giá trị x (MAX, MIN) x 3 byte = 48 byte |
| 896-911 | Dự phòng | 16 byte |
| 912-913 | CRC | CRC16 từ byte 5 (địa chỉ) đến byte 911 |
| 914-915 | Đuôi | `E1 E2` |

Các thanh ghi XDP, ADS, INA hiển thị và nhập dạng **hex** trên giao diện; rê chuột vào trường để xem mô tả (cột Ghi chú).

#### Cụm 1, ngưỡng (byte 8-67)

Mỗi giá trị có hai trường `_MAX` rồi `_MIN`. Tên trường trùng phần sau `Cn.` của trường giám sát tương ứng.

| Byte | Dài | Tên | Ghi chú |
|---|---|---|---|
| 8-10 | 3 | I_OUT_ADC1_MAX | — |
| 11-13 | 3 | I_OUT_ADC1_MIN | — |
| 14-16 | 3 | TEMP_ADC1_MAX | — |
| 17-19 | 3 | TEMP_ADC1_MIN | — |
| 20-22 | 3 | I_OUT_ADC2_MAX | — |
| 23-25 | 3 | I_OUT_ADC2_MIN | — |
| 26-28 | 3 | TEMP_ADC2_MAX | — |
| 29-31 | 3 | TEMP_ADC2_MIN | — |
| 32-34 | 3 | I_OUT_ADC3_MAX | — |
| 35-37 | 3 | I_OUT_ADC3_MIN | — |
| 38-40 | 3 | TEMP_ADC3_MAX | — |
| 41-43 | 3 | TEMP_ADC3_MIN | — |
| 44-46 | 3 | I_IN_AMC_MAX | — |
| 47-49 | 3 | I_IN_AMC_MIN | — |
| 50-52 | 3 | V_IN_AMC_MAX | — |
| 53-55 | 3 | V_IN_AMC_MIN | — |
| 56-57 | 2 | V_IN_XDP_MAX | — |
| 58-59 | 2 | V_IN_XDP_MIN | — |
| 60-61 | 2 | V_OUT_XDP_MAX | — |
| 62-63 | 2 | V_OUT_XDP_MIN | — |
| 64-65 | 2 | I_OUT_XDP_MAX | — |
| 66-67 | 2 | I_OUT_XDP_MIN | — |

#### Cụm 1, cấu hình XDP (hot-swap, byte 68-105)

| Byte | Dài | Tên | Chức năng |
|---|---|---|---|
| 68 | 1 | OPERATION | [0x01] Bật/tắt đầu ra, quy định cơ chế tắt nguồn |
| 69 | 1 | MODE | [0xD1] Chọn mode DCM/ACM, chọn FET trong FDM (bỏ qua trong mode AADM) |
| 70 | 1 | PMBUS_CFG | [0xD0] Chọn địa chỉ slave PMBus mềm |
| 71-72 | 2 | REG_CFG | [0xD3] Khai báo giá trị R shunt, enable/disable bảo vệ OC dựa trên giá trị RMS |
| 73 | 1 | PIN_POLARITY | [0xDA] Cấu hình active High/Low của các chân FAULT, WARN, PWRGD |
| 74-75 | 2 | GPO_CFG | [0xDB] Cấu hình chức năng cho các chân GPO0-3 |
| 76-77 | 2 | I_SNS_CFG | [0xD5] Chọn ngưỡng OC, SOC, dòng khởi động (bỏ qua trong mode AADM) |
| 78-79 | 2 | V_SNS_CFG | [0xD4] Chọn ngưỡng lỗi OVIN, chọn dải đo cho VIN, VOUT (căn cứ để chọn bộ số quy đổi m, b, r) |
| 80-81 | 2 | TURN_OFF_CTRL | [0xE6] Cấu hình cơ chế ngắt và xả cổng GATE của FET khi tắt nguồn hoặc FAULT |
| 82-83 | 2 | VOUT_UV_FAULT_LIMIT | [0x44] Ngưỡng UV cho VOUT báo FAULT |
| 84-85 | 2 | VIN_OV_FAULT_LIMIT | [0x55] Ngưỡng OV cho VIN báo FAULT |
| 86-87 | 2 | VIN_UV_FAULT_LIMIT | [0x59] Ngưỡng UV cho VIN báo FAULT |
| 88-89 | 2 | OT_FAULT_LIMIT | [0x4F] Ngưỡng OT báo FAULT quá nhiệt |
| 90-91 | 2 | ENABLE_FAULTS | [0xDE] Enable/disable cơ chế xử lý FAULT, ngắt FET khi có lỗi tương ứng |
| 92-93 | 2 | MASK_FAULTS | [0xDF] Enable/disable cơ chế báo lỗi qua chân GPO hoặc SMBALERT khi có lỗi tương ứng |
| 94-95 | 2 | RETRY | [0xE7] Cấu hình số lần thử bật lại FET sau khi xảy ra lỗi cùng các tùy chọn thử lại |
| 96 | 1 | PWRGD_DG_TMR | [0xE4] Cấu hình thời gian trễ lọc nhiễu cho tín hiệu PWRGD |
| 97-98 | 2 | TELEMETRY_EN | [0xE8] Enable/disable các kênh đo lường (các lệnh READ) |
| 99-100 | 2 | TELEMETRY_AVG | [0xE9] Cấu hình số lượng lấy mẫu trung bình cho V, I, P |
| 101-102 | 2 | V_TMR | [0xD9] Đặt thời gian trễ xử lý cho lỗi UV, OV, OUV, OVIN |
| 103-104 | 2 | SOA_TMR | [0xE5] Cấu hình thời gian lọc nhiễu OC, điều chỉnh dòng SOA, lấy mẫu dòng RMS |
| 105 | 1 | WATCHDOG_TMR | [0xD8] Cấu hình thời gian cho phép nạp tụ đầu ra và mở FET |

#### Cụm 1, cấu hình ADS (byte 106-199)

Phần chung (14 byte) rồi 8 kênh CH0..CH7, mỗi kênh 5 thanh ghi x 2 byte = 10 byte; kênh CHk có vị trí bằng CH0 cộng thêm 10 x k.

| Byte | Dài | Tên | Chức năng |
|---|---|---|---|
| 106-107 | 2 | MODE | Bật/tắt CRC, chọn data len, SPI timeout, chọn nguồn ngắt, cực tính pinout khi data sẵn sàng/chưa sẵn sàng |
| 108-109 | 2 | CLOCK | Bật/tắt các kênh ADC, chọn nguồn dao động, nguồn REF ngoại, chọn chế độ công suất, OSR (tác động đến tốc độ lấy mẫu) |
| 110-111 | 2 | GAIN1 | Chọn độ lợi PGA gain cho kênh 0, 1, 2, 3 |
| 112-113 | 2 | GAIN2 | Chọn độ lợi PGA gain cho kênh 4, 5, 6, 7 |
| 114-115 | 2 | CFG | Bật/tắt và cấu hình cho Global-Chop (bù offset nội), Current Detect |
| 116-117 | 2 | THRSHLD_MSB | 16 bit trọng số cao của ngưỡng so sánh 24 bit trong chế độ Current Detect |
| 118-119 | 2 | THRSHLD_LSB | 8 bit trọng số thấp của ngưỡng so sánh 24 bit trong chế độ Current Detect và cấu hình cho bộ lọc DC Block |

Kênh CH0 (CH1..CH7 cùng bố cục, tên `CHk_...`):

| Byte | Dài | Tên | Chức năng |
|---|---|---|---|
| 120-121 | 2 | CH0_CFG | Cấu hình độ trễ pha của nguồn clock cấp, cấu hình tắt bộ lọc DC Block, chọn nguồn tín hiệu đầu vào MUX |
| 122-123 | 2 | CH0_OCAL_MSB | 16 bit trọng số cao của giá trị hiệu chuẩn Offset |
| 124-125 | 2 | CH0_OCAL_LSB | 8 bit trọng số thấp của giá trị hiệu chuẩn Offset |
| 126-127 | 2 | CH0_GCAL_MSB | 16 bit trọng số cao của giá trị hiệu chuẩn Gain |
| 128-129 | 2 | CH0_GCAL_LSB | 8 bit trọng số thấp của giá trị hiệu chuẩn Gain |

#### INA (byte 776-847)

4 INA, mỗi INA 9 thanh ghi x 2 byte = 18 byte. Bảng dưới là INA1; INA2 cộng thêm 18, INA3 cộng thêm 36, INA4 cộng thêm 54 (tên `INA2_...`, `INA3_...`, `INA4_...`).

| Byte | Dài | Tên | Ghi chú |
|---|---|---|---|
| 776-777 | 2 | INA1_CONFIG | — |
| 778-779 | 2 | INA1_ADC_CONFIG | — |
| 780-781 | 2 | INA1_SHUNT_CAL | — |
| 782-783 | 2 | INA1_SHUNT_TEMPCO | — |
| 784-785 | 2 | INA1_SOVL | — |
| 786-787 | 2 | INA1_SUVL | — |
| 788-789 | 2 | INA1_BOVL | — |
| 790-791 | 2 | INA1_BUVL | — |
| 792-793 | 2 | INA1_TEMP_LIMIT | — |

#### Ngưỡng Supply (byte 848-895)

| Byte | Dài | Tên | Ghi chú |
|---|---|---|---|
| 848-850 | 3 | I_DCM_MAX | — |
| 851-853 | 3 | I_DCM_MIN | — |
| 854-856 | 3 | V_DCM_MAX | — |
| 857-859 | 3 | V_DCM_MIN | — |
| 860-862 | 3 | I_5V_MAX | — |
| 863-865 | 3 | I_5V_MIN | — |
| 866-868 | 3 | V_5V_MAX | — |
| 869-871 | 3 | V_5V_MIN | — |
| 872-874 | 3 | I_3V3_1_MAX | — |
| 875-877 | 3 | I_3V3_1_MIN | — |
| 878-880 | 3 | V_3V3_1_MAX | — |
| 881-883 | 3 | V_3V3_1_MIN | — |
| 884-886 | 3 | I_3V3_2_MAX | — |
| 887-889 | 3 | I_3V3_2_MIN | — |
| 890-892 | 3 | V_3V3_2_MAX | — |
| 893-895 | 3 | V_3V3_2_MIN | — |

### 4.3 Quy trình đọc và ghi (phía app)

1. **Đọc:** gửi `03 03`, chờ `82 82` (thời gian chờ `config/replyWaitMs`, mặc định **2000 ms**). Hết thời gian thì hỏi lại **1 lần nữa** (tổng 2 lần). Trả lời sai địa chỉ thì báo lỗi.
2. **Ghi:** (nếu chỉ sửa một số ô thì app đọc cấu hình hiện tại trước, áp thay đổi lên bản đọc được) gửi `04 04` với Mask `FF FF`, **PSU không phản hồi lệnh ghi**, nên app chờ `config/flashWaitMs` (mặc định **3000 ms**) cho PSU ghi xong flash rồi mới **chủ động gửi `03 03` hỏi lại** để kiểm tra (cũng chờ 2 s, tối đa 2 lần).
3. **Kiểm tra:** so từng trường của bản đọc lại với bản vừa ghi; khác thì báo "đọc lại KHÔNG khớp" kèm tối đa 5 tên trường đầu.
4. Làm lần lượt từng PSU. Mật khẩu kỹ sư chỉ được hỏi khi ghi.
6. Nút "Mặc định" điền giá trị hãng gợi ý: `OPERATION` = `0x80`, `ENABLE_FAULTS` = `0x3EFF`, `MASK_FAULTS` = `0x3EFF`, `RETRY` = `0x3FBF`, các trường khác = 0. Nếu có `psu_default_config.json` cạnh file chạy thì giá trị trong file thay cho mặc định cài sẵn.

### 4.4 Ngưỡng cảnh báo phía app

Sau mỗi lần đọc thành công, app lấy các cặp ngưỡng sau từ cấu hình PSU làm ngưỡng cảnh báo (lưu vào `psu_thresholds.json`, khóa theo địa chỉ PSU):

- Mỗi cụm (4 cụm): `I_OUT_ADC1..3`, `TEMP_ADC1..3`, `I_IN_AMC`, `V_IN_AMC`, `V_IN_XDP`, `V_OUT_XDP`, `I_OUT_XDP` (11 giá trị, so với trường giám sát cùng tên `Cn.<tên>`).
- Supply: `I_DCM`, `V_DCM`, `I_5V`, `V_5V`, `I_3V3_1`, `V_3V3_1`, `I_3V3_2`, `V_3V3_2`.

Ngưỡng Supply là 3 byte, so với **giá trị thô cùng đơn vị bản tin giám sát** (chưa dịch phải 4 bit); ngưỡng dòng (`I_*`) **có dấu 24 bit**; giá trị `0` = tắt cận đó (cả MAX lẫn MIN). Firmware PSU cũng tự so các ngưỡng này (chỉ khi SAFE_ON, cần 2 mẫu liên tiếp, ~60 ms/mẫu) và latch trip code.

Ghi chú theo firmware cho nhóm INA: `SHUNT_CAL` = 0 nghĩa là dùng giá trị mặc định của INA đó; bit RST/RSTACC của `CONFIG` bị firmware xóa; ngưỡng dưới `SUVL`, `BUVL` chỉ được nạp vào INA khi PSU ở SAFE_ON (chưa kiểm chứng trên board).

## 5. Nạp code STM32 (`90`-`98`)

**Kiến trúc:** firmware đang chạy (app) **không nhận firmware**; chỉ bootloader ở chế độ **recovery (`R`)** mới nạp. Không còn slot B và không còn ROLLBACK: muốn về bản cũ thì nạp lại file `.bin` cũ. Mã lệnh là một byte **lặp hai lần** ở phần CMD (ví dụ BEGIN là `90 90`). CRC phủ từ byte địa chỉ (sau CMD). Khi đi qua Gateway mọi khung có thêm DEV `02` + LEN sau `AB CD` (xem README).

| Lệnh | CMD | Chiều | Dài | Ý nghĩa |
|---|---|---|---|---|
| BEGIN | `90 90` | PC → PSU | 17 | Size (1..0x9FC00 = 639 KB), CRC32; ACK ngay; chỉ sau ERASE, nếu không `NotErased` |
| DATA | `91 91` | PC → PSU | 269 | 256 byte mỗi gói, gói cuối đệm `FF`, khung luôn 269 byte |
| END | `92 92` | PC → PSU | 9 | PSU kiểm CRC32 toàn ảnh |
| COMMIT | `93 93` | PC → PSU | 9 | ACK rồi reset, bootloader chạy app mới |
| ACK | `94 94` | PSU → PC | 17 | Trả lời mọi lệnh trên |
| INFO | `95 95` | PC → PSU | 9 | Hỏi slot, trạng thái trial (Info = 0) |
| SET_VERSION | `9A 9A` | PC → PSU | 41 | Chuỗi version ASCII 32 byte; ACK (AckCmd `9A`) |
| GET_VERSION | `99 99` | PC → PSU | 9 | Hỏi chuỗi version; trả lời `A9 A9` |
| Trả lời version | `A9 A9` | PSU → PC | 41 | Chuỗi version |
| ERASE | `96 96` | PC → PSU | 9 | Xóa vùng app (5 sector); **một ACK duy nhất khi xóa xong** (`Info = 1`) |
| ENTER_REC | `98 98` | PC → PSU | 9 | App ACK rồi reset khoảng 50 ms sau để vào recovery |

### 5.1 BEGIN `90 90` (17 byte)

`[AB CD][90 90][Addr][Size 4 B][CRC32 4 B][CRC 2 B][E1 E2]`

Ví dụ (Addr = 1, Size 0x1000, CRC32 DEADBEEF): `AB CD 90 90 01 00 00 10 00 DE AD BE EF 2D 82 E1 E2`. Firmware mới không còn nhận BEGIN 21 byte cũ: phải nạp lại cả bootloader và app.

| Byte | Dài | Trường | Ý nghĩa |
|---|---|---|---|
| 5 | 1 | Addr | Địa chỉ PSU |
| 6-9 | 4 | Size | Kích thước ảnh (byte), tối đa 639 KB (`BadSize` nếu vượt) |
| 10-13 | 4 | CRC32 | CRC32 (IEEE 802.3) của toàn ảnh |

### 5.2 DATA `91 91` (269 byte)

`[AB CD][91 91][Addr][Seq 2 B][Len 2 B][Data 256 B][CRC 2 B][E1 E2]`

- Byte 6-7: số thứ tự gói (từ 0); byte 8-9: số byte hợp lệ trong gói; byte 10-265: dữ liệu. Gói cuối đệm `0xFF`.

### 5.3 END `92 92`, COMMIT `93 93`, INFO `95 95`, ERASE `96 96`, ENTER_REC `98 98` (9 byte)

`[AB CD][CMD CMD][Addr][CRC 2 B][E1 E2]`

### 5.4 ACK `94 94` (17 byte)

`[AB CD][94 94][Addr][AckCmd][Status][Info 4 B][Slot][Trial][CRC 2 B][E1 E2]`

| Byte | Dài | Trường | Ý nghĩa |
|---|---|---|---|
| 5 | 1 | Addr | Địa chỉ PSU |
| 6 | 1 | AckCmd | Mã 1 byte của lệnh được trả lời (`90`..`93`, `95`, `96`, `98`, `9A`) |
| 7 | 1 | Status | Mã trạng thái (bảng dưới) |
| 8-11 | 4 | Info | Tùy lệnh: ERASE `1` = đã xóa xong; DATA lỗi sai thứ tự = seq cuối đã nhận; END lỗi CRC = CRC thiết bị tính được; INFO = `0` (version là chuỗi, lấy bằng GET_VERSION); lỗi xóa/ghi = mã HAL / địa chỉ |
| 12 | 1 | Slot | `A` = app đang chạy; `R` = bootloader recovery. Chỉ có nghĩa với INFO |
| 13 | 1 | Trial | Chỉ có ở trả lời INFO **của app**: bit7 đã confirm, bit6..0 boot_count |

| Status | Tên | Ý nghĩa |
|---|---|---|
| 0 | OK | Thành công |
| 1 | Refused | Từ chối (còn cụm DCM chưa OFF) |
| 2 | BadSize | Kích thước ảnh quá lớn (> 639 KB) |
| 3 | BadSeq | Sai thứ tự gói |
| 4 | CrcFail | CRC32 không khớp |
| 5 | Busy | Thiết bị đang bận; với SET_VERSION: sai thời điểm (chưa ERASE hoặc đã END) |
| 6 | NoCommitPending | Chưa có END thành công để commit |
| 7 | EraseFail | Xóa sector thất bại |
| 8 | WrongSlot | Reset_Handler của ảnh nằm ngoài vùng app (ảnh link sai địa chỉ) |
| 9 | ProgFail | Lỗi ghi flash (info = mã HAL / địa chỉ) |
| 10 | (dự phòng) | |
| 11 | NotErased | BEGIN khi chưa ERASE |
| 12 | NotRecovery | App đang chạy nhận lệnh nạp (chưa vào recovery) |

### 5.5 Quy trình nạp (lần lượt từng PSU)

Stop-and-wait: app chờ ACK rồi mới gửi khung kế.

1. **INFO** (chờ 200 ms): biết PSU đang ở `A` (app) hay `R` (recovery). Khi nạp, INFO đầu tiên được **hỏi lặp lại** (tới khoảng 30 s) để bắt được cửa sổ 300 ms đầu sau khi cấp nguồn lại: nếu app treo, cấp nguồn lại PSU và bootloader ở lại recovery khi nhận INFO trong 300 ms đầu. Kiểm tra file `.bin` (không rỗng, ≤ 639 KB) **trước** khi chuyển recovery hoặc xóa, để không xóa app khi ảnh không hợp lệ.
2. **ENTER_REC** (chỉ khi slot `A`; chờ ACK 200 ms): PSU ACK rồi reset ~50 ms sau; `Refused` nghĩa là còn cụm DCM chưa OFF. Sau đó app chờ 300 ms rồi hỏi **INFO lặp lại (mỗi 100-200 ms, tối đa ~50 lần)** tới khi slot = `R`. Thiết bị đã ở recovery sẵn (board mới / app hỏng) thì **bỏ qua bước này**. Mất ACK ENTER_REC (thiết bị reset ngay) không coi là lỗi: app chuyển sang hỏi INFO.
3. **ERASE** (chờ tối đa 40 s; yêu cầu phía PC ≥ 30 s, chưa đo): PSU trả **một ACK duy nhất khi xóa xong** (`Info = 1`). `EraseFail` hoặc trạng thái khác `OK` thì dừng.
4. **BEGIN** (chờ 200 ms): size, CRC32 (17 byte); PSU ACK ngay. Gửi BEGIN mà chưa ERASE thì PSU trả `NotErased`.
5. **SET_VERSION** (ngay sau ACK của BEGIN; chờ ACK 200 ms, thử tối đa 3 lần): đặt chuỗi version ASCII = tên file `.bin` bỏ đuôi. PSU giữ chuỗi trong RAM rồi ghi vào header ảnh khi nhận END. Không có ACK hoặc status khác `0` thì **dừng** và báo lỗi (firmware cũ không biết lệnh này).
6. **DATA** từng gói 256 byte, khung luôn 269 byte, gói cuối đệm `FF` (chờ ACK 200 ms; hết giờ thì gửi lại, tối đa 5 lần). `BadSeq` thì nhảy theo seq PSU báo (`Info + 1`), tối đa 5 lần. `ProgFail` thì dừng.
7. **END** (chờ 3 s): PSU kiểm CRC32; sai thì báo kèm CRC thiết bị tính được.
8. **COMMIT** (chờ 200 ms): bắt buộc, gửi ngay khi CRC32 đúng (không còn tùy chọn hỏi người dùng). PSU ACK rồi reset, bootloader chạy app mới. Mất ACK COMMIT (PSU thường reset trước khi trả lời) không coi là lỗi.
9. **Xác nhận:** chờ ~1 s, hỏi **INFO** lặp lại tới khi slot `A`, rồi **GET_VERSION** (chờ 200 ms, thử tối đa 3 lần): chuỗi đọc về phải **bằng** chuỗi đã gửi, khác thì báo "version đọc lại không khớp".
10. Hủy giữa chừng: PSU đã ở recovery với vùng app chưa hoàn chỉnh, cần nạp lại để khởi động app.

**Chuỗi version từ tên file:** bỏ thư mục và đuôi (`PSU_v1.2.3_abc1234.bin` → `PSU_v1.2.3_abc1234`); chỉ ký tự `0x20..0x7E`, ký tự khác thay bằng `_` kèm cảnh báo; dài tối đa **32** ký tự, dài hơn thì từ chối và yêu cầu đổi tên (không tự cắt). Gợi ý quy ước: `PSU_v<major>.<minor>.<patch>_<7 ký tự git>.bin`. Nút "Đọc slot và version" hỏi INFO rồi GET_VERSION; chuỗi rỗng hiện "(chưa đặt)".

**GET_VERSION `99 99`** (9 byte, `AB CD 99 99 Addr CRC16 E1 E2`; mẫu Addr = 1: `AB CD 99 99 01 F1 D1 E1 E2`) trả lời **`A9 A9`** 41 byte cùng bố cục SET_VERSION (byte 6-37 là chuỗi; rỗng nghĩa là chưa đặt, đang nạp dở, không có ảnh hợp lệ hoặc ảnh nạp bằng SWD). Lưu ý `99 99` cũng là CMD trả lời trạng thái FPGA của TRB (chiều TRB → PC, 40 byte); hai chiều khác nhau nên không xung đột vì app chỉ đăng ký `A9 A9` cho PSU.

Cần mật khẩu kỹ sư để nạp; mọi cụm DCM phải OFF mới vào được recovery.

## 6. Khác biệt đã biết với firmware

- CRC tính từ byte địa chỉ (ngay sau CMD), giống TRB. Firmware có macro `PSU_CRC_INCLUDE_CMD`: đặt `0` để khớp (CRC không gồm CMD); app dùng `crcStart = 4` cho mọi khung PSU và STM32.
- RTC và 4 cụm DCM: firmware chưa có nguồn dữ liệu nên gửi `00`; giao diện vẫn hiện (toàn 0).
- Chưa có: công thức quy đổi giá trị thô; ACK cho lệnh điều khiển.
- Cổng nào là đường Gateway/dự phòng của PSU chưa chốt (firmware hiện nhận mọi lệnh ở cả 3 cổng).
