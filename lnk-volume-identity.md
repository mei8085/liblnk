# liblnk 卷身份（Volume Identity）解析链路分析

> 分析对象：liblnk（Windows Shortcut/LNK 解析库）当前工作区源码
> 核心问题：**离线快捷方式中，两条卷标（volume label）字符串相同，并不意味着它们指向同一物理载体。** 卷标只是人可读的名称，真正承载“卷身份”的是一组来源不同、强度不同的证据。本文依据实际代码，梳理这些证据如何从二进制记录进入公开读取结果，以及在证据冲突或缺失时哪些结论仍然成立。

---

## 0. 结论速览

| 证据 | 二进制位置 | 公开读取接口 | 身份强度 | 是否唯一 |
|---|---|---|---|---|
| 卷标（ANSI / UTF-16 两份） | Volume information 内变长数据区 | `liblnk_file_get_utf8/utf16_volume_label[_size]` | 弱：用户可任意改名、可重复 | 否 |
| 驱动器类型（drive type） | Volume information 偏移 4，4 字节 | `liblnk_file_get_drive_type` | 弱：仅 7 类枚举，类别属性 | 否 |
| 驱动器序列号（drive serial number） | Volume information 偏移 8，4 字节 | `liblnk_file_get_drive_serial_number` | 中：格式化时生成的 32 位值，会被重新格式化改变 | 实践中近似、非保证唯一 |
| Droid 卷标识符（GUID） | Distributed link tracker 数据块（签名 `0xa0000003`）偏移 32/64 | `liblnk_distributed_link_tracking_data_block_get_droid_volume_identifier` / `..._birth_droid_volume_identifier`（另有已弃用的 `liblnk_file_get_droid_volume_identifier` 包装） | 强：NTFS `$Volume` 的 `$OBJECT_ID`，16 字节 GUID | 是（每卷一个对象 ID） |
| 机器标识符（NetBIOS 名） | 同一 tracker 数据块偏移 16，16 字节 | `..._get_utf8/utf16_machine_identifier` | 辅助：定位到机器，不区分同机多卷 | 否 |

**一句话判断准则**：卷标相同只能证明“名字相同”；判定同一载体应优先比对 Droid 卷标识符 GUID，其次比对（驱动器类型 + 序列号 + 卷标）的组合，任何单项（尤其卷标）都不足以定案。

---

## 1. 二进制记录 → 内部事实 → 公开结果：完整数据流

### 1.1 入口与门控

LNK 文件头的数据标志 `LIBLNK_DATA_FLAG_HAS_LOCATION_INFORMATION`（`0x00000002`，定义于 `liblnk/liblnk_definitions.h.in:71`）决定是否存在 LocationInformation 结构。`liblnk_file.c:1261-1302` 在该标志置位时创建并读取 `liblnk_location_information_t`。

Location information 自身的 location flags（`liblnk/lnk_location_information.h:34-81` 的二进制布局）中：

- `LIBLNK_LOCATION_FLAG_HAS_VOLUME_INFORMATION = 0x00000001`（本地卷路径）
- `LIBLNK_LOCATION_FLAG_HAS_NETWORK_SHARE_INFORMATION = 0x00000002`（网络共享路径）

卷信息的解析被双重门控（`liblnk/liblnk_location_information.c:392-393`）：

```c
if( ( ( location_information->flags & 0x00000001UL ) != 0 )
 && ( volume_information_offset > 0 ) )
```

注意网络共享型快捷方式走的是另一条分支（同文件 `:967` 起的 network share information），**不含 drive serial / volume label**；它的身份证据是共享名、设备名和（若存在）tracker 块。

### 1.2 卷信息二进制布局（`liblnk/lnk_volume_information.h:34-63`）

```
偏移  大小  字段
0     4    卷信息结构总大小（含本 4 字节）
4     4    驱动器类型 drive_type
8     4    驱动器序列号 drive_serial_number
12    4    （ANSI）卷标偏移 volume_label_offset，相对卷信息起点
16    4    Unicode 卷标偏移 unicode_volume_label_offset
            —— 仅当 volume_label_offset > 16 时该字段才存在
…     …    卷标数据区：ANSI 单字节串（0x00 终止）
…     …    Unicode 卷标：UTF-16LE 串（0x0000 终止）
```

