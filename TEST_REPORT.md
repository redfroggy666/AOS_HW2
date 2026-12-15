# Acceptance Testing — 實際驗收報告

- 執行時間：2026-12-12T11:05:56+0800
- 平台：macOS-27.2-arm64-arm-64bit-Mach-O
- 編譯器：Apple clang version 21.0.0 (clang-2100.1.1.101)
- 執行方式：`make test`，會重新執行 `make clean` 與 `make`，再啟動真實 C Server / C Client / TCP 協定測試連線。
- **Passed / Total：61 / 61；FAIL：0**
- B01 編譯結果與輸出、每個 case 的起迄時間、結構化證據及完整鎖事件都保存至 [test_results.json](tests/test_results.json)。

| Test Case | Expected | Actual | PASS/FAIL |
|---|---|---|---|
| B01 clean build | make clean && make 成功，無編譯錯誤或警告 | Apple clang version 21.0.0 (clang-2100.1.1.101)；make clean / make 均 exit=0，無 error/warning | PASS |
| P01 六個使用者同時連線 | 六名使用者成功登入並可操作 | 六條協定連線及六個真正 C Client 同時保持開啟，username/group 均正確 | PASS |
| P02 建立真正 per-user Capability Lists | Owner rw、同群 r-、其他 Empty | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P03 Owner read/write | Owner 可完整上傳下載 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P04 Group read | 同群可讀 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P05 拒絕未授權 Group write | 缺少 WRITE capability，不傳資料 | ERR No WRITE capability | PASS |
| P06 拒絕 Others read/write | 無 capability 拒絕讀寫 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P07 Group write | 權限改變後同群可寫 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P08 Others read/write | 其他群組可讀寫 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P09 Overwrite | 完整取代、不殘留舊尾端 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P10 Append | 精確串接二進位資料 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P11 changemode 立即撤銷及移除 entry | Before/After 正確，之後操作拒絕 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P12 非 Owner changemode | 只有 Owner 可變更 | ERR Only owner may change mode | PASS |
| P13 非法權限格式 | create/changemode 均拒絕 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P14 不存在檔案 | read/write/changemode 拒絕 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P15 重複建立 | 不覆寫現有檔案 | ERR File already exists | PASS |
| P16 0-byte transfer | 空檔建立、讀、覆寫與附加正確 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P17 10 MiB binary / SHA-256 | 上傳、server 檔案、下載雜湊一致 | 10 MiB = 10485760 bytes；SHA-256=aecf3c2ab8aca74852bca07b54136cecb3fdafdc35540068ed952c0b89538e0d | PASS |
| P18 未知使用者 | 拒絕登入 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P19 Path traversal / illegal filename | 拒絕目錄、過長名稱與 shell 字元 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P20 無效指令與過長／NUL 輸入 | 拒絕並維持其他連線正常 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P21 TCP fragmentation / coalescing | 逐 byte 指令、分塊 binary、合併指令邊界正確 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P22 metadata / ls | Owner/Group/Mode/Size/Times 正確 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P23 真正 C Client 與每人獨立下載目錄 | C CLI 上下傳、輔助指令、不同使用者目錄正確 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P24 Server symlink rejection | 不透過符號連結覆寫外部檔案 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P25 Incomplete overwrite/append / COMMIT | 原始檔完整、暫存清除、鎖釋放 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P26 Owner 亦依 Capability 授權 | write-only、無權限、read-only 不互相混淆，Owner 可恢復 mode | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| S01 Read + Read overlap | 兩 Reader 同時持鎖，readers=2 | 第二個 READ ACQUIRED 時 readers=2，兩個 ACK 前都沒有 RELEASED | PASS |
| S02 Read + Write blocking | Writer 等待所有 Reader | Writer WAITING；兩名 Reader RELEASED 之後才 ACQUIRED | PASS |
| S03 Write + Read blocking | Reader 等待 Writer 完整上傳 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| S04 Write + Write exclusion | Writer 不重疊且 append 結果 AB | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| S05 Different files concurrent | 不同檔案可並行 | A 的 WRITE 鎖仍持有時，B 已 ACQUIRED 並完成 READ/RELEASED | PASS |
| S06 Client disconnect lock cleanup | 讀取/上傳失敗皆釋鎖 | 未 ACK Reader 斷線後 Writer 取得鎖；未上傳 Writer 斷線後原檔可讀 | PASS |
| S07 Concurrent changemode / recheck | 正在讀取可完成；等待操作重新授權後拒絕 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| S08 FIFO prevents writer starvation | 後到 Reader 不越過已排隊 Writer | 後到 Reader 無法插隊；Writer 先完成，再允許 Reader | PASS |
| S09 Demo mode / 10 MiB | 4096-byte chunk、5ms 延遲、進度、完整傳輸 | Demo 真實 10 MiB 上傳耗時 15.863s；下載 bytes/SHA-256 一致；具有 chunk 進度及鎖事件 | PASS |
| S11 TCP RST during active send | 傳輸中斷釋鎖；SIGPIPE 不終止 Server，後續 Writer 成功 | 符合預期；已由實際 TCP／檔案／事件斷言驗證 | PASS |
| P27 Interactive CLI idle connection | CLI 閒置超過 30 秒仍保持連線，傳輸 timeout 不影響提示列 | 登入後閒置 35.775s，仍可執行 whoami | PASS |
| A01 Owner permissions -- | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Owner --: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A02 Owner permissions r- | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Owner r-: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A03 Owner permissions -w | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Owner -w: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A04 Owner permissions rw | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Owner rw: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A05 Group permissions -- | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Group --: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A06 Group permissions r- | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Group r-: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A07 Group permissions -w | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Group -w: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A08 Group permissions rw | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Group rw: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A09 Others permissions -- | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Others --: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A10 Others permissions r- | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Others r-: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A11 Others permissions -w | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Others -w: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A12 Others permissions rw | 依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability | Others rw: READ/WRITE 回應、Capability snapshot 與查詢日誌一致 | PASS |
| A13 Capability entries lifecycle | 新增、更新、撤銷、再次新增且讀寫授權立即改變 | entries 依序：移除 → 新增 r- → 更新 rw → 更新 -w → 移除 → 再新增 r-；每步讀寫結果正確 | PASS |
| L01 10 MiB Read + Read | 兩個完整 10 MiB 讀取重疊，Active Readers=2，SHA-256 一致 | 兩條尚未收完的 10 MiB READ 同時持鎖，readers=2；並行接收後兩份 SHA-256 一致 | PASS |
| L02 10 MiB Read + Write | 兩 Reader 完整傳輸／ACK 後才允許 10 MiB Writer | Writer 等兩個 10 MiB Readers 釋放後才收到 READY；10 MiB 覆寫與下載 SHA-256 正確 | PASS |
| L03 10 MiB Write + Read | Reader 不能觀察未完成上傳，完整內容雜湊正確 | Reader 等 10 MiB Writer commit/釋鎖後，才取得完整新版 10 MiB 資料，SHA-256 正確 | PASS |
| L04 10 MiB Write + Write | 兩個 Writer 不重疊，附加後 20 MiB SHA-256 正確 | 兩個 10 MiB Writer 無重疊，Overwrite 後 Append 得到精確 20 MiB；Server/下載雜湊一致 | PASS |
| L05 10 MiB Different files | 不同檔案的讀寫同時持鎖，B 完成不需等待 A | A 的 10 MiB 上傳尚未完成時，B 的完整 10 MiB READ 已完成；兩檔 SHA-256 正確 | PASS |
| L06 10 MiB mid-read disconnect | 傳輸中斷不崩潰，不留下永久 READ lock | 10 MiB READ 僅收 64 KiB 即 TCP RST；後續 10 MiB Writer 成功、Server 存活、鎖釋放 | PASS |
| L07 10 MiB mid-write disconnect | Overwrite 與 Append 中斷皆保留原始 10 MiB，並釋鎖 | Overwrite/Append 各宣告 10 MiB，只送 64 KiB 後斷線；Reader 都恢復、原檔 SHA-256 不變、無暫存殘留 | PASS |
| L08 10 MiB concurrent changemode | 等待 Reader 重新查 Capability；已開始 Writer 保持一致 | 進行中的 10 MiB Writer 可完成；等待 Reader recheck 後被拒絕，不開始內容傳輸 | PASS |
| S10 全事件鎖狀態 invariant audit | 無 Reader/Writer 或 Writer/Writer 重疊，最終無殘留鎖 | 重播 236 個 ACQUIRED/RELEASED 事件，readers/writer 狀態均一致且最終歸零 | PASS |
| I01 project data isolation | 原有 server_files/client_files 完全不變 | 原有 24 個目錄／檔案／連結項目完全相同；檔案 SHA-256 未改變 | PASS |

