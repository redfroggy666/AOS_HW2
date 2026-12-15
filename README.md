# Advanced Operating Systems — Homework 2

使用 C11、POSIX TCP Socket 與 pthread 實作多客戶端遠端檔案管理，展示 System Protection 與 Distributed Synchronization。Server 管理使用者身分、每人 Capability List、檔案 metadata，以及每個檔案的讀寫同步。Deadline：2026/12/17。

## 快速開始

macOS 需 Command Line Tools；Linux 需 C compiler、Make、POSIX pthread。自動測試另需 Python 3 標準函式庫，服務本身完全由 C 實作。

```sh
make
sh tests/generate_test_files.sh
./server 8080
```

在另一個 Terminal，以同一個專案目錄為工作目錄：

```sh
./client 127.0.0.1 8080 Ken
```

輸入：

```text
whoami
create note.txt rwr---
write note.txt o
read note.txt
ls
changemode note.txt rw----
help
exit
```

Demo Server：`./server 8080 --demo`。跨電腦連線請將 `127.0.0.1` 換成 Server 的 IPv4 位址，確認路由、防火牆及 port 可通。Server 綁定 `0.0.0.0`；不包含 IPv6 listener。所有相對檔案路徑以啟動程序時的工作目錄為準。

`make clean` 只刪除可執行檔與 object files，保留使用者資料。Makefile 使用 `-std=c11 -Wall -Wextra -Wpedantic -O2 -pthread`。目前機器的 macOS 27 預覽 SDK 無法被其 TAPI linker 解析，因此若本機有 26.5 SDK，Makefile 預設選用它；可用 `make SDKROOT=/your/sdk` 覆寫。Linux 不使用這個分支。

## 專案結構與模組

```text
AOS_HW2/
├── server.c                 TCP listener、thread/session、指令、metadata、交易上傳
├── client.c                 互動 CLI、本地檔案、協定與 ACK
├── common.h / common.c      通訊邊界、完整收送、檔名驗證、日誌、Demo chunk
├── capability.h / .c        六個使用者各自的 Capability List、更新與查詢
├── synchronization.h / .c   每檔案 FIFO Readers–Writers Lock
├── Makefile
├── README.md
├── DEMO.md
├── TEST_REPORT.md            實際執行測試後自動產生
├── server_files/             Server 正式檔案與傳輸中的隱藏暫存檔
├── client_files/
│   ├── Ken/                 其他五名使用者也各有獨立目錄
│   ├── Barbie/
│   ├── Alice/
│   ├── Bob/
│   ├── David/
│   └── Carol/
└── tests/
    ├── generate_test_files.sh
    ├── run_tests.py
    ├── acceptance_cases.py   10 MiB 五種同步、完整權限矩陣、大檔斷線驗收
    ├── test_results.json     每項結果、SHA-256、鎖事件與真實時間戳記
    ├── server_test.log       三個隔離測試 Server 的合併原始紀錄
    └── artifacts/            真實 Server logs 與 C Client output
```

Server 每次 accept 後建立獨立、detached pthread；session 結束即關閉 socket。使用固定、只增不刪的 256-slot file table，讓其他 thread 已取得的 file pointer 持續有效。每檔案保存 name、owner index、group（由 owner 的固定群組推得）、permission、size、created/modified time 與獨立 FileLock。`ls` 顯示這些欄位，時間以 Unix epoch seconds 表示。

## 使用者與群組

| Username | Group |
|---|---|
| Ken | AOS-students |
| Barbie | AOS-students |
| Alice | AOS-students |
| Bob | CSE-students |
| David | CSE-students |
| Carol | CSE-students |

群組對應為 Server 固定資料；未知使用者拒絕登入。Client 只能傳 username，不能宣告群組。下載存入 `client_files/USERNAME/FILENAME`；不同帳號目錄互不覆蓋。同一帳號同一目錄的兩個 Client 同時下載同名檔案時，各自以不同暫存檔接收，最後完成者替換該帳號的同名檔案。

## Command Reference

