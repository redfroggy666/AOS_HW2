# TA Acceptance Demo — 隔離工作目錄

以下操作使用實際 C CLI。所有展示資料均放在新的暫存目錄，不改寫專案原有的 server_files/client_files。Server metadata/Capability 不跨重啟保存，因此每次 Demo 都重新建立一個隔離目錄。

## 1. 編譯與完整自動驗收

Terminal 1 在專案根目錄執行：

```sh
cd /Users/williamhuang/Desktop/AOS_HW2
make clean && make
make test
```

`make test` 會重新 clean build，再啟動隔離 Server、六個 C Client 與協定測試連線；每項印出 PASS/FAIL。最終實際結果見 [TEST_REPORT.md](TEST_REPORT.md)。五種大檔同步案例 L01–L05 全部使用 10 MiB，並以真實事件及 SHA-256 驗證。

產生的驗收證據：

- [tests/test_results.json](tests/test_results.json)：Expected/Actual/Status、時間、各項 SHA-256、完整鎖事件及其原始 log 行號。
- [tests/server_test.log](tests/server_test.log)：normal/demo/acceptance 三個 Server 的原始紀錄，保留時間戳記。
- [tests/artifacts/build.log](tests/artifacts/build.log)：實際 clean build 輸出。
- [tests/artifacts/c_client.log](tests/artifacts/c_client.log)：實際 C Client 操作輸出。

## 2. 建立可重複的人工展示環境

Terminal 1：

```sh
PROJECT="$PWD"
DEMO_ROOT="$(mktemp -d /tmp/aos-hw2-demo.XXXXXX)"
cp "$PROJECT/server" "$PROJECT/client" "$DEMO_ROOT/"
mkdir -p "$DEMO_ROOT/tests"
cp "$PROJECT/tests/generate_test_files.sh" "$DEMO_ROOT/tests/"
cd "$DEMO_ROOT"
sh tests/generate_test_files.sh
printf '其他 Terminal 請先 cd %s\n' "$DEMO_ROOT"
./server 8080 --demo | tee server-demo.log
```

記下印出的完整暫存目錄。其餘六個 Terminal 先 `cd` 到該目錄，再依表啟動。若 port 已被其他程式占用，可改用另一個 port；所有 Client 要使用相同 port。

| Terminal | Shell command |
|---|---|
| 2 | `./client 127.0.0.1 8080 Ken` |
| 3 | `./client 127.0.0.1 8080 Barbie` |
| 4 | `./client 127.0.0.1 8080 Alice` |
| 5 | `./client 127.0.0.1 8080 Bob` |
| 6 | `./client 127.0.0.1 8080 David` |
| 7 | `./client 127.0.0.1 8080 Carol` |

每個 Client 輸入 `whoami`，確認六個登入同時存在；Ken/Barbie/Alice 為 AOS-students，Bob/David/Carol 為 CSE-students。群組由 Server 決定。Client 只有 username 識別，並非密碼驗證。

展示檔包含每人自己的 note.txt、empty.bin 與 10 MiB data.bin。Demo 以 4096-byte chunk 傳輸，每塊加入約 5ms 延遲；實際 10 MiB 單向通常需約 13–16 秒。所有互斥效果來自真實 per-file lock。

## 3. create/read/overwrite/append 與 Capability

Ken CLI：

```text
create note.txt rwr---
write note.txt o
read note.txt
ls
```

新目錄中預期 CREATE 快照（每行前有實際時間戳記）：

```text
[CAPABILITY][CREATE] Ken: note.txt:rw
[CAPABILITY][CREATE] Barbie: note.txt:r-
[CAPABILITY][CREATE] Alice: note.txt:r-
[CAPABILITY][CREATE] Bob: Empty
[CAPABILITY][CREATE] David: Empty
[CAPABILITY][CREATE] Carol: Empty
```

Barbie：`read note.txt` 成功，`write note.txt o` 拒絕。Bob：`read note.txt`、`write note.txt o` 均拒絕，Server 顯示 No READ/WRITE capability。

Ken 依次修改權限，每一步等待完成後再由指定 Client 操作：

| Ken 指令 | 其他 Client 操作與預期 |
|---|---|
| `changemode note.txt rwrw--` | Barbie `write note.txt o` 成功；entry 從 r- 更新為 rw |
| `changemode note.txt rwrwrw` | Bob `write note.txt o`、`read note.txt` 成功；新增 Others entries |
| `changemode note.txt rw-w--` | Barbie `write note.txt o` 成功、`read note.txt` 拒絕；entry 為 -w |
| `changemode note.txt rw----` | Barbie 讀寫都拒絕；其 note.txt entry 被移除 |
| `changemode note.txt rwr---` | Barbie 再次可讀；entry 重新新增 |

每次 mode 變更，觀察 BEFORE/AFTER。Barbie 執行 `changemode note.txt rwrwrw` 應收到 Only owner may change mode。

Ken 再執行：

```text
write note.txt o
write note.txt a
read note.txt
create empty.bin rw----
write empty.bin o
read empty.bin
create note.txt rwr---
create bad.txt rwx---
read missing.txt
create ../escape rw----
nonsense
```

Overwrite、Append、空檔成功；最後五項分別拒絕重複建立、非法權限、不存在檔案、Path Traversal、非法指令。CLI 的 `write FILE o/a` 不需輸入 SIZE，C Client 會自動取得本地大小；測試工具的 wire protocol 才是 `write FILE o/a SIZE`。

## 4. Read + Read：兩個 10 MiB Reader 重疊

Ken 建立與上傳，等待 Write complete：

```text
create data.bin rwrwrw
write data.bin o
```