## 五種至少 10 MB 同步驗收

- L01–L05 每個初始檔與成功 Writer payload 均為 **10 MiB = 10,485,760 bytes**。L04 最後檔案為 20 MiB。
- 這五項在 Normal Mode 執行，沒有 Server 人工延遲。Client 先讀／寫 64 KiB，再等待真實鎖事件才繼續傳輸；不是用 sleep 模擬互斥。
- L01 在兩條連線都尚有未收完內容時檢查 readers=2，然後以兩個 threads 完成 10 MiB 接收與 SHA-256。
- L02 等兩個 Readers 都釋放後才允許 Writer。L03/L04 驗證 Writer 完成與釋放先於等待者取得鎖。L05 在 A 未完成上傳時完成 B 的 10 MiB 下載。
- 每項的 ordered_events 保留真實 timestamp_ns，並與原始日誌順序共同核對；不是僅以耗時推論。
- L06/L07 驗證 10 MiB 傳輸僅完成 64 KiB 時斷線的鎖清理與原檔保護。L08 驗證等待 Reader 被撤銷權限，S07 涵蓋等待 Writer。

## Capability 授權證據

- A01–A12 對 Owner / Group / Others 分別測試 --、r-、-w、rw，合計 24 次真實 READ/WRITE 授權結果，並核對六人列表快照與 initial query 日誌。
- A13 依序移除、新增 r-、更新 rw、更新 -w、撤銷、再新增；每次實際測試讀寫。Owner 無讀寫權限時仍可 changemode。
- 原始碼核對：server.c 的 authorize 在初查與取得 file lock 後呼叫 capability_check；capability.c 的該函式查詢 users[u].entries。此結論同時依據程式路徑與上述實測，並非只憑原始碼判定通過。

