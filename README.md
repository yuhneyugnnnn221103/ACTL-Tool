# ACTL Tool

Phần mềm PC (Qt 6, C++17, QWidget) giám sát, điều khiển, cấu hình và nạp code cho hệ thống gồm 20 mother board × 8 TRB và 5 PSU, kết nối qua một Gateway.

## Tình trạng

| Chức năng | Tình trạng |
|---|---|
| Giám sát TRB (bản tin 310 byte), lưới tổng quan 20 × 8 | Xong |
| Chi tiết TRB, lệnh điều khiển và beam | Xong, chưa chờ ACK |
| Cảnh báo quá ngưỡng theo từng TRB, log nhị phân nén và tab Xem log | Xong |
| Cấu hình TRB (đơn lẻ, hàng loạt), khóa mật khẩu | Xong |
| Nạp code FPGA trên TRB (broadcast, gửi riêng) | Xong |
| Nạp code ACTL (cùng bản tin như FPGA, DEV `06`, địa chỉ 00) | Xong |
| Nạp code STM32 trên PSU (vào recovery, xóa, nạp, CRC32) | Xong |
| Giám sát, điều khiển, cấu hình PSU (4 cụm DCM) | Xong, hiển thị số thô, chưa chờ ACK |
| Module mô phỏng TRB/PSU phía dưới Gateway | Chưa làm |

Code đã biên dịch và chạy test trên Linux với Qt 6.4, dùng thiết bị giả lập trong test. Chưa thử trên Windows và chưa thử với Gateway, TRB, PSU thật.

## Kiến trúc hệ thống (RDPU / ACTL / PC)

ACTL kết nối với hai thành phần qua **hai đường Ethernet và một đường RS422**:

| Thành phần | Vai trò | Phần mềm |
|---|---|---|
| **RDPU** | **Luồng chính**, đại diện mode **Normal** | RDPU Sim (nhánh `claude/rdpu-simulator`): Ethernet giám sát và điều khiển, RS422 gửi beam 42 byte |
| **PC** | **Luồng debug**, đại diện mode **Debug** | ACTL Tool (nhánh này) |

**Mode ACTL.** PC (debug) gửi bản tin mode cho ACTL; ACTL dựa vào đó để quyết định nhận lệnh điều khiển từ RDPU (Normal) hay từ PC (Debug). Bản tin 13 byte (định nghĩa ở `proto/mode_proto.h`, service `services/mode_control.*`), gửi qua đường Ethernet, không có ACK:

```
AB CD | 06 | 00 0D | 01 01 | Mode | 00 | CRC16 | E1 E2
        TYPE  LEN    CMD    0=Normal  dự phòng
                            1=Debug
```

TYPE `0x06` đứng ở vị trí byte thiết bị (khung này **không** có DEV + LEN như các lệnh điều khiển khác), LEN = 13 = tổng độ dài cả khung (big-endian). CRC16-CCITT-FALSE, byte cao trước, phủ **Mode và dự phòng** (từ byte ngay sau CMD), không phủ `AB CD`, TYPE, LEN, CMD, cùng quy ước "phần đầu không vào CRC" với các khung khác. Trên giao diện: thanh trên cùng có ô chọn **Mode ACTL** (Normal / Debug), nút **Gửi mode** (có hộp xác nhận) và dòng trạng thái "đã gửi ... lúc ... (không có ACK)". ACTL không phản hồi nên mode hiển thị chỉ là mode đã gửi lần gần nhất, không phải xác nhận từ ACTL. Nút bị tắt khi đang ở Debug COM (nối thẳng thiết bị, không có ACTL).

## Kết nối

```
PC ── TCP/Ethernet (Gateway là server, PC là client) ── Gateway ── MB 1..20 ── TRB 1..8
                                                            └────── PSU
```

| Đường | Dùng cho |
|---|---|
| TCP, link `monitor` | **Mọi bản tin**: giám sát, điều khiển (các bản tin độc lập), cấu hình, nạp code, Calib. App nối tới Gateway (tự nối lại khi mất kết nối). Gateway tự hỏi từng thiết bị rồi chuyển bản tin lên PC. Các chức năng hỏi-đáp (cấu hình, nạp code) dùng chung hàng đợi gửi, mỗi lúc một thao tác; không còn đường RS485. Mọi bản tin PC gửi xuống Gateway có thêm phần đầu DEV + LEN sau `AB CD` (xem mục "Phần đầu DEV + LEN" bên dưới) |

Địa chỉ TRB là cặp (MB 0–19, TRB 0–7) trên đường truyền, hiển thị là MB1–MB20, TRB1–TRB8; `FF FF` là broadcast.

## Biên dịch

Cần Qt 6 (Core, Network, SerialPort, Widgets, Test), CMake ≥ 3.16 và trình biên dịch C++17.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

Test nằm trong `tests/` (cần Qt Test): `trb_test` (bản tin, tách khung, giám sát, cảnh báo, điều khiển, cấu hình với TRB giả lập, ngưỡng, log nén) và `psu_test` (phần PSU). Dùng chung transport giả ở `tests/test_support.h`.

File chạy là `build/actl_tool`.

