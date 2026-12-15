# AOS Homework 2｜TA Demo 操作指南

展示順序為 **六位使用者登入 → 檔案與權限 → 四種讀寫同步 → 檢查附加結果**。第 1 節只在首次套用精簡模式時執行。每次練習或正式 Demo 從第 2 節開始。

## 1. 首次準備精簡模式

如果你已經套用過補丁，可以直接到第 2 節。在 Mac 的 **一般 Shell** 執行：

```sh
cd ~/Desktop/AOS_HW2
patch -p1 < ~/Documents/Codex/2026-12-10/new-chat/aos-hw2-demo-clean.patch && make
```

若補丁放在別處，改成實際路徑。在 Linux 虛擬機操作時，使用虛擬機內的專案和補丁路徑。若你已把修改後的原始碼複製進 Linux，只需要在 Linux 重新編譯。

## 2. 終端機 1｜啟動 Server

從專案根目錄執行以下指令。若在 Linux 上，將第一行改成虛擬機內的專案路徑。

```sh
cd ~/Desktop/AOS_HW2 &&
make &&
DEMO_ROOT="$(mktemp -d /tmp/aos-hw2-demo.XXXXXX)" &&
cp server client "$DEMO_ROOT/" &&
mkdir -p "$DEMO_ROOT/tests" &&
cp tests/generate_test_files.sh "$DEMO_ROOT/tests/" &&
cd "$DEMO_ROOT" &&
sh tests/generate_test_files.sh &&
printf '\nDemo 目錄：%s\n\n' "$PWD" &&
./server 8080 --demo-clean | tee server-demo.log
```

- 畫面出現 `listening port=8080` 代表 Server 已準備好。保持這個分頁開著，接下來啟動 Client。
- 複製印出的 **Demo 目錄**。每次新建目錄可從空的 Server 檔案資料開始，測試用的本地檔案則由腳本準備。
- 如果出現 `Usage: ... [--demo]`，表示跑到舊版。先確認第 1 節已完成，再從第 2 節重新建立目錄與複製執行檔。若需要完整日誌，可使用 `--demo`。
- 如果 8080 已被占用，可換成 8081。Server 和六個 Client 都要使用相同的 port。

## 3. 終端機 2–7｜六個 Client 登入

每個新分頁先輸入 `cd /tmp/aos-hw2-demo.XXXXXX`，把路徑換成第 2 節印出的**實際目錄**。接著每個分頁執行一條啟動指令。

| 分頁 | 啟動指令 | 群組 |
|---|---|---|
| 2 | `./client 127.0.0.1 8080 Ken` | AOS-students |
| 3 | `./client 127.0.0.1 8080 Barbie` | AOS-students |
| 4 | `./client 127.0.0.1 8080 Alice` | AOS-students |
| 5 | `./client 127.0.0.1 8080 Bob` | CSE-students |
| 6 | `./client 127.0.0.1 8080 David` | CSE-students |
| 7 | `./client 127.0.0.1 8080 Carol` | CSE-students |

六個 Client 保持登入。指給 TA 看 Server 的六個 `[LOGIN]` 事件和群組，也可以在各 Client 輸入 `whoami`。

## 4. 檔案與 Capability List

下表指令輸入在對應的 **Client 提示符**（例如 `Ken>`）。同一個 Client 一次輸入一行，等提示符回來再打下一條。

| 次序 | 分頁 | 指令 | 結果與 TA 要看的重點 |
|---|---|---|---|
| 1 | Ken | `create note.txt rwr---` | `[CAPABILITY][CREATE]` 顯示 Ken `rw`，Barbie／Alice `r-`，其餘無此項目。 |
| 2 | Ken | `write note.txt o`，接著 `read note.txt` | 上傳覆蓋成功，下載存入自己的目錄。可接著輸入 `ls` 給 TA 看檔案大小。 |
| 3 | Barbie | `read note.txt` | 同組可以下載。 |
| 4 | Barbie | `write note.txt o` | `ERR No WRITE capability`。Server 出現 `[DENIED]`。 |
| 5 | Bob | `read note.txt`，接著 `write note.txt o` | Others 讀寫都被拒絕。 |
| 6 | Ken | `changemode note.txt rw----` | 比較 `[CAPABILITY][BEFORE]` 與 `[CAPABILITY][AFTER]`，Barbie／Alice 的項目被移除。 |
| 7 | Barbie | `read note.txt` | `ERR No READ capability`，撤銷後立即生效。 |
| 8 | Ken → Bob | Ken 輸入 `changemode note.txt rwrwrw`。Bob 再輸入 `read note.txt` 和 `write note.txt o`。 | Others 新增權限後，Bob 可以讀寫。 |