| CLI command | 說明 |
|---|---|
| `create FILE MODE` | 建立空檔，登入者為 Owner，群組由 Server 決定；重複檔名拒絕 |
| `read FILE` | 查 READ capability、取得共享鎖、下載並 ACK |
| `write FILE o` | 上傳本地同名檔案並原子覆蓋；不存在本地檔時不發出上傳 |
| `write FILE a` | 將本地檔附加到 Server 原檔，完成後原子替換 |
| `changemode FILE MODE` | 僅 Owner；更新所有人的 capability，Owner 本身也受新讀寫權限約束 |
| `ls` | 列出全部管理檔的 metadata；不代表使用者有讀取內容的權限 |
| `whoami` | 顯示 Server 確認的 username/group |
| `help` | 顯示指令 |
| `exit` | 結束 session |

MODE 嚴格為六字元：owner/group/others 各兩字元；每組依序只能是 `r` 或 `-`，以及 `w` 或 `-`。例如 `rwr---` 代表 Owner rw、Group r-、Others --；`-w----` 與 `------` 也有效。檔名限 1–255 個 ASCII 英數字、`_`、`-`、`.`，不得以 `.` 起頭或含 `..`。拒絕 `/`、`\`、空白、非 ASCII 與 shell 特殊符號；不提供子目錄操作。

## Capability List 與 ACL

每名使用者有一個 `CapabilityList`，內含 `(filename, can_read, can_write)` entries。沒有任何讀寫能力時，該檔 entry 會移除。建立檔案與修改 mode 時，以 owner/group/others 字串計算每個人的能力並更新列表；**實際 read/write 授權只查該使用者自己的列表**，不在讀寫路徑重新套 owner/group/others 規則。Owner 身分只額外用於 `changemode`。

ACL 以「物件」為中心，例如某檔案列出哪些使用者可做什麼；Capability List 以「主體」為中心，某使用者列出其可存取的物件與操作。本作業的能力由可信任 Server 內部保存，不是可攜帶、可委派的密碼學 token。

`create` 印出 CREATE 六人快照。`changemode` 在同一個 metadata critical section 印出 BEFORE、更新 entries、印出 AFTER。每個指令均印出 OPERATION 快照，讀寫另印 initial/recheck 查詢與 QUERY 快照，拒絕時記錄原因。任何 entry/metadata 的讀寫都在同一個 metadata Mutex 內，防止看到半套更新。

## Readers–Writers Synchronization

每個檔案各有自己的 `FileLock`，由 pthread mutex/condition variable 實作 FIFO admission：

1. 每個請求取得遞增 ticket；只有 serving ticket 可入場。
2. Reader 要求沒有 Writer。入場後立刻推進 serving，允許相鄰 Readers 同時入場。
3. Writer 要求沒有 Reader 或 Writer。Writer 排到前面時，後到 Readers 不可越過它，因此避免 Writer starvation。
4. 完成時更新 readers/writer，broadcast 喚醒等待者。正常完成、EOF、RST、ACK/COMMIT 錯誤、IO 錯誤均走釋放路徑。

| Current | Incoming | 行為 |
|---|---|---|
| Read | Read | 同時允許，Active Readers 可大於 1 |
| Read | Write | Writer blocking，直到所有 Readers 完成 |
| Write | Read | Reader blocking |
| Write | Write | 後到 Writer blocking |
| A 任意操作 | B 任意操作 | 各檔案鎖獨立，可以並行 |

Mutex 適合短暫、獨占的共享狀態更新。讀寫鎖額外允許多個只讀者共享持鎖，Writer 則獨占。單一 global transfer lock 會讓不同檔案互相阻擋，因此本系統只用 global metadata Mutex 做短暫查詢與更新，絕不涵蓋網路傳輸或等待 file lock。

**Lock ordering**：metadata lookup/初查 → 釋放 metadata → 等待並取得 file lock → 短暫取得 metadata 重新授權 → 釋放 metadata → 完整傳輸 → 短暫 metadata commit（寫入時）→ 釋放 file lock。file lock 內部 mutex 只保護 ticket/counters/condition，不在網路 IO 時持有。log mutex 僅包住單筆輸出，不會反向取得 metadata/file mutex，避免循環等待。

`changemode` 只取 metadata Mutex，因此不會被長時間傳輸卡住；等待者取得 file lock 後必須重新查 capability。授權的線性化時點是這次 recheck：已被允許開始的傳輸可完整結束，之後 mode 改變不會中途改變其資料流；更新後才 recheck 的操作立即使用新權限。Owner 可在自己無讀寫能力時恢復 mode。

Lock 涵蓋整段傳輸：Read 到 Client 寫完並送 ACK；Write 到收齊 bytes、COMMIT、暫存 close、rename 與 metadata 更新。每個 REQUEST、WAITING、ACQUIRED、RELEASED 事件都有實際 timestamp、file/user/mode/ticket、readers 與 writer。FIFO 公平性以有限服務時間及 thread 最終獲得排程為前提。

## Network Protocol 與檔案交易

所有控制訊息為 ASCII，以 LF 結尾（上限 1023 bytes，含 LF）；CR、NUL、過長訊息拒絕並關閉該 session。數值為十進位。一次連線逐條執行命令；不同連線可並行。TCP 是 byte stream，一次 send 可能只寫入部分資料，recv 也可能只拿到部分或多條訊息。因此 `send_all`、`recv_all` 反覆處理剩餘 bytes 與 EINTR；`recv_line` 精確停在 LF，不會吃掉接續 binary 內容。

```text
Client -> HELLO Ken\n
Server -> OK Ken AOS-students\n               或 ERR reason\n