格式文档 `documentation/Windows Shortcut File (LNK) format.asciidoc:312-334` 与此一致。

### 1.3 解析层保留了哪些事实（`liblnk_location_information_read_data`）

1. **drive_type / drive_serial_number 原样落库**（`liblnk_location_information.c:470-476`）：
   ```c
   byte_stream_copy_to_uint32_little_endian(
       ( (lnk_volume_information_t *) ... )->drive_type,
       location_information->drive_type );
   byte_stream_copy_to_uint32_little_endian(
       ...->drive_serial_number,
       location_information->drive_serial_number );
   ```
   库不校验枚举合法性、不解释序列号，逐字节小端拷贝。未知的 drive_type 值（如 7、0xffffffff）也会被保留，只在调试/展示层打印为 `_UNKNOWN_`（`liblnk/liblnk_debug.c:262-289`）。

2. **两份卷标分别扫描，但只保留一份。** 解析顺序很关键：
   - 先在 `:508-534` 判断 `volume_label_offset > 16`，若成立才读取第 16 字节处的 `unicode_volume_label_offset`；
   - `:535-579` 扫描 ANSI 串，仅计算长度 `value_size` 并让局部指针 `string_data` 指向它，**此时不拷贝**；
   - `:580-656` 若 `unicode_volume_label_offset > 0`，扫描 UTF-16 串，**拷贝进 `location_information->volume_label`**，置位内部标志 `LIBLNK_LOCATION_INFORMATION_STRING_FLAG_VOLUME_LABEL_IS_UNICODE`（`:655`）；
   - `:657-688` 的 `else if` 表明：**只有在 Unicode 偏移为 0 时，才回退拷贝 ANSI 串**。

   即内部结构 `liblnk_location_information_t`（`liblnk/liblnk_location_information.h:38-99`）中只有一个 `volume_label` + `volume_label_size` + 一个 `string_flags`。当两份标签同时存在时，ANSI 原文在解析完成后即被丢弃，没有任何字段保存它。

3. **偏移量、结构大小等全部是栈上局部变量**（`:183-199` 的 `volume_label_offset`、`unicode_volume_label_offset`、`location_information_value_size` 等），函数返回后不可得。

4. **异常容忍**：location information 头大小为 0 时不报错，而是置 `LIBLNK_IO_HANDLE_FLAG_IS_CORRUPTED` 并提前返回（`:276-281`）；越界偏移则 `goto on_error` 使整个 location information 读取失败（该状态最终可经公开接口 `liblnk_file_is_corrupted` 查到，见 `liblnk_file.c:2333` 与 `include/liblnk.h.in:285`）。

### 1.4 展示层如何把事实变成公开结果

公开 API 位于 `liblnk/liblnk_file.c`，内部实现位于 `liblnk_location_information.c`：

- **drive_type / serial**：`liblnk_file_get_drive_type`（`liblnk_file.c:3241`）与 `liblnk_file_get_drive_serial_number`（`:3328`）只判断 `location_information != NULL`，直接返回存储值，返回 1；结构不存在时返回 0（Python 绑定 `pylnk/pylnk_file.c:2284-2290, 2343-2349` 据此映射为 `None`）。
- **卷标**：四个 getter（`liblnk_file.c:3418, 3509, 3602, 3693`）转发到 `liblnk_location_information_get_utf8/utf16_volume_label[_size]`。内部 getter 先查 `HAS_VOLUME_INFORMATION` 标志，未置位直接返回 0（`liblnk_location_information.c:1998, 2084, 2160, 2246`）；再依据内部 `string_flags` 选择转换路径：
  - Unicode 路径：`libuna_*_from_utf16_stream`（小端）；
  - ANSI 路径：`libuna_*_from_byte_stream`，使用 IO 句柄上的 `ascii_codepage`（默认 `LIBLNK_CODEPAGE_WINDOWS_1252`，`liblnk/liblnk_io_handle.c:94,173`；可经公开接口 `liblnk_file_set_ascii_codepage` 修改，`include/liblnk.h.in:276`）。

  也就是说，公开结果永远是“规范化后的 Unicode 字符串”，调用方无法从返回值判断它在磁盘上原本是 UTF-16 还是按某代码页编码的单字节串。