## Sử dụng

- **Tổng quan**: mỗi ô là một TRB, tô màu theo trạng thái (tốt, quá ngưỡng, trip, mất kết nối, chưa có dữ liệu). Bấm vào ô để mở trang chi tiết.
  Bên dưới lưới TRB là lưới PSU 5 × 4: mỗi hàng một PSU, mỗi cột một cụm DCM. Ô cụm tô theo giá trị của chính cụm đó (quá ngưỡng, mất kết nối...); ô tên PSU tô theo trạng thái cả PSU, kể cả Trip. Trip theo cụm lấy từ safe_state của cụm. Bấm vào ô để mở trang PSU. PSU bất thường cũng hiện trong danh sách bên phải.
- **Chi tiết TRB**: trip code 1-4 báo vượt max I_SEN1-8 của TRM1-4, 5-6 vượt max dòng PA (5: TRM1-2, 6: TRM3-4), 7 System 1 (nhiệt độ TRM, V/I TRB), 9 System 2 (Pulse/Period của TXEN và BSYNC, max/min), 10-15 tương tự 1-6 nhưng dưới min, 8, 16 dự phòng; rê chuột vào ô bit để xem ý nghĩa. Còn lại: toàn bộ số liệu giám sát, giá trị quá ngưỡng được tô màu, rê chuột để xem min/max. Bên phải là lệnh điều khiển và beam.
- **Cấu hình TRB**: đọc, sửa, ghi và đọc lại để kiểm tra (chỉ bước ghi hỏi mật khẩu). "Đọc" chỉ cập nhật cột "Trên thiết bị" và giữ nguyên cột "Giá trị mới"; ô ở cột "Trên thiết bị" khác ô tương ứng trong "Giá trị mới" được tô vàng. Nút "Lấy từ thiết bị" chép cột "Trên thiết bị" sang "Giá trị mới" làm điểm xuất phát khi sửa. Đánh dấu nhiều TRB rồi "Ghi toàn bộ" để ghi nguyên cột "Giá trị mới" (từ thiết bị, file hoặc mặc định), ghi đè cấu hình của từng TRB. Sau khi ghi, tool gửi bản tin đọc để kiểm tra; hết thời gian chờ thì hỏi lại tối đa 2 lần nữa.
- **PSU**: chọn PSU ở hàng nút trên cùng; số liệu thô của 4 cụm DCM, nguồn phụ, RTC và trip code theo nhóm (Cụm 1..4, INA1..4, Hệ thống: mỗi nhóm một chỉ thị kèm số bit trip đang set, bấm để xem bảng chi tiết có tên từng bit; 31 trip byte của bản tin giám sát PROTO_REV 2: app từ chối giải mã nếu byte phiên bản giao thức khác 2). Bên phải là trạng thái từng cụm (an toàn, chân EN, FT, số trip), trip gần nhất (mã nguyên nhân giữ lại sau Clear trip), xác nhận trip mới, lệnh cuối và bộ đếm liên lạc; trip mới được phát hiện bằng trip_count và ghi cả 31 trip byte vào log. Cũng ở cột phải là lệnh điều khiển: mỗi lệnh ghi đè bật/tắt cả 4 cụm (ô chọn = bật) nên luôn có hộp xác nhận. Clear trip làm PSU xóa 31 trip byte (không xóa trip_count và mã nguyên nhân). Giá trị không có ngưỡng trong cấu hình (PEAK, VALLEY, RMS, nhiệt độ FET/XDP, trip) chỉ hiển thị, không so sánh.
- **Cấu hình PSU**: giống cấu hình TRB (đọc, sửa, ghi, đọc lại; hàng loạt bằng "Ghi toàn bộ"; hết thời gian chờ khi đọc lại thì hỏi lại tối đa 2 lần nữa). Thanh ghi hiển thị dạng hex, rê chuột để xem mô tả. Nút "Mặc định" điền giá trị hãng gợi ý (OPERATION, ENABLE_FAULTS, MASK_FAULTS, RETRY), hoặc lấy từ `psu_default_config.json` nếu có file này cạnh file chạy.
- **Chi tiết TRB** có thêm: INIT DATA (7 ô: eMMC Init = bit 0, DDR3 Calib = 1, eMMC Config = 2, Array Calib = 3, Amp Calib = 4, LUT = 5, Geometry = 6; xám = 0, xanh = 1), "Bản tin lỗi" (tổng của 12 bộ đếm 2 byte, nằm cùng hàng với ô chọn MB/TRB, căn phải theo mép thẻ PA, bấm để mở bảng số bản tin từng loại: Beam, Calib PG, Config ADAR, ghi LUT, Control, tra LUT, dịch pha/biên, ghi / kiểm tra calib toàn mảng, ghi config, hỏi cấu hình, hỏi giám sát; tên đặt trong `proto::trbmon::errName`) và 4 thẻ số thô Period/Pulse của TXEN và BEAMSYNC.
- **Cỡ cửa sổ**: cửa sổ nhỏ nhất 1100 x 560; mỗi trang nằm trong vùng cuộn nên màn hình nhỏ hơn kích thước thiết kế thì cuộn, không tràn ra ngoài màn hình. Thanh trên cùng một hàng: thẻ đường kết nối, ô kết nối của trang, bên phải là các thẻ đếm tốt / quá ngưỡng / trip / mất kết nối.
- **Kết nối**: một đường Ethernet duy nhất tới Gateway. Thẻ ở đầu thanh trên cùng cho biết trạng thái kết nối; bấm vào thì mở cửa sổ popup có thẻ trạng thái, ô IP/cổng Gateway và nút Kết nối / Ngắt, cùng thống kê lỗi CRC / sai đuôi / byte bỏ qua. Trang Giả lập có cổng COM riêng trong trang (phía thiết bị của Gateway).
- **Debug COM**: chế độ thử riêng giữa phần mềm và phần cứng khi Gateway chưa sẵn sàng. Tích "Bật chế độ Debug COM" thì phần mềm ngắt Ethernet và dùng cổng COM (RS422 qua bộ chuyển đổi, baud mặc định 115200, đổi được) nối thẳng xuống **một** thiết bị TRB hoặc PSU tại một thời điểm (địa chỉ đổi được). Không chạy song song với Ethernet; bỏ tích thì quay lại Gateway. Khung giống khung hiện tại. Vì không có Gateway tự hỏi thiết bị, trang này chủ động hỏi giám sát: TRB `AB CD 23 23 | MB | TRB | dự phòng 2 byte | CRC | E1 E2` (12 byte), PSU `AB CD 02 02 | địa chỉ | dự phòng 4 byte | CRC | E1 E2` (13 byte), CRC từ byte địa chỉ; có nút "Hỏi một lần" và "Hỏi liên tục" (chu kỳ mặc định 100 ms). Hỏi mà hết thời gian chờ (200 ms) thì tính như khung rỗng nên cơ chế X, ? và mất kết nối giống khi có Gateway; trả lời có dữ liệu đi qua đường giám sát bình thường nên các trang Tổng quan, Chi tiết TRB, PSU, log hoạt động như thường. Mọi bản tin (điều khiển, cấu hình, nạp code, Calib) gửi khung gốc, không có DEV + LEN. Có ô gửi hex tự do. Tạm ngừng hỏi khi đang cấu hình hoặc nạp code. Chưa hỗ trợ TRSU. Định dạng lệnh hỏi: `proto/direct_query_proto.h`.
- **Giả lập beam RDPU**: trang riêng điều khiển beam, gửi qua đường Ethernet giám sát/điều khiển chung với TRB và PSU (không có đường Ethernet riêng; kết nối bằng thẻ kết nối ở đầu thanh trên cùng). Nhập Esp, Beta (số thập phân có dấu, 1 chữ số sau dấu phẩy, bản tin gửi giá trị x 10 dạng 16 bit bù 2), Freq (MHz, số nguyên), và Mode (số nguyên 0..255, byte 9), riêng cho từng mode `01`, `10`, `11` ở ba cột. Mỗi lần gửi là một bản tin 42 byte ghép từ 3 khung 14 byte `AB CD | ESP | BETA | FREQ | MODE | CRC16 (từ header AB CD tới MODE) | EF FF`, mỗi khung có dữ liệu riêng và byte 10 của MODE lần lượt `01`, `10`, `11` (mỗi khung có CRC và đuôi riêng), **little endian** (byte thấp trước) cho Esp, Beta, Freq và CRC (riêng khung này, các khung khác vẫn byte cao trước), không chờ trả lời; ô hex phía dưới cho xem trước đúng bản tin sẽ gửi.
- **Beam nhận từ ACTL (tab "Giả lập beam RDPU")**: ở chế độ Normal RDPU gửi beam qua RS422 cho ACTL, ACTL forward thêm qua Ethernet lên PC. Phần mềm nhận khung `AB CD 05 LEN(2B, = 47)` + 42 byte beam (giả định giống chiều PC → Gateway, xem `proto/beam_eth_proto.h`), kiểm CRC và đuôi `EF FF` từng khung 14 byte, vẽ Esp (°), Beta (°), Freq (MHz) theo thời gian cho từng mode 01 / 10 / 11 (cửa sổ 30 s / 2 phút / 10 phút / toàn bộ, theo thời gian thực hoặc kéo, lăn chuột để xem lại; nhấp đúp để quay lại thời gian thực). Khung con sai CRC / đuôi / mode được đếm riêng. `tools/mock_gateway.py` gửi mẫu beam forward để thử. **Log beam**: mỗi khung con hợp lệ ghi một dòng vào `<thư mục log>/beam/BEAM_<bắt đầu>_<kết thúc>.csv` (cột `time, epoch_ms, mode, esp_deg, beta_deg, freq_mhz, mode_value, raw_hex`; mở bằng Excel / Python). Chạy cùng nút "Ghi log" và hẹn giờ của log giám sát (dừng ghi thì đóng file và đổi tên), tự chia file theo `log/maxFileMb`, tắt khi `log/enabled = false`. File đang ghi có "dang-ghi" trong tên.
- **Nạp code**: tab FPGA (chọn nhanh TRB: chọn tất cả, bỏ chọn, đảo chọn, theo từng MB; 4 bước riêng: kiểm tra kết nối, xóa flash, nạp code, boot và xác nhận; nạp khi chưa xóa thì có cảnh báo; cột "Phiên bản code" đọc từ bản tin `99 99`. Nạp xong không lỗi thì ghi version mới bằng bản tin `44 44` rồi hỏi lại để đối chiếu. Tên file .bin toàn chữ số, đặt theo ngày `YYYYMMDD` (cùng ngày thì thêm số thứ tự cuối, ví dụ `2026101302.bin`); tên được đổi thành số nguyên (≤ 4294967294), ghi 4 byte big-endian và hiển thị lại đúng số đó. Tên có chữ hoặc quá lớn thì không ghi version) tab ACTL (cùng bản tin và quy trình 4 bước như FPGA nhưng chỉ một thiết bị: địa chỉ `00 00` trong bản tin, byte DEV gửi xuống là `06`, không broadcast) và tab STM32 (nạp lần lượt từng PSU).
- **Ghi log**: ở góc khung log có nút "Ghi log" (không màu khi không ghi; nền xanh và chữ "Đang ghi log" khi đang ghi; bấm để bật/tắt, rê chuột xem giờ hẹn) và nút "Hẹn giờ…" (chọn thời điểm bắt đầu và dừng, mỗi mốc dùng một lần). Khi dừng, file log được đóng, đổi tên kèm thời điểm kết thúc và không ghi thêm. Log lưu thân khung gốc dạng XOR với bản tin trước của cùng thiết bị rồi nén zlib theo khối ~1 MB hoặc 2 giây, nên nhỏ hơn dữ liệu thô hàng chục lần; file luôn đọc được tới khối cuối hoàn chỉnh kể cả khi app tắt đột ngột.
- **Khung log**: tab Sự kiện và tab Hex thô (bật bằng ô "Hiện bản tin hex"). Mỗi trang chỉ hiện log của mình: Chi tiết TRB hiện giám sát, điều khiển, beam và sự kiện của TRB đang xem; Cấu hình TRB hiện khung `A1/A3/A4`; PSU hiện `81 81` và `01 01`; Cấu hình PSU hiện `03 03`, `04 04`, `82 82`; Nạp code hiện khung nạp FPGA, STM32 và tiến độ nạp; Tổng quan hiện tất cả. Lỗi kết nối và lỗi đường truyền hiện ở mọi trang. File CSV `events.csv` vẫn ghi đủ mọi sự kiện.