跟 TA 說：「`rwr---` 拆成 `rw | r- | --`，依序是 Owner、Group、Others。建立檔案或改 mode 時，Server 更動每位使用者的 Capability List。讀寫會查詢該使用者在這個檔案上的權限。」

## 5. 同一檔案的四種讀寫同步

**Ken 分頁**先執行下面兩條，等 `OK Write complete` 再開始。測試檔初始大小為 **10 MiB**。

```text
create data.bin rwrwrw
write data.bin o
```

每列是一組測試。第一個分頁送出指令並取得鎖後，趁傳輸仍在進行，立刻換到第二個分頁送出指令。等兩邊都完成，再進下一組。

| 情境 | 第一個分頁 | 立刻切到第二個分頁 | Server 日誌通過條件 |
|---|---|---|---|
| 讀＋讀 | Ken `read data.bin` | Barbie `read data.bin` | Barbie 在 Ken 釋放前 `ACQUIRED`，此時 `readers=2`。 |
| 讀＋寫 | Ken `read data.bin` | Alice `write data.bin o` | Alice `WAITING` → Ken `RELEASED` → Alice `ACQUIRED`。 |
| 寫＋讀 | Alice `write data.bin o` | Bob `read data.bin` | Bob `WAITING` → Alice `RELEASED` → Bob `ACQUIRED`。 |
| 寫＋寫 | Alice `write data.bin o` | Bob `write data.bin a` | Bob `WAITING` → Alice `RELEASED` → Bob `ACQUIRED`。 |

最後等 Bob 的 `OK Write complete`，回到 **Ken 分頁**輸入 `ls`。預期 `data.bin` 為 **20,971,520 bytes（20 MiB）**，也就是 Alice 覆蓋的 10 MiB 加上 Bob 附加的 10 MiB。互斥由事件順序驗證，檔案大小則用來確認附加結果。

跟 TA 說：「同一個檔案有自己的讀寫鎖。兩個 Reader 可以一起持鎖，Writer 則要獨占。Demo 模式放慢傳輸，讓等待和持鎖區間能在日誌中看清楚。」

如果第一個操作已完成才送第二個指令，這輪可能只看到接續操作。重做該列並更快切換視窗。若要重做整套同步，先用 Ken `write data.bin o` 將 Server 檔案恢復成 10 MiB，或直接從第 2 節另開一輪。

## 6. TA 問程式碼時看這裡

| 檔案與函式 | 一句話講法 |
|---|---|
| `server.c` 的 `main()`、`session()` | 用 C TCP Socket 接受連線，每個 Client 由獨立 thread 處理。 |
| `server.c` 的 `create_file()`、`read_file()`、`write_file()` | Server 實際建立、讀取和寫入共用目錄裡的檔案。寫入完整後才提交。 |
| `capability.c` 的 `capability_update()`、`capability_check()` | 前者更新每位使用者的權限清單，後者查詢操作要求的讀或寫權限。 |
| `synchronization.c` 的 `file_lock_acquire()`、`file_lock_release()` | mutex、condition variable 和排隊號碼共同控制讀寫鎖。 |
| `server.c` 的 `authorize()` | 取得鎖後重查權限，處理 Client 等待時 Owner 變更權限的情況。 |

結束時，各 Client 輸入 `exit`，Server 分頁按 `Ctrl+C`。完整的這次展示輸出可回到 Demo 目錄查看 `server-demo.log`。正式展示前可在專案目錄跑 `make test` 做自動驗收，現場用上面的步驟展示實際行為。