- **lnkinfo 工具**（`lnktools/info_handle.c:1095-1295`）再做一层展示选择：drive type 数值经 switch 翻译成 `Fixed`/`Removable`/… 文本（未知值显示 `Unknown`），serial 以 `0x%08x` 十六进制输出，volume label 仅在 `liblnk_file_link_refers_to_file` 为真且取到非空串时才打印 `Volume label` 行。tracker 块中的 Droid 卷标识符在 `:2823-2912` 以 GUID 形式打印。

### 1.5 另一套独立的强身份：Distributed Link Tracker 块

Tracker 数据块（二进制布局见 `liblnk/lnk_data_blocks.h:68-116`，签名 `0xa0000003`，固定 96 字节）携带：

- 偏移 16：机器标识符（16 字节 ASCII 区）；
- 偏移 32：**Droid volume identifier**（GUID）；
- 偏移 48：Droid file identifier（GUID）；
- 偏移 64/80：Birth droid volume/file identifier（记录“出生”载体，跨卷移动后仍保留原值）。

文档明确（`format.asciidoc:668-674`）：Droid 卷标识符对应 NTFS `$Volume` 元数据文件的 `$OBJECT_ID` 属性；其最低有效位还承载“跨卷移动标志”。这是库能暴露的、与文件系统对象绑定的最强卷身份证据，且 birth/current 两个 GUID 的差异本身就能揭示文件曾跨卷移动。

---

## 2. 卷标双编码、类型与序列号共同构成的归属证据

### 2.1 两份卷标不是“两个身份”，而是同一字段的两代编码

[MS-SHLLINK] 形态演进：早期（卷信息头 16 字节）只有 ANSI 卷标；Windows 2000 以后引入 Unicode 偏移字段，两份标签可共存。liblnk 的处理是**确定性的单一选择**而非合并（见 1.3 第 2 点）：Unicode 偏移非零就以 UTF-16 版本为准，ANSI 版本被静默忽略。因此：

- 两份标签在正常文件中语义应相同，只是编码不同；但库**不做一致性校验**——若有人构造 ANSI 为 `OLD`、UTF-16 为 `NEW` 的样本，公开接口只会给出 `NEW`，冲突在解析层被掩盖。
- 比较两个 LNK 的卷标时，实际比较的是“各自被选中的那一份经规范化后的 Unicode 值”。相同的输出不代表原始字节相同，也不代表载体相同。

### 2.2 三类证据的归属含义与冲突矩阵

| 情形 | 能成立的结论 | 不能成立的结论 |
|---|---|---|
| 卷标相同，类型+序列号不同 | 仅同名（重命名/镜像/批量装机的默认名）；**载体不同的强信号** | 同一载体 |
| 卷标不同，类型+序列号相同 | 同一卷被改名，或两台机器恰好同序列号（概率低但非零，尤其镜像克隆环境） | 不能仅凭卷标不同判为不同载体 |
| 卷标相同，类型+序列号也相同 | 同一载体的有力旁证；但序列号仅 32 位且重新格式化会改变，克隆磁盘可完全复制 | 仍非密码学意义的同一证明 |
| Droid 卷 GUID 相同 | 同一 NTFS 卷对象的最强证据（含跨卷移动位语义） | —— |
| current droid 与 birth droid 不同 | 文件曾在不同卷间移动；birth 指向原始载体 | 不能用 current GUID 反推原始载体 |
| drive_type 冲突（如一个 Fixed 一个 Removable） | 至少一条记录的元数据被改写或介质形态变化 | 卷标相同无补救效力 |
| 卷标缺失（偏移 0 或空串），但序列号存在 | 类型+序列号的组合证据不受影响，仍可做载体比对 | 不能做名称层面的人工核对 |
| 整个卷信息块缺失（网络共享或标志未置位） | 卷身份问题不适用；应转向 tracker 块/共享名证据 | 不能从 drive_type=0 推断“未知物理盘”——0 可能只是结构不存在的零值 |
| location information 损坏（`is_corrupted` 为真） | 只能信 tracker 块等独立数据区；公开 getter 可能返回 0/零值 | 不能把零值当成真实采集到的序列号 0 |