## 原始證據

- [合併 Server log](tests/server_test.log)；各段保留原始時間戳記，標示 normal/demo/acceptance Server，跨 Server 不以合併檔順序比較時間。
- [結構化結果與事件](tests/test_results.json)、[clean build log](tests/artifacts/build.log)、[C Client output](tests/artifacts/c_client.log)。
- JSON 內每個 event 的 server/log_line 對應 [各 Server 原始紀錄](tests/artifacts/)。
- S10 重播所有 Server ACQUIRED/RELEASED，逐步核對 readers/writer 互斥、計數與最終歸零。
- I01 比對原有 server_files/client_files 目錄、檔案 SHA-256 與符號連結，確認測試沒有覆蓋使用者資料。

## 失敗原因與修復內容

- 本次完整執行無失敗項目。
- 驗收前發現的測試缺口：舊同步案例主要為 128 KiB，缺少指定 JSON／合併日誌，編譯描述為寫死字串；已新增 L01–L08、完整權限矩陣、真實編譯結果與結構化事件輸出。
- 本次未修改 C 服務程式；測試工具及文件的修訂已經實際執行驗證。

## 尚未驗證與已知限制

- Linux/GCC、實體跨電腦網路、1 GiB 邊界、256 檔容量邊界、傳輸 timeout 實際到期尚未測試。
- 本次測試不能證明所有可能 thread schedules；未進行長時間壓力測試、斷電測試或外部程序竄改檔案測試。
- 系統只以 username 識別，無密碼/TLS；Capability/metadata 不跨重啟保存；無 fsync 崩潰復原、配額或連線限流。
- RELEASED 事件的 ticket 欄固定為 0，因此釋放配對使用 server/file/user/mode 與事件順序，不將其誤認為真正 ticket。