Bản tin PSU chi tiết (giám sát, điều khiển, cấu hình, nạp STM32, từng trường và byte, kể cả phần mở rộng theo firmware APSU): `docs/psu_messages.md`. Theo firmware APSU: Supply là thanh ghi INA228 (hiện dịch phải 4 bit, dòng có dấu), vùng dự phòng của bản tin giám sát chứa trạng thái an toàn / chân EN / số lần trip theo từng cụm DCM cùng slot (hàng thẻ trạng thái trên trang PSU; version ảnh là chuỗi, đọc bằng GET_VERSION ở tab Nạp code), mỗi cụm một chân EN, cấu hình chỉ nhận khi SAFE_OFF, nạp code qua bootloader recovery (ENTER_REC, ERASE), không còn slot B và ROLLBACK.

Mọi trang đều xem được không cần mật khẩu, kể cả đọc cấu hình, kiểm tra kết nối FPGA và đọc slot STM32. Mật khẩu chế độ kỹ sư chỉ được hỏi khi ghi cấu hình xuống TRB/PSU (ghi một thiết bị hoặc hàng loạt), xóa flash FPGA, nạp FPGA, boot FPGA, nạp STM32. Mật khẩu mặc định là `admin`, đổi được ở nút "Đổi mật khẩu" trong trang Cấu hình; sau `auth/lockMinutes` phút không thao tác thì hỏi lại, hoặc bấm "Khóa". Đây là khóa chống thao tác nhầm, không phải cơ chế bảo mật.