两个需要特别注意的“零值歧义”：

1. `get_drive_type` / `get_drive_serial_number` 不检查 `HAS_VOLUME_INFORMATION` 标志，只检查结构指针（`liblnk_file.c:3300-3305, 3387-3392`）。结构被分配但卷分支未执行时，值保持 `calloc` 零值，调用方拿到返回 1 + 值 0，无法区分“磁盘上真写了 0”与“分支没跑”。
2. drive_type 的枚举 0 是 `LIBLNK_DRIVE_TYPE_UNKNOWN`（公开枚举，`include/liblnk/definitions.h.in:104-113`），lnkinfo 还把它文本化为 `Not set`（`info_handle.c:1119-1123`）。“未设置/未知”与“可移动/固定”不在同一证据层级，比对时应显式处理。

### 2.3 证据强度排序（离线取证视角）

1. **Droid volume identifier GUID（current 与 birth 分开看）**——文件系统对象 ID，唯一且稳定，跨卷移动可识别；
2. **drive serial number + drive type 组合**——同一机器、同一时期内区分卷的实用键，但受重新格式化、整盘克隆影响；
3. **volume label（规范化后）**——纯展示性名称，只能作为辅助佐证和人工排查线索，无独立证明力。

---

## 3. 解析层事实 vs 展示层选择：公开结果的信息损耗

### 3.1 分层边界

| 层 | 代码位置 | 职责 |
|---|---|---|
| 二进制布局层 | `liblnk/lnk_*.h`（`lnk_location_information.h`、`lnk_volume_information.h`、`lnk_data_blocks.h`） | 字节级结构定义，不含逻辑 |
| 解析层（保留事实） | `liblnk_location_information.c`、`liblnk_distributed_link_tracking_*.c` | 边界校验、小端读取、字符串扫描与选择，写入内部结构 |
| 内部模型 | `liblnk_location_information.h` 的 `liblnk_location_information_t` | 仅存 `flags/drive_type/drive_serial_number/string_flags/单个 volume_label(+size)` 等 |
| 公开 API 层 | `liblnk_file.c` + `include/liblnk.h.in` | 加锁、空值转返回码、编码转换入口 |
| 展示/绑定层 | `lnktools/info_handle.c`、`pylnk/pylnk_file.c` | 枚举翻译、十六进制格式化、`None` 映射、条件打印 |

### 3.2 经公开读取结果**已无法反推**的信息

以下事实在解析层短暂存在于栈上或被主动丢弃，公开接口（含 Python 绑定、lnkinfo 输出）均不可恢复：

1. **被舍弃的那一份卷标原文**：Unicode 偏移非零时，ANSI 卷标的原始字节与长度不入库（`liblnk_location_information.c:657` 的 `else if` 不执行）。反之，只有 ANSI 时，磁盘上本就没有 Unicode 版本——这两种情形对公开调用方看起来都是“一个字符串”，无法区分。
2. **卷标的原始编码形态与代码页**：`string_flags` 中的 `VOLUME_LABEL_IS_UNICODE`（内部枚举 `liblnk_definitions.h.in:169`）**不在公开头文件中导出**；ANSI 标签经哪个代码页解码取决于运行期 `ascii_codepage` 设置而非记录本身，解码后的 Unicode 串无法还原原始字节。
3. **两个偏移量与卷信息结构大小**：`volume_label_offset`、`unicode_volume_label_offset`、卷信息 `size`、location header size（28/32/36）都是局部变量，不进入内部结构。
4. **ANSI 与 Unicode 两份标签是否一致**：库不比对，冲突被选择逻辑掩盖（见 2.1）。
5. **零值的来源歧义**：标志未置位的零值与真实写入的 0 在 `get_drive_type/get_drive_serial_number` 返回值中同形（见 2.2）。可靠的区分手段只有改用 `liblnk_file_is_corrupted` 与 tracker 块等旁证，公开卷 API 自身不提供。
6. **卷标为空与卷标缺失不可区分**：空 UTF-16 串（仅终止符，分配 2 字节）与无卷标分支，在 getter 上都表现为“取不到有效串”（Python 侧统一为 `None`，`pylnk_file.c:2403-2410`）。

### 3.3 归并两份快捷方式时必须保留的身份区别