Ken 輸入 `read data.bin` 後，Barbie 立即輸入 `read data.bin`。Server 應顯示下列偏序（省略 timestamp、ticket 及快照）：

```text
[LOCK] ACQUIRED file=data.bin user=Ken mode=READ ... readers=1 writer=none
[LOCK] ACQUIRED file=data.bin user=Barbie mode=READ ... readers=2 writer=none
...
[LOCK] RELEASED file=data.bin user=Ken mode=READ ...
[LOCK] RELEASED file=data.bin user=Barbie mode=READ ... readers=0 writer=none
```

兩個 Reader 的釋放次序可能相反，這是正常排程差異；第二個 ACQUIRED 發生在第一個 RELEASED 之前才是重疊證據。若人工操作太慢，重試；自動驗收 L01 會在兩條 10 MiB 資料流尚未接收完時核對 readers=2。

## 5. Read + Write：Writer 等全部 Reader

Ken 與 Barbie 接連 `read data.bin`，兩者傳輸中 Alice 輸入 `write data.bin o`。預期：

```text
[LOCK] ACQUIRED file=data.bin user=Ken mode=READ ...
[LOCK] ACQUIRED file=data.bin user=Barbie mode=READ ... readers=2 writer=none
[LOCK] WAITING file=data.bin user=Alice mode=WRITE ...
[LOCK] RELEASED file=data.bin user=Ken mode=READ ...
[LOCK] RELEASED file=data.bin user=Barbie mode=READ ... readers=0 writer=none
[LOCK] ACQUIRED file=data.bin user=Alice mode=WRITE ... readers=0 writer=Alice
```

Writer 必須等兩個 Readers 都完成與 ACK。Alice 在 READY 前不會開始傳送內容。此情境由自動驗收 L02 以兩個 10 MiB Reads 與一個 10 MiB Write 驗證。

## 6. Write + Read：Reader 等 Writer

前項全部完成後，Alice `write data.bin o`；上傳中 Bob `read data.bin`。核對：

```text
Alice ACQUIRED WRITE
Bob WAITING READ
Alice RELEASED WRITE
Bob ACQUIRED READ
Bob RELEASED READ
```

Writer 存在時 readers=0。Bob 只能看到已完整 commit 的 10 MiB 檔案。自動驗收 L03 另外比較完整 SHA-256。

## 7. Write + Write：兩個 Writer 不重疊

Alice `write data.bin o`，傳輸中 Bob `write data.bin a`。Bob 先 WAITING，Alice RELEASED 後才 ACQUIRED。兩人本地檔各 10 MiB，最後 `ls` 應顯示 data.bin 為 20 MiB。

自動驗收 L04 使用內容不同的兩個 10 MiB payload，並核對最終 20 MiB 的 Server/下載 SHA-256。進下一項之前，Ken `write data.bin o` 將 Server 內容恢復為原本 10 MiB，等待完成。

## 8. 不同檔案可同時操作

額外開 Shell，先 cd 至相同暫存目錄：

```sh
cp client_files/Ken/data.bin client_files/Ken/other.bin
```

Ken CLI：

```text
create other.bin rwrwrw
write other.bin o
```

完成後，Alice `write data.bin o`；上傳中 Barbie `read other.bin`。other.bin 必須能在 data.bin 的 WRITE 持鎖期間 ACQUIRED READ，兩檔進度可交錯。

單靠兩個 CLI 同時顯示不代表並行。自動驗收 L05 刻意保持 A 的 10 MiB 上傳未完成，先完成 B 的整個 10 MiB 下載，然後才完成 A，直接驗證沒有 global transfer lock。

## 9. 中途斷線、Concurrent changemode 與公平性

- Alice `write data.bin o` 上傳中按 Ctrl-C。Server 應顯示 WRITE FAILED 與 RELEASED；Ken 可重新讀取原檔。重開 Alice Client 後也可用 `write data.bin a` 重試斷線。自動驗收 L07 對兩者宣告 10 MiB、只送 64 KiB 即斷線，核對原檔 SHA-256 與暫存清除。
- Bob `read data.bin` 下載中按 Ctrl-C；Server 釋放 READ lock，其他 Client 仍可讀寫。L06 以真實 TCP RST 在下載 64 KiB 後中斷 10 MiB 傳輸，驗證後續 Writer 能完成。
- Ken 先 `changemode data.bin rwrwrw`。Barbie 開始讀取，Alice WRITE 排隊後，Ken `changemode data.bin rw----`。Barbie 已開始的傳輸可以完成；Alice 取得鎖後 recheck 被拒絕，沒有內容上傳。S07 實測此等待 Writer 情境，L08 則以 10 MiB Writer＋等待 Reader 測試另一個方向。
- 公平性：Ken 正在 READ，先讓 Alice WRITE 排隊，再讓 Carol READ 排隊；Carol 不得越過 Alice。S08 以真實 WAITING/ACQUIRED 順序驗證。

## 10. SHA-256、Normal Mode 與結束

先確保無 Writer 修改 data.bin，再讓 Ken、Barbie 都完成 `read data.bin`。暫存工作目錄的 Shell：

```sh
# macOS
shasum -a 256 server_files/data.bin client_files/Ken/data.bin client_files/Barbie/data.bin
# Linux 使用 sha256sum 代替 shasum -a 256
```

三者雜湊應相同。各 Client 輸入 `help`、`exit`，Server Terminal 按 Ctrl-C 結束。

Normal Mode 使用 `./server 8080`，沒有人工延遲。重啟前請建立另一個新的隔離 Demo 目錄，因為 metadata 不持久化。跨電腦連線可使用 Server IPv4 位址替代 localhost，但本次自動驗收僅驗證本機真實 TCP；不將跨機網路列為已通過。