Lưu ý khi vận hành:

- Chỉ một TRB được ở chế độ Debug (TRB Debug tự phát bản tin giám sát, hai TRB sẽ tranh bus). App từ chối Debug cho "Tất cả TRB"; đặt Debug cho TRB thứ hai thì hỏi có chuyển không (TRB cũ về Normal, giữ nguyên PA và Start). TRB đang Debug có viền xanh trên lưới tổng quan và nhãn "Debug: MBx / TRBy" ở trang chi tiết. App chỉ biết các lệnh nó đã gửi trong phiên này: TRB đã ở Debug từ trước (hoặc do tool khác đặt) thì không biết được, nên sau khi mở app nên gửi Normal cho "Tất cả TRB" nếu không chắc.
- Lệnh điều khiển TRB luôn ghi đè cả PA, Start/Stop và chế độ. Gửi "Clear trip" khi ô Start bỏ trống cũng là ra lệnh Stop.
- Nạp FPGA (cả broadcast lẫn gửi riêng) gửi liên tục mọi gói, chỉ hỏi trạng thái `88` từng TRB một lượt sau gói cuối, nên lỗi ghi flash hay gói bị mất chỉ được phát hiện ở lượt hỏi đó (không thử gửi lại gói). Broadcast tác động tới mọi TRB. TRB lỗi cần nạp lại bằng chế độ gửi riêng.
- Nạp STM32 chỉ cần một file `.bin` (≤ 639 KB). Firmware đang chạy không nhận firmware: app tự gửi ENTER_REC cho PSU để reset vào recovery, hỏi INFO tới khi slot `R`, rồi ERASE, BEGIN (17 byte, không còn version), SET_VERSION, DATA, END, COMMIT, chờ ~1 s rồi INFO (slot `A`) và GET_VERSION để đối chiếu. **Version là chuỗi ASCII = tên file `.bin` bỏ đuôi** (tối đa 32 ký tự, ký tự lạ đổi thành `_` có cảnh báo, dài hơn thì từ chối); cột Version ở tab STM32 hiện chuỗi đọc bằng GET_VERSION ("(chưa đặt)" nếu rỗng). Cần firmware PSU mới (nạp lại cả bootloader và app). PSU đã ở recovery sẵn (board mới, app hỏng) thì bỏ qua ENTER_REC; app treo thì cấp nguồn lại PSU rồi nạp (INFO được hỏi lặp lại để bắt cửa sổ 300 ms đầu). Không có ROLLBACK: muốn về bản cũ thì nạp lại file cũ.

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