若要把多个 LNK 的记录归并（去重、同源聚类、取证时间线），建议以如下键模型保存**每条 LNK 各自的**身份元组，而不是只存一个卷标字符串：

```
身份元组 = {
  droid_volume_guid,          # 最强键；current 与 birth 分别保存
  birth_droid_volume_guid,    # 跨卷移动判定
  machine_identifier,         # tracker 块中的机器名
  drive_serial_number,        # 32 位原值，区分“未采集(None)”与“真实 0”
  drive_type,                 # 保留原始数值，枚举翻译只用于展示
  volume_label_normalized,    # 仅作弱佐证，禁止单独作为归并键
  has_volume_information_flag,# 记录分支是否真的执行，消解零值歧义
  is_corrupted                # 损坏标记，损坏记录不参与自动归并
}
```

具体规则：

1. **归并键的优先级**：Droid GUID 相等 → 同卷；GUID 不等但 birth GUID 相等 → 同源、已迁移；无 tracker 块时退化为 `(drive_type, drive_serial_number)` 组合键，卷标仅作置信度加权。
2. **卷标相同永远不触发自动合并**，只允许在其余键也相容时提升置信度；卷标不同但强键相同应判为同卷改名，保留两个标签作为历史名称而非拆成两条卷身份。
3. **保留“未知/缺失”状态**：序列化方案中用三态（有值/显式零/缺失）承载 serial 与 type，避免把结构缺失误写成数值 0。
4. **ANSI/Unicode 出处留痕**：若归并发生在自己的解析管道中，应在 liblnk 之外（如直接读字节或加调试输出 `HAVE_DEBUG_OUTPUT`，见 `liblnk_location_information.c:482-533, 562-624`）另行捕获双标签与偏移；一旦只经过公开 API，这些信息就永久丢失，无法后补。
5. **网络型与本地型不可按卷字段强归并**：网络共享快捷方式没有卷信息分支，其身份域是“共享名 + 设备名 + tracker GUID”，与本地卷的序列号空间互不相关。

---

## 4. 关键代码索引

| 主题 | 位置 |
|---|---|
| 卷信息二进制布局 | `liblnk/lnk_volume_information.h:34-63` |
| Location information 二进制布局 | `liblnk/lnk_location_information.h:34-81` |
| Tracker 块二进制布局（Droid GUID） | `liblnk/lnk_data_blocks.h:68-116` |
| 卷分支门控（标志 + 偏移） | `liblnk/liblnk_location_information.c:392-393` |
| drive_type / serial 原样读取 | `liblnk/liblnk_location_information.c:470-476` |
| Unicode 偏移存在条件（>16） | `liblnk/liblnk_location_information.c:508-534` |
| ANSI 扫描（不拷贝） | `liblnk/liblnk_location_information.c:535-579` |
| Unicode 拷贝 + 标志置位 | `liblnk/liblnk_location_information.c:580-656` |
| ANSI 回退拷贝（else if） | `liblnk/liblnk_location_information.c:657-688` |
| 内部身份结构定义 | `liblnk/liblnk_location_information.h:38-99` |
| 卷标 getter 的标志/编码分支 | `liblnk/liblnk_location_information.c:1998-2019, 2084-2109` |
| 公开 drive_type / serial API | `liblnk/liblnk_file.c:3241-3409` |
| 公开卷标 API | `liblnk/liblnk_file.c:3418-3760` |
| 损坏标志与公开查询 | `liblnk/liblnk_location_information.c:276-281`；`liblnk/liblnk_file.c:2333`；`include/liblnk.h.in:285` |
| 默认 ANSI 代码页（1252） | `liblnk/liblnk_io_handle.c:94,173` |
| 内部字符串标志（不公开导出） | `liblnk/liblnk_definitions.h.in:166-172` |
| 公开驱动器类型枚举 | `include/liblnk/definitions.h.in:104-113` |
| lnkinfo 展示层输出 | `lnktools/info_handle.c:1095-1295, 2823-2912` |
| Python 绑定的 None 映射 | `pylnk/pylnk_file.c:2241-2465` |
| 格式规范（卷信息/Droid 语义） | `documentation/Windows Shortcut File (LNK) format.asciidoc:312-350, 641-674` |
