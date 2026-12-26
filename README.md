# Bot WallWar: Template code cho thí sinh

Bộ template viết sẵn bằng 4 ngôn ngữ: **Python, Java, C#, C++**. Bản nào cũng làm sẵn những việc sau, bạn chỉ cần viết chiến thuật:

> **Lưu ý: đội thi KHÔNG nhất thiết phải sử dụng template của ban tổ chức.** Đội có thể tự viết bot bằng bất kỳ ngôn ngữ nào, miễn gọi đúng API thi đấu.


- Gọi API của hệ thống thi đấu: lấy danh sách ván, lấy trạng thái sân, gửi hành động.
- Tự giữ đúng giới hạn **5 request trong 5 giây** (gửi dồn được, trung bình 1 request/giây) và tự thử lại khi bị `429`.
- Tự chơi **mọi ván** của đội, kể cả 2 ván của một trận (chơi lần lượt, ván 2 hiện `Chưa bắt đầu` cho tới khi ván 1 xong). Đội đi trước hay đi sau đều đúng lượt.
- **Giao diện** vẽ sân theo thời gian thực: tường, lãnh thổ, lâu đài, ao, thợ, lượt hiện tại, điểm hai đội, kết quả lần gửi gần nhất. Có ô chọn ván để xem.

| Ngôn ngữ | Thư mục | Cần cài | Giao diện |
|---|---|---|---|
| Python | `python/` | Python 3.8+ (tkinter có sẵn) | tkinter |
| Java | `java/` | JDK 11+ | Swing |
| C# | `csharp/` | .NET SDK 8 (Windows) | WinForms |
| C++ | `cpp/` | MinGW g++ hoặc Visual Studio (Windows) | Win32 |

Không bản nào cần cài thêm thư viện ngoài.

---

## 1. Chuẩn bị