Các file nằm cạnh file chạy và được tạo ở lần chạy đầu.

| File | Nội dung |
|---|---|
| `actl_tool.ini` | Cổng, số lượng thiết bị, timeout, log, hash mật khẩu |
| `thresholds.json` | Ngưỡng min/max theo từng TRB, tự cập nhật mỗi lần đọc cấu hình. Lưu **số thô** như cấu hình; phần mềm chỉ quy đổi (nhiệt độ TRM/MCU: signed16(raw)/128, nhiệt độ power: SHT31) khi so ngưỡng và hiển thị |
| `psu_thresholds.json` | Như trên, khóa theo địa chỉ PSU trong bản tin (0..4; giao diện hiển thị PSU 1..5) |
| `psu_default_config.json` | Tùy chọn: cấu hình mặc định PSU, cùng định dạng file "Lưu file…" của trang Cấu hình PSU |
| `logs/ACTL_20261029-101500_20261029-103000.alog` | Log nhị phân nén, **mỗi lần ghi một file** chứa mọi TRB, PSU và sự kiện; tên thể hiện thời điểm bắt đầu và kết thúc ghi (đang ghi thì phần kết thúc là `dang-ghi`, đổi tên khi dừng). Mặc định mỗi bản tin nhận được ghi một bản ghi (`log/minIntervalMs` = 0). Khi file đạt `log/maxFileMb` MB (mặc định 100, 0 = không chia) thì tự đóng và mở file mới, file mới bắt đầu bằng một sự kiện báo tiếp tục. Xem bằng tab **Xem log**. Định dạng: `services/log_file.h` |

Các khóa hay dùng trong `actl_tool.ini`:


## Giả lập bản tin để thử giao diện

`tools/mock_gateway.py` (chỉ cần Python 3) bơm bản tin giả vào app, không cần phần cứng:

```
python3 tools/mock_gateway.py thresholds --dir build          # ghi ngưỡng mẫu cạnh file chạy (làm trước khi mở app)
python3 tools/mock_gateway.py tcp --scenario all --rate 2      # giả Gateway: là TCP server cổng 5000; trong app nhập IP máy này rồi Kết nối
python3 tools/mock_gateway.py tcp --drop 0.2                   # cùng kết nối TCP còn trả lời đọc/ghi cấu hình, thử khi mất gói
python3 tools/mock_gateway.py hex replay.hex --scenario trip   # file hex cho monitor/replayFile
python3 tools/mock_gateway.py list                             # các kịch bản
python3 tools/mock_gateway.py selftest
```

Kịch bản: `normal`, `warning` (vượt ngưỡng), `trip` (các trip code TRB và PSU), `leds` (ADAR/PG/PA lỗi), `lost` (thiết bị im lặng rồi hồi phục), `flap`, `noise` (rác, sai CRC, khung cụt hoặc chia mảnh, địa chỉ ngoài dải), `stress`, `all`. Lệnh điều khiển và beam mà app gửi xuống được in ra ở cửa sổ chạy lệnh `tcp`.

## Giao diện

Style Fusion cộng một file QSS duy nhất (`resources/style.qss`, nạp từ resource khi khởi động). Bảng màu khai báo một chỗ ở `ui/theme.h`; QSS dùng token `@tên@` và được thay màu khi nạp. Nút phụ và nút nguy hiểm đặt bằng thuộc tính `role` (`theme::setRole(widget, "secondary" | "danger")`). Đèn LED, ô trạng thái và lưới tổng quan tự vẽ bằng QPainter (`ui/led_indicator`, `ui/status_pill`, `ui/overview_grid`, `ui/psu_grid`). Màu trạng thái cố định ở `theme::statusColor`. Ô lưới tổng quan và đèn LED chỉ dùng màu (không ký hiệu trong ô); các nhãn trạng thái dạng chữ ở thanh trên cùng có kèm ký hiệu. Trip code hiện thành 8 ô bit mỗi byte (`ui/bit_cells`).