Client -> create note.txt rwr---\n             changemode / whoami / help / exit 同類
Server -> OK message\n                        或 ERR reason\n

Client -> ls\n
Server -> LIST N\n
Server -> N 個 metadata lines，每行 LF 結尾

Client -> read data.bin\n
Server -> DATA SIZE\n                         或 ERR reason\n（此時無內容）
Server -> 恰好 SIZE bytes，可能為 0，無額外分隔字元
Client -> ACK\n                               完整存檔後確認
Server -> OK Read complete\n

Client -> write data.bin o SIZE\n              CLI 自動加上本地檔案大小
Server -> READY\n                             或 ERR reason\n（Client 不得先傳內容）
Client -> 恰好 SIZE bytes
Client -> COMMIT\n
Server -> OK Write complete\n
```

Read/Write 在授權與取得鎖之前不傳檔案內容；Writer 收到 READY 才上傳。Write 將資料存到 `server_files/.upload-XXXXXX`（mkstemp 唯一檔名）；Append 先複製原檔到暫存，再收新 bytes。收齊 bytes 與 COMMIT、flush/close 成功後，以同目錄 rename 原子替換。任何傳輸中斷不動原檔並刪除暫存；傳輸開始後若失敗就關閉連線，避免失去 byte 邊界後誤解下一條命令。Server 已 commit、但成功回覆在網路上遺失時，Client 無法確知結果；本協定沒有 transaction ID 或自動重試。

下載也先收進 Client 的唯一暫存檔，完整接收與 close 後才替換本地正式檔，再送 ACK。`send_file` / `receive_file` 處理 binary/文字/空檔，每塊最多 4096 bytes，不靠文字結束符判斷檔尾。Demo mode 在 Server 的每個傳輸 chunk 加 5ms，約每 MiB 印進度（0-byte 無 chunk）；正常模式無人工延遲。10 MiB 一個方向約需 13 秒，實際依環境而異。

以 strict basename 驗證、directory fd＋openat/renameat、O_NOFOLLOW 阻止路徑跳脫與符號連結讀取；不將命令交給 shell。Server 忽略 SIGPIPE，並檢查 send/recv 結果。登入與傳輸期間的 socket IO 無進展超過 30 秒會失敗以釋放資源；CLI 等待下一條指令時允許持續閒置。持續慢速送資料仍可能占用 thread。傳輸成功不等同 fsync 耐斷電保證。

## 測試、並行證據與報告

```sh
make test
```

測試只使用 Python 標準函式庫，Server、Client 都是實際編譯的 C 執行檔。`make test` 會先重新 clean build，檢查回傳值及警告，再在獨立 temporary working directories 啟動 normal/demo/acceptance Server，不更動展示資料。每個 case 顯示 PASS/FAIL，完成後更新 [TEST_REPORT.md](TEST_REPORT.md)，保留 [JSON 結果與事件時間](tests/test_results.json)、[合併 Server log](tests/server_test.log)、[build log](tests/artifacts/build.log)、[normal log](tests/artifacts/normal_server.log)、[demo log](tests/artifacts/demo_server.log)、[10 MiB acceptance log](tests/artifacts/acceptance_server.log) 與 [C Client log](tests/artifacts/c_client.log)。完整 TA 步驟見 [DEMO.md](DEMO.md)。

L01–L05 在無人工延遲的 Normal Mode 以 10 MiB 檔案實測 Read+Read、Read+Write、Write+Read、Write+Write、不同檔案並行，每個成功 Writer 也傳送 10 MiB；L04 另外驗證 20 MiB 附加結果。以部分 payload／ACK 及真實事件建立 barrier，檢查鎖狀態、事件偏序與 SHA-256。A01–A12 涵蓋 Owner/Group/Others 的四種讀寫組合，A13 驗證 Capability entries 新增、更新、移除與重新新增。L06–L08 補上大檔斷線與等待 Reader 的權限撤銷。I01 比較原有使用者資料的前後快照與雜湊。

同步測試主動延後 Read ACK 或 Writer payload，維持真實持鎖狀態，等到 Server 記錄 WAITING 才釋放持鎖者；檢查 ACQUIRED/RELEASED 的事件順序與實際 counters。Read+Read 必須看到 `readers=2` 且還沒有 RELEASED；不同檔案測試必須在 A 仍持 WRITE lock 時完成 B 的 READ。這些證據直接說明操作期間重疊，單靠兩個 Client 畫面同時存在或總耗時相近不能證明並行。測試最後重播所有鎖事件核對互斥、計數與最終歸零；這是實際執行證據，並非所有排程的形式化證明。

## Homework Requirements Coverage

| 規格／評分項目 | 實作位置 | 驗證 |
|---|---|---|
| Server Management 25%：TCP、per-client pthread、六人、斷線處理 | server/common/client | P01、P18、P20、P23、P25、P27、S06、S11 |
| Capability List 30%：每人列表、真實查詢、建立／新增／移除、Before/After、Mutex | capability；server authorize/change_mode | P02–P08、P11–P13、P26、S07 |
| Synchronization 40%：per-file lock、shared readers、exclusive writers、blocking、重查、公平性 | synchronization；server read/write | S01–S08、S10、S11 |
| Comments 5%：protocol、lock ordering、資料結構、授權時點 | 三個 header、server/common/synchronization 重要註解 | 程式碼可直接檢閱 |
| create/read/write/changemode、helper commands、metadata | server/client | P03–P17、P22、P23 |
| TCP partial IO、binary、0 byte、10 MiB、原子上傳、檔名限制 | common/server/client | P09、P10、P16–P21、P24、P25 |
| Log、Demo chunk 與進度 | common/synchronization/server | S09 及保留的真實 logs |
| Make、文件、測試報告、TA 操作 | Makefile、README、DEMO、tests | make、make test、TEST_REPORT |

## 已知限制與安全邊界

- 身分識別只有 username，無密碼、TLS、強認證或端到端完整性驗證；同一人可冒用任一既知帳號。Capability 防護假設登入身分可信，僅適合受控作業環境。SHA-256 是測試檢查，傳輸協定本身沒有雜湊交換。
- Capability/metadata 僅存記憶體；磁碟內容保留但 Server 重啟不恢復管理狀態，也不自動收編既存檔。既存同名磁碟檔會阻止 create。要重複 Demo 請先停止 Server，備份後將舊 server_files 目錄移開，再啟動建立新目錄；不可在執行中手動更動管理檔。
- 最多 256 個管理檔，每個檔案／單次上傳最大 1 GiB（Append 也檢查最終大小）。沒有 delete、子目錄、動態帳號、配額、連線數限流、斷點續傳、崩潰復原與 fsync 持久交易。
- Server 採每連線一條 thread；沒有對大量惡意連線提供 DoS 防護。排隊中斷線的 session 要等到該 ticket 入場並發現 EOF/IO error 後清理；不會跳過 ticket 或讓隊列卡死。
- 目錄與檔案假設只由本系統管理，不保證對抗同一 OS 帳號的本機惡意程序、hard links 或目錄更換攻擊。Client 端帳號資料夾是邏輯隔離，不取代 OS 使用者權限隔離。
- Server 結束使用 Ctrl-C / SIGTERM，由 OS 回收 socket/thread；未實作 graceful shutdown 或啟動時清理崩潰留下的暫存。若程序在 rename 前崩潰，可能留下 `.upload-*`。
- 本次已在 macOS Apple Silicon／Clang 實際編譯測試；Linux/GCC 與實體跨機網路尚未實測。程式採 C11/POSIX，Makefile 提供 UNIX 編譯方式。