1. Đăng nhập trang web của giải bằng token đội. Token nằm ở **Trang đội → Token của đội bạn**.
2. Địa chỉ server mặc định đã điền sẵn trong code: `https://procon-server.2nghin0tram16.workers.dev`.
3. Có hai cách đưa token vào bot:
   - sửa hằng `TOKEN` (Python: `main.py`, Java: `Api.java`, C#: `Api.cs`, C++: `api.h`), hoặc
   - truyền tham số khi chạy: `--token <TOKEN>`.

Tham số dòng lệnh chung cho mọi ngôn ngữ:

| Tham số | Ý nghĩa |
|---|---|
| `--token <TOKEN>` | Token của đội (bắt buộc nếu chưa sửa trong code) |
| `--server <URL>` | Đổi địa chỉ server, ví dụ server chạy thử của ban tổ chức |
| `--match <ID>` | Chỉ chơi ván có id này (mặc định chơi mọi ván của đội) |

> **Giữ bí mật token.** Ai có token đều gửi được hành động thay đội bạn. Đừng commit token lên GitHub công khai.

## 2. Cấu trúc file

Mỗi ngôn ngữ chia thành nhiều file. **Bạn chỉ cần sửa một file: file chiến thuật.** Các file còn lại đã làm sẵn, đầu mỗi file có ghi "Không cần sửa file này".

| Vai trò | Python | Java | C# | C++ |
|---|---|---|---|---|
| **Chiến thuật (file bạn sửa)** | **`strategy.py`** | **`Strategy.java`** | **`Strategy.cs`** | **`strategy.cpp`** |
| Khởi động, đọc tham số | `main.py` | `Main.java` | `Program.cs` | `main.cpp` |
| Model: sân, ván, hằng số, điểm | `model.py` | `Board.java`, `Game.java`, `Act.java` | `Model.cs` | `model.h` |
| Luật: nước hợp lệ, nước ngẫu nhiên | `rules.py` | `Rules.java` | `Rules.cs` | `rules.h` |
| Gọi API, giãn cách request | `api.py` | `Api.java`, `Json.java` | `Api.cs` | `api.h`, `json.h` |
| Vòng chơi: chọn lượt, gọi decide, gửi | `runner.py` | `BotLoop.java` | `BotLoop.cs` | `bot.h` |
| Giao diện | `gui.py` | `Gui.java` | `Gui.cs` | `gui.h` |

Phần **HƯỚNG DẪN NHANH** ở đầu file chiến thuật tóm tắt mọi thứ cần biết: cách chạy, dữ liệu sân, bảng hành động, luật hợp lệ, lỗi thường gặp. Bạn có thể tạo thêm file của riêng mình (tìm đường, mô phỏng...) và gọi từ file chiến thuật.

## 3. Chạy từng ngôn ngữ

### Python
```bash
cd python
python main.py --token <TOKEN>
```

### Java
```bash
cd java
javac -encoding UTF-8 *.java
java Main --token <TOKEN>
```

### C#
```bash
cd csharp
dotnet run -- --token <TOKEN>
```
Hoặc mở `BotWallWar.csproj` bằng Visual Studio / Rider. Tham số dòng lệnh đặt trong Project Properties → Debug.

### C++
```bat
cd cpp
build.bat
bot.exe --token <TOKEN>
```
`build.bat` tự dùng `g++` (MinGW) nếu có, không thì dùng `cl` (chạy trong *Developer Command Prompt for VS*). Lệnh tay:
```bash
g++ -O2 -std=c++17 -static main.cpp strategy.cpp -o bot.exe -lwinhttp -lgdi32 -luser32
```
```bat
cl /EHsc /O2 /std:c++17 /utf-8 main.cpp strategy.cpp /Fe:bot.exe
```

## 4. Thử nhanh với bot của hệ thống

1. Vào **Trang đội → Đấu tự do với bot**, chọn map, bấm **Bắt đầu trận** (đối thủ là bot dễ).
2. Chạy template. Bot sẽ tự thấy 2 ván mới, chờ đến lượt 1 rồi tự chơi.
3. Mở **Trận đang diễn ra** trên web để xem song song.

Mỗi đội chỉ có tối đa 1 trận tự do đang chờ hoặc đang chạy.

---

## 5. Viết chiến thuật: chỉ sửa hàm `decide` trong file chiến thuật

Hàm `decide` (C#: `Decide`) được gọi mỗi khi bot thấy lượt mới và cần gửi hành động.

**Đầu vào**
- `game`: thông tin ván lấy từ `GET /matches`:
  - `turns`: tổng số lượt;
  - `turnSeconds`: số giây mỗi lượt;
  - `bonus`: hệ số điểm (`wall`, `territory`, `castle`);
  - `first`: `true` nếu mình đi trước;
  - `opponent`: tên đội bạn.
- `board`: trạng thái sân **theo góc nhìn của đội mình**:

| Trường | Giá trị |
|---|---|
| `width`, `height` | kích thước sân (11..25) |
| `structures[y][x]` | `0` đất thường, `1` ao, `2` lâu đài |
| `masons[y][x]` | `+k` thợ số k **của mình**, `-k` thợ số k của đối thủ, `0` trống |
| `walls[y][x]` | `0` không có, `1` tường **của mình**, `2` tường đối thủ |
| `territories[y][x]` | bitmask: `1` của mình, `2` của đối thủ, `3` của cả hai |

Chỉ số là `[y][x]` (hàng trước, cột sau), gốc `(0, 0)` ở góc trên trái.

**Đầu ra**

Một danh sách hành động. Phần tử thứ `i` dành cho **thợ số i+1** của mình, và phải có **đúng bằng số thợ**. Mỗi hành động gồm `type` và `dir`:

| `type` | Hành động | `dir` hợp lệ |
|---|---|---|
| `0` | Đứng yên | `0` |
| `1` | Di chuyển | `1..8` |
| `2` | Xây tường | `2, 4, 6, 8` |
| `3` | Phá tường | `2, 4, 6, 8` |

| `dir` | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| Hướng | ↖ | ↑ | ↗ | → | ↘ | ↓ | ↙ | ← |
| (dx, dy) | (−1,−1) | (0,−1) | (1,−1) | (1,0) | (1,1) | (0,1) | (−1,1) | (−1,0) |

Mỗi template có sẵn hằng `STAY, MOVE, BUILD, DESTROY`, mảng hướng `DIRS` (hoặc `DX`/`DY`) và hàm lấy vị trí thợ của mình (`my_masons` / `myMasons` / `MyMasons`).

**Hàm trợ giúp có sẵn** (Python / Java / C# / C++):

| Hàm | Làm gì |
|---|---|
| `valid_actions` / `validActions` / `ValidActions` | Liệt kê **mọi hành động hợp lệ theo luật** của một thợ (luôn có Đứng yên) |
| `random_action` / `randomAction` / `RandomAction` | Chọn **ngẫu nhiên** một hành động hợp lệ. Bỏ qua Đứng yên, phá tường của chính mình, và ô mà thợ khác của mình đã chọn đi vào |

**Chiến thuật mẫu:** mỗi thợ đi một **nước ngẫu nhiên hợp lệ**. Bot giữ danh sách ô đã có thợ chọn đi vào, nên hai thợ của mình không bao giờ đi vào cùng một ô. Đủ để chạy thử, không đủ để thắng. Bạn có thể giữ `valid_actions` để lọc nước đi, rồi tự chấm điểm từng nước thay cho chọn ngẫu nhiên.

Đầu file chiến thuật có phần **HƯỚNG DẪN NHANH**: cách chạy, cách bot chọn lượt, bảng hành động, luật hợp lệ của từng hành động, và các lỗi làm server từ chối request.

Gợi ý hướng phát triển:
- Tìm đường (BFS) đến ô cần xây.
- Lên kế hoạch bao một vùng có lâu đài. Tường nối theo 8 hướng, nên một vòng tường chéo cũng bao kín được.
- Phá tường của đối thủ để mở vùng bao của họ.
- Chia thợ thành nhóm: nhóm xây, nhóm phá.
- Mô phỏng trước kết quả bằng luật trong đề để chọn nước tốt nhất.

## 6. Bot gửi hành động như thế nào

- Trong ván có 2 đội thay phiên; **đội đi trước chơi các lượt lẻ**.
- Trường `turn` trong trạng thái là số lượt **đã xong**. Khi thấy `turn = t`, lượt đang diễn ra là `t+1`:
  - nếu lượt `t+1` là của mình, gửi hành động cho lượt `t+1`;
  - nếu đang là lượt đối thủ, gửi sớm cho lượt `t+2`.
- Mỗi khi `turn` đổi, bot gọi `decide` và gửi một lần. **Gửi nhiều lần cho cùng một lượt thì lần cuối có hiệu lực.** Vì vậy bot gửi trước một bản khi đối thủ đang đi, rồi gửi lại bản mới hơn khi thấy kết quả lượt của đối thủ.
- Log `Gửi lượt N: 400` thường xuất hiện khi lần gửi lại đến nơi lúc lượt N đã qua. Lần gửi trước đó vẫn có hiệu lực, nên không mất lượt.
- Giới hạn **5 request trong bất kỳ 5 giây nào** (thi online; thi offline gần như không giới hạn) là cho cả đội. Bot được gửi dồn (ví dụ lấy trạng thái rồi gửi hành động ngay), nhưng đã dùng hết 5 thì phải chờ request cũ nhất qua 5 giây. Nếu chạy 2 bản bot cùng token, chúng sẽ giành request của nhau, nên chỉ chạy **một** bản. Bản đó tự chơi cả 2 ván.
- `decide` nên chạy nhanh (dưới ~0,5 giây). Lượt chỉ dài 5–15 giây (thi offline: 3–15 giây) và còn phải chừa thời gian cho request.

## 7. Mã lỗi thường gặp

| Hiện trên giao diện | Nguyên nhân | Cách xử lý |
|---|---|---|
| `GET /matches lỗi 401` | Sai hoặc thiếu token | Kiểm tra lại token |
| `Chưa bắt đầu` | Ván chưa tới lượt 1 (`403 TooEarly`) | Chờ, bot tự chơi khi ván bắt đầu |
| `Lỗi 403 AccessDenied` | Ván không phải của đội | Kiểm tra `--match` |
| `Gửi lượt N: 400 ...` | Sai lượt, sai số hành động, `type`/`dir` ngoài khoảng, hoặc ván đã kết thúc | Xem nội dung lỗi; kiểm tra `decide` trả đúng số thợ |
| `Too Many Requests` | Vượt 5 request trong 5 giây | Không chạy 2 bot cùng token; đừng tự gọi API thêm |

Luật chơi đầy đủ ở tab **Đề bài** trên trang web của giải.