## Kiến trúc

```
ui/        Giao diện, chỉ đọc model và gọi service
services/  Mỗi chức năng một lớp: trb_monitor, trb_control, trb_config,
           psu_monitor, psu_control, psu_config,
           fpga_ota, stm_ota, alarm_engine, log_recorder, log_file
model/     device_store (TRB), psu_store (PSU), thresholds
proto/     Định nghĩa bản tin; field_table mô tả trường dùng chung cho
           giải mã, đóng gói, hiển thị, log và ngưỡng
core/      transport (TCP client, serial, phát lại file), frame_parser, link
app/       main, settings, context
tests/     Test cho từng lớp, dùng transport và thiết bị giả lập
```

Mỗi `Link` gồm một transport, bộ tách khung và hàng đợi gửi có ưu tiên, timeout và gửi lại. Các link chạy trên một thread I/O riêng; service và giao diện chạy trên thread chính.

Mở rộng:

- **Thêm cổng**: tạo một transport và một `Link` trong `app/main.cpp`.
- **Thêm chức năng**: viết một service, đăng ký các CMD nhận của nó vào `FrameRegistry`, thêm một trang trong `ui/`.
- **Thêm trường vào bản tin**: thêm một dòng trong bảng trường ở `proto/`.

## Kết nối mạng với Gateway

Gateway là TCP server, app là TCP client. Nhập IP và cổng của Gateway ở thanh trên cùng rồi bấm "Kết nối"; app cũng tự nối khi mở, và tự nối lại mỗi 2 giây nếu mất kết nối. IP và cổng được nhớ trong `actl_tool.ini` (`monitor/gatewayAddress`, `monitor/gatewayPort`).

Card mạng của PC cần cùng dải mạng với Gateway, ví dụ Gateway `192.168.1.10` thì PC đặt IP tĩnh `192.168.1.20`, mặt nạ `255.255.255.0` (cắm dây thẳng không cần gateway mặc định hay DNS). Kiểm tra bằng `ping 192.168.1.10`. App chỉ nối ra ngoài nên thường không bị tường lửa hỏi.

## Giả lập TRB (tab "Giả lập", `actl_sim_cli`)

Giả lập đóng vai 20 MB × 8 TRB ở **phía thiết bị của Gateway**, nối qua một cổng COM RS485 (xem `docs/simulator_design.md`); không có kết nối Ethernet.

- **Tab "Giả lập"** trong ACTL Tool: chọn cổng COM (cổng nối phía thiết bị của Gateway, không liên quan tới kết nối Ethernet của app) và baud, bấm "Bắt đầu". Mục điều hướng đổi thành "Giả lập (đang chạy)" để không nhầm với thiết bị thật. Lưới 20 × 8 cho thấy từng TRB (OK, Mất, Ép giá trị, Trip, Debug); kéo chuột hoặc bấm tiêu đề MB/TRB để chọn nhiều, rồi bấm "Mất kết nối", "Trở lại", "Bình thường", ép một trường giám sát để thử vượt ngưỡng, đặt trip code theo từng bit. Ô "Bơm lỗi đường truyền" chỉnh tỉ lệ bỏ trả lời, sai CRC và độ trễ ngay khi đang chạy. Cấu hình được nhớ trong `actl_tool.ini` (`sim/*`).
- **`actl_sim_cli`** (dòng lệnh, cho script và máy không có màn hình), dùng chung mô hình với tab Giả lập:

```
actl_sim_cli --serial COM5 --baud 1000000
             [--mb 20 --trb-per-mb 8 --seed 1 --debug-period 1000 --drop 2 --corrupt 1 --delay 5..30 --hex]
```

Gateway hỏi `AB CD 23 23 MB TRB 00 00 CRC E1 E2`, giả lập trả khung giám sát 310 byte của TRB đó. Điều khiển `A2 A2`, beam `14 14`, ghi `A1 A1` và hỏi `A3 A3` cấu hình được xử lý (không có ACK); TRB bật Debug tự gửi khung giám sát mỗi giây. Bit của `INIT_ADAR` theo mặt nạ ADAR của lệnh beam gần nhất và bit của `PA` theo mặt nạ PA của lệnh điều khiển gần nhất (1 bật, 0 tắt). Bản dòng lệnh có các lệnh khi chạy (gõ `help`): `lost 1 3`, `over 1 2 "TRM1.I SEN2" 2500`, `trip 1 2 1 0x04` (MB, TRB đếm từ 1 như trên giao diện), `faults drop 10`, `status`. Chưa có PSU, nạp FPGA/STM32 và kịch bản JSON. Test: `sim_test`.

- TRB mất kết nối vẫn giữ số liệu, đèn, trip code và ô quá ngưỡng cuối cùng nhận được (dòng "Cập nhật n s trước" cho biết đã cũ bao lâu). Trên lưới tổng quan, TRB/PSU quá hạn không nhận được bản tin mới được đánh dấu `?`, nền giữ màu theo số liệu cuối với ưu tiên Trip (đỏ) > Quá ngưỡng (cam) > Tốt (xanh lá); không có màu xám riêng cho mất kết nối. Chú thích ghi "Mất kết nối (trước đó: Trip)".

- PG (Power Good) của TRM1..4: bit nào của 4 bit thấp byte PG bằng 0 thì TRB được tính là Trip (kèm dòng sự kiện "mất PG TRMn" và chú thích ở lưới tổng quan). Mọi bảng dữ liệu tô so le màu dòng; thời gian "Cập nhật ... trước" hiện dạng giờ:phút:giây.

- Trip code hiện 8 ô theo thứ tự bit 0 (LSB) ở trái đến bit 7 (MSB) ở phải. Các thẻ đếm trạng thái ở thanh trên đếm theo điều kiện, một TRB có thể tính vào nhiều thẻ (vừa trip vừa quá ngưỡng; mất kết nối nhưng trước đó đang trip hoặc quá ngưỡng), nên tổng có thể vượt số TRB.

- Mỗi dòng trong khung Sự kiện bắt đầu bằng mã loại: `[TRIP]` vào trạng thái Trip, `[WARN]` giá trị vượt ngưỡng, `[OK]` trở lại bình thường, `[PG]` Power Good, `[CTRL]` lệnh điều khiển/beam đã gửi, `[CFG]` đọc/ghi cấu hình, `[DBG]` chế độ Debug, `[OTA]` nạp code, `[NET]` kết nối Gateway, `[ERR]` lỗi, `[AUTH]` khóa/mở khóa kỹ sư. Dòng sự kiện tô màu theo mã (TRIP/PG đỏ, WARN cam, OK xanh lá, CTRL xanh dương, CFG xanh ngọc, DBG/OTA tím, NET xám, ERR đỏ đậm, AUTH nâu; TRIP, PG, WARN có nền nhạt). Sự kiện TRB/PSU mất kết nối và có lại kết nối không được ghi (xem trạng thái ở lưới tổng quan và thẻ trạng thái); nếu TRB có lại tin mà đang Trip hoặc quá ngưỡng thì vẫn ghi sự kiện đó. Trang Chi tiết TRB hiện đủ các thẻ trạng thái của TRB đang xem (Trip, Quá ngưỡng, Mất kết nối cùng lúc).

- TRB không phản hồi, sai CRC hoặc lỗi bản tin: Gateway thay bằng **khung rỗng** 310 byte `AB CD 23 23 MB TRB`, phần data và CRC toàn `0x00`, rồi `E1 E2` (vẫn nằm trong lượt gửi 8 TRB của MB). App nhận khung này không cần CRC, biết đúng TRB nào im lặng. **X chỉ khi nhận khung rỗng** (hiện ngay từ khung đầu, kể cả khi chưa có dữ liệu; có bản tin thật thì X mất). **? chỉ khi không nhận được khung nào** (kể cả khung rỗng) quá `system/staleMs` (mặc định 3000 ms): TRB chuyển Mất kết nối, giữ số liệu cuối; TRB chưa từng có số liệu giữ "chưa có dữ liệu". Không có cơ chế "đủ N khung rỗng liên tiếp thì thành ?": còn nhận khung rỗng thì vẫn là X. PSU làm giống hệt TRB. Ở chế độ Debug COM, hỏi hết thời gian chờ không đặt X (không có khung nào), chỉ tính vào thống kê lỗi.

- Số MB và TRB hiển thị trên giao diện, trong sự kiện, chú thích, tên thiết bị trong tab Xem log đếm từ **1** (MB1..MB20, TRB1..TRB8). Trên đường truyền (địa chỉ trong bản tin), file ngưỡng `thresholds.json` (khóa `"mb/trb"`) và mã nguồn vẫn đếm từ 0.

## Việc còn lại

- Giả lập: PSU, nạp FPGA/STM32, kịch bản JSON (xem `docs/simulator_design.md`).

- PSU: ACK cho lệnh điều khiển, công thức quy đổi và dấu của giá trị 3 byte, định dạng RTC (mili giây 1 byte), tách bit các thanh ghi XDP/ADS/INA.
- ACK cho lệnh điều khiển TRB.
- Công thức quy đổi của các trường TRB còn lại (bộ đếm, trạng thái, debug) nếu có.
- Trạng thái "Đang nạp" trên lưới tổng quan khi nạp FPGA.

Mỗi lệnh điều khiển (TRB `A2` 14 byte, TRB `14` 17 byte, beam 42 byte, PSU `01 01` 13 byte) là một bản tin độc lập, xem `docs/control_frame.md`.

Mọi bản tin (giám sát, điều khiển TRB / PSU / beam, cấu hình, nạp code, Calib) đi qua đường Ethernet duy nhất tới Gateway; bản tin cấu hình, nạp code và Calib có thêm phần đầu DEV + LEN khi gửi xuống Gateway.

Tab Hex thô cũng hiện các byte bị loại, hiện ở mọi trang: `RX LỖI CRC` và `RX LỖI ĐUÔI` (nguyên khung đủ độ dài nhưng sai CRC hoặc đuôi, một dòng cho cả khung), `RX BỎ QUA` (đoạn byte rác hoặc khung CMD lạ). Byte `0x00` đệm của Gateway không tính là rác nên không hiện.

**Thời gian chờ cấu hình và boot FPGA** (khóa trong `actl_tool.ini`): **TRB** ghi flash xong thì phản hồi `A4 A4` sau lệnh ghi `A1 A1`; app chờ phản hồi đó tối đa `config/flashWaitMs` (mặc định 3000 ms, chỉ là timeout) và **thoát ngay khi nhận được** phản hồi khớp giá trị vừa ghi, không cần `A3 A3`. Hết giờ không có phản hồi, hoặc phản hồi lệch, thì mới hỏi lại bằng `A3 A3` để chốt. **PSU** không phản hồi lệnh ghi (`04 04`), nên chờ hết `config/flashWaitMs` rồi chủ động gửi `03 03` hỏi lại để kiểm tra. Lệnh **đọc** cấu hình chờ trả lời `config/replyWaitMs` (mặc định 2000 ms), thử tối đa 2 lần. Sau lệnh **boot FPGA** trên TRB, app chờ **"Thời gian chờ boot"** (mặc định **10 s**, đổi ở ô cùng tên trên tab Nạp code FPGA, giá trị khởi tạo `fpgaOta/bootWaitSec`) rồi mới dùng lệnh `88` hỏi lại.

**Phần đầu DEV + LEN (chỉ đường Ethernet, PC -> Gateway)**: mọi bản tin (điều khiển, beam, cấu hình, nạp code, Calib) có thêm 3 byte ngay sau `AB CD`, trước CMD: `[AB CD][DEV][LEN 2B big-endian][CMD ...][...][CRC][E1 E2]`. `DEV`: `01` TRB, `02` PSU, `03` TRSU (sau này). `LEN`: **tổng độ dài của cả khung sau khi chèn** (tính cả `AB CD`, DEV, LEN và `E1 E2`; ví dụ Calib 150 + 3 = 153 = `00 99`). CRC vẫn tính từ byte địa chỉ nên không đổi; Gateway bỏ 3 byte này để ghép lại khung gốc gửi xuống thiết bị. Riêng bản tin beam RDPU (42 byte) không chèn DEV: phần mềm đặt `AB CD 05 LEN(2B big-endian)` (5 byte, LEN = 47) trước nguyên khối 42 byte, Gateway bỏ 5 byte đầu. DEV theo chức năng: điều khiển TRB, beam TRB, cấu hình TRB, nạp FPGA, Calib = `01`; điều khiển PSU, cấu hình PSU, nạp STM32 = `02`; nạp code ACTL = `06` (chú ý `AB CD 06 00 0D` còn là bản tin mode: Gateway phân biệt bằng CMD, mode là `01 01`). Không còn khung điều khiển tổng 107 byte có mask. Không áp dụng cho chiều trả lời (Gateway -> PC, vẫn là khung gốc) và cho chế độ Debug COM (nối thẳng, khung gốc). Định nghĩa: `proto/gateway_header_proto.h`; mô phỏng phía Gateway (`tools/mock_gateway.py`, `sim::BusPort::setGatewayHeader`) tự bỏ phần đầu này.

**Calib**: tab gửi bản tin Calib (`AB CD 18 18 MB TRB` + RX_CHN_EN 4 byte + TX_CHN_EN 4 byte + 32 kênh x (phase TX, phase RX, amp TX, amp RX) + 4 byte dự phòng + CRC + `E1 E2`, 150 byte, CRC từ byte MB) qua Ethernet. Tích chọn kênh RX/TX, nhập giá trị số nguyên không dấu, nhập/xuất file JSON để dùng lại; chi tiết ở `docs/control_frame.md`.

Bản tin giám sát PSU (`81 81`) dài 310 byte như TRB (byte 263..306 dự phòng). PSU cũng có X (khung rỗng của Gateway, hiện ngay), ? (quá hạn) và OFF (cụm tắt) trên tổng quan; một lượt Gateway gửi 20 TRB + 5 PSU (7750 byte) được tách theo CMD `23 23` / `81 81`.

**Xem log**: tab đọc file `.alog` (nhiều file cùng lúc, ghép lên một trục thời gian). Cột trái: danh sách file, cây thiết bị (TRB theo MB, PSU) và danh sách trường có ô lọc. Mỗi trường được tích là một đồ thị, các thiết bị đã tích là các đường song song trong đồ thị đó (tối đa 12 đồ thị, 16 đường mỗi đồ thị). Lăn chuột phóng to/thu nhỏ trục thời gian, kéo để dịch, nhấp đúp xem toàn bộ; trỏ chuột hiện giá trị tại thời điểm đó ở mọi đồ thị. Vạch đỏ đánh dấu mỗi lần thiết bị trip. Bảng bên dưới liệt kê sự kiện và các lần đổi trạng thái (Trip, Quá ngưỡng, Tốt); bấm một dòng để tới thời điểm đó.
