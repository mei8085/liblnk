# liblnk 目标时间快照与快捷方式自身时间的证据关系分析

> 分析对象：liblnk（Windows Shortcut/LNK 解析库）当前工作区源码
> 核心问题：**快捷方式（.lnk）文件头中保存的目标创建/访问/修改时间，与磁盘上 .lnk 文件自身的时间戳，是两类不同对象的时间。二者可以放进同一条调查时间线，但不能当作同一事件的两个侧面。** 本文依据实际读取与展示代码，说明三组值（目标时间、目标大小、目标属性）如何从二进制进入公开结果、原始值如何变成可读字符串，以及“未记载/无法解释”的值如何破坏排序与关联。最后把“目标记录陈旧或与当前文件不一致”拆成库可证事实、取证推断和仍缺失的外部证据三档。

---

## 0. 结论速览

| 事实类别 | 二进制位置 | 公开读取接口 | 强度/性质 |
|---|---|---|---|
| 目标创建时间 | 文件头偏移 28，8 字节 FILETIME LE | `liblnk_file_get_file_creation_time` | 库只原样返回 64 位值，不校验、不判断“是否目标为文件” |
| 目标最后访问时间 | 偏移 36，8 字节 FILETIME LE | `liblnk_file_get_file_access_time` | 同上 |
| 目标最后修改时间 | 偏移 44，8 字节 FILETIME LE | `liblnk_file_get_file_modification_time` | 同上 |
| 目标大小 | 偏移 52，4 字节无符号 LE | `liblnk_file_get_file_size` | 上限 4 GiB−1；库不解释“0”的含义 |
| 目标属性 | 偏移 24，4 字节位掩码 LE | `liblnk_file_get_file_attribute_flags` | 原样位掩码；未定义位透传 |
| 是否为文件（间接） | 数据标志 `HasLinkInfo` 0x00000002 | `liblnk_file_link_refers_to_file` | 仅反映“有无 LocationInformation”，非目标类型判定 |
| .lnk 容器自身时间戳 | 不在 LNK 记录内 | **无任何公开接口** | 必须由文件系统/NTFS 外部提供 |
| 目标时间可读化 | 展示层 | `lnkinfo` / `pylnk` | 两条实现互不相同，精度与失败行为不一致 |

**一句话判断准则**：文件头里的三个时间 + 大小 + 属性是**同一份 76 字节记录里的同一时刻快照**，它们彼此“同源”，但对当前磁盘上的目标是否仍然成立**没有任何保证**。它们是目标对象的元数据副本，不是快捷方式的创建、修改或使用时刻。

---

## 1. 数据从哪里来：76 字节文件头的读取链路

### 1.1 二进制布局

`liblnk/lnk_file_header.h:34-74` 与格式文档 `documentation/Windows Shortcut File (LNK) format.asciidoc:143-172` 一致：

```
偏移  大小  字段
0     4     头部大小，必须为 76 (0x0000004c)
4     16    类标识符 {00021401-0000-0000-c000-000000000046}
20    4     Data flags
24    4     File attribute flags
28    8     Creation date and time (FILETIME)
36    8     Last access date and time (FILETIME)
44    8     Last modification date and time (FILETIME)
52    4     File size in bytes (uint32)
56    4     Icon index
60    4     ShowWindow
64    2     Hot key
66    10    保留
```

文档明确时间语义（`:117`）：`Date and time values | FILETIME in UTC`；三个时间字段“Contains a FILETIME or 0 if not set”（`:156-161`）。

### 1.2 解析层：只做边界与标识校验，零语义校验

`liblnk_file_header_read_data`（`liblnk/liblnk_file_header.c:144`）做了两件拒绝性检查：

```c
if( header_size != 76 ) { ... return( -1 ); }          /* :203-212 */
if( memory_compare( ...class_identifier, lnk_file_class_identifier, 16 ) != 0 )
{ ... return( -1 ); }                                  /* :215-226 */
```

随后逐字段小端拷贝，**不检查时间是否合理、大小是否为 0、属性位是否互相矛盾**：

```c
byte_stream_copy_to_uint32_little_endian( ...data_flags, file_header->data_flags );                 /* :243 */
byte_stream_copy_to_uint32_little_endian( ...file_attribute_flags, ... );                           /* :247 */
byte_stream_copy_to_uint64_little_endian( ...creation_time, file_header->creation_time );           /* :251 */
byte_stream_copy_to_uint64_little_endian( ...access_time, file_header->access_time );               /* :255 */
byte_stream_copy_to_uint64_little_endian( ...modification_time, file_header->modification_time );   /* :259 */
byte_stream_copy_to_uint32_little_endian( ...file_size, file_header->file_size );                   /* :263 */
```

调用点 `liblnk_internal_file_open_read`（`liblnk/liblnk_file.c:1019`）先通过 libbfio 取容器字节大小（`:1180-1182`），再在偏移 0 读取整个头（`:1194-1208`），随后 `file_offset = 76`（`:1209`）继续解析其余结构。也就是说，文件头的时间/大小/属性在任何后续结构（LocationInformation、PIDL、数据块）之前就已固定并落库，**后续结构再失败也不会回改它们**——除了整个 open 失败的情况（见 4.4）。

### 1.3 公开 getter：返回 1 不等于“目标时间被记载”

三个时间 getter（`liblnk_file.c:2588/2670/2752`）结构相同，只做三种检查：`file != NULL`、`filetime != NULL`、`file_information != NULL`，然后直接赋值：

```c
*filetime = internal_file->file_information->creation_time;   /* :2646，其余为 :2728 / :2810 */
return( 1 );
```

关键推论：

1. getter **永远返回 1（成功）**，从不返回 0。公共头文件中的注释“The creation time is only set when the link refers to a file”（`include/liblnk.h.in:320-328`，大小 `:350-358`、属性 `:387-395` 同）描述的是**预期语义，不是实现行为**：实现不检查 `link_refers_to_file`。
2. 目标时间全为 0 时，getter 仍然返回 1 并输出 `0`。库无法区分“作者写了 0”和“根本没有采集到”。
3. `liblnk_file_get_file_size`（`:2834`，赋值 `:2892`）与 `liblnk_file_get_file_attribute_flags`（`:3159`，赋值 `:3217`）同样只判空返回，**不检查 0、不标注 4 GiB 上限、不检查未定义属性位**（库只见到头里的 32 位值，本身也无从得知真实大小）。
4. 真正与“是否指向文件”相关的是另一个接口 `liblnk_file_link_refers_to_file`（`:2514`）：

```c
if( (internal_file->file_information != NULL )
 && ( internal_file->file_information->data_flags & LIBLNK_DATA_FLAG_HAS_LOCATION_INFORMATION ) != 0 )
{ result = 1; }                                        /* :2561-2565 */
```

它只回答“是否存在 LocationInformation 结构”，既不解析卷信息，也不看时间/大小/属性。

5. `ForceNoLinkInfo`（`LIBLNK_DATA_FLAG_FORCE_NO_LOCATION_INFORMATION` = 0x00000100）在库中**未被任何解析逻辑采用**，只在调试打印和 Python 枚举名中出现（`liblnk/liblnk_debug.c:85`、`pylnk/pylnk_data_flags.c:261-268`）。因此“作者声明忽略 LocationInformation”的快捷方式仍会读取并返回卷信息/路径。`lnkinfo` 的数据标志打印甚至显式留了 TODO（`lnktools/info_handle.c:818`），不输出 `HasLinkInfo`。

### 1.4 展示层并没有用“是否指向文件”做门控

`info_handle_link_information_fprint`（`lnktools/info_handle.c:877`）无条件依次打印创建、修改、访问、大小、图标、ShowWindow、热键、属性（`:906-1093`）；`link_refers_to_file` 只用来决定是否打印**卷标/本地路径/网络路径**（`:1195-1210` 之后的 `else if( result != 0 )` 分支）。因此一个网络共享型或目录型链接，同样会打印三个时间、大小与属性行（时间值为 0 时呈现为 `Not set (0)`），不会因为“不指向文件”而被省略。

---

## 2. 原始值如何变成可读结果

同一个 64 位 FILETIME，在仓库里有**两套独立实现**：C 工具 `lnkinfo`（依赖 libfdatetime）与 Python 绑定 `pylnk`（自带换算）。二者在 0 值、越界值、亚秒精度上行为不同，直接混用会制造假冲突。

### 2.1 lnkinfo：0 特判 + libfdatetime ctime 格式 + 十六进制兜底

`info_handle_filetime_value_fprint`（`lnktools/info_handle.c:476-590`）：

```c
if( value_64bit == 0 )
    fprintf( ..., "%s: Not set (0)\n", value_name );          /* :499-505 */
else {
    libfdatetime_filetime_copy_from_64bit( filetime, value_64bit, ... );   /* :521 */
    libfdatetime_filetime_copy_to_utf8_string( filetime, ... ,
        LIBFDATETIME_STRING_FORMAT_TYPE_CTIME | LIBFDATETIME_STRING_FORMAT_FLAG_DATE_TIME_NANO_SECONDS,
        ... );                                                   /* :543-548 */
    fprintf( ..., "%s: %s UTC\n", value_name, date_time_string ); /* :561-565 */
}
```

- 时间标签 **"UTC" 是 lnkinfo 自己附加的**，不是库字段；属性/大小行没有时区概念。
- 格式为 ctime 变体：`Oct 14, 1996 01:38:00.000000000`，小数 9 位由“毫秒 3 位 + 微秒 3 位 + 纳秒 3 位”拼成。
- 换算细节（libfdatetime `libfdatetime_filetime.c` 的 `copy_to_date_time_values`）：FILETIME 以 100 ns 为单位；`nano_seconds = (ft % 10) * 100`，因此**有效精度是 100 ns，但打印的 9 位小数中最后两位恒为 0**。
- 越界兜底：如果内部换算失败（典型是年份 > 9999，`libfdatetime_filetime.c` 中 `year > 9999` 报错），`libfdatetime_filetime_copy_to_utf8_string_with_index` 会吞掉错误并改输出十六进制形式 `(0x<upper> 0x<lower>)`。于是 `lnkinfo` 的“时间”列可能出现一个**不是时间、却占据了时间位置**的字符串。
- 有一个边界怪点：1699-12-31 当天的值在换算后得到“day = 0”（加 1 天后恰好跨到 1700 年阈值），日期校验返回 0，同样落入十六进制兜底。也就是说 `0x6efd14845c8000`（1699-12-31 00:00:00 UTC）在 `lnkinfo` 中不会显示为日期。

### 2.2 pylnk：独立换算，微秒截断，0 变成 1601-01-01，越界抛异常

`pylnk_datetime_new_from_filetime`（`pylnk/pylnk_datetime.c:291-345`）自己重写了一遍换算：

```c
micro_seconds = (uint32_t) ( filetime % 10000000 ) / 10;   /* :303 丢掉了最后一位 100ns */
filetime      /= 10000000;
...
filetime += 1;                                             /* :323 */
year = 1601;
if( filetime >= 36159 ) { year = 1700; filetime -= 36159; } /* :330-335 */
pylnk_datetime_new_from_time_elements( year, filetime, ... );
```

差异清单：

| 情形 | lnkinfo | pylnk `datetime` | pylnk `_as_integer` |
|---|---|---|---|
| 值 = 0（未记载） | `Not set (0)` | `datetime(1601,1,1,0,0)`（看似真实时间） | 整数 `0` |
| 1699-12-31 | 十六进制兜底 | `ValueError: day is out of range` | 原值 |
| 年份 > 9999 | 十六进制兜底 | `ValueError: year ... out of range` | 原值 |
| 亚秒精度 | 100 ns（打印 9 位，末 2 位恒 0） | 微秒（100 ns 位被截断） | 64 位原值 |
| 时区 | 打印文本附 `UTC` | naive datetime，无 tzinfo | 无时区概念 |

- Python 侧的 `result == 0 → None` 分支（`pylnk/pylnk_file.c:1666-1671`、`:1725`、`:1784` 等）是**死代码**：liblnk getter 不返回 0。因此 Python 调用方拿不到 `None` 作为“未记载”的提示，必须自己判 `filetime == 0`，并且要使用 `get_file_creation_time_as_integer()`（`:1682-1736`）读取原值，才能避开 datetime 换算的截断与异常。
- `pylnk_file_get_file_creation_time` 不检查换算函数返回 NULL（`:1673-1676`），所以越界值会以 Python 异常形式冒泡，而不是返回 `None`。
- `PyDateTime_FromDateAndTime` 不携带纳秒；Python datetime 的 `microsecond` 已是本路径的上限。

### 2.3 同一 LNK 内的另外两套时间家族（工具层解析，不是 liblnk 事实）

`lnkinfo` 还通过 libfwsi/libfwps 解析 LNK 内部另外两类时间，它们与文件头时间**来源不同、精度不同、时区标注也不同**：

| 来源 | 位置 | 展示代码 | 精度/时区 |
|---|---|---|---|
| File entry 扩展块 `0xbeef0004` 的创建/访问时间 | PIDL 内 shell item 扩展块 | `lnktools/shell_items.c:468-533`（创建）、`:535-600`（访问） | FAT 32 位，2 秒分辨率，**打印时不带 UTC 标签** |
| File entry 的修改时间 | PIDL 内 shell item | `shell_items.c:1390-1455` | 同上 |
| 元数据属性存储 `PKEY_DateModified`/`PKEY_DateCreated` | 数据块 `0xa0000009` | `lnktools/property_store.c:220-226` 识别键名，`:915-994` 按 FILETIME 打印并附 `UTC` | FILETIME，100 ns |

需要强调分层：

- **liblnk 不会替调用方解析这些块**。元数据属性存储在库内只有一句 `/* TODO preserve information in file */`（`liblnk/liblnk_file.c:2057`），非调试构建仅把原始字节存入数据块数组（`:2122` 起 `libcdata_array_append_entry`）。调用方必须用 `liblnk_file_get_data_block_by_index` + `liblnk_data_block_copy_data`（或 Python `data_block.get_data()`）自己解析。因此 `lnkinfo` 打印的 PKEY 时间是 **libfwps 的解释**，不是 liblnk 的结论。
- 同理，PIDL 里的 shell item 字段（FAT 时间、属性、NTFS file reference）是 **libfwsi 的解释**；liblnk 公开 API 只暴露 `liblnk_file_copy_link_target_identifier_data` 的原始字节（`include/liblnk.h.in:856-869`）。
- Distributed Link Tracker 块只有机器标识和四个 Droid GUID，**没有任何时间字段**（`liblnk/lnk_data_blocks.h:68-116`），不能用它给快照定年。

### 2.4 时区与精度必须显式归一

- 文件头 FILETIME 与属性存储 FILETIME 是 UTC（文档 `:117`；工具附 `UTC`）。
- shell item 的 FAT 时间是“本地时间语义”，工具也不加时区标签。若要和 UTC 时间线合并，必须知道写入时的时区/夏令时；否则同一天的事件可能相差数小时并因此重排。
- 精度阶梯：100 ns（原始 FILETIME）→ 1 µs（pylnk datetime）→ 2 s（FAT shell item）。跨来源比较时应先降到最粗粒度，或至少记录“比较精度”。

---

## 3. 目标时间快照、目标大小、目标属性之间的证据关系

### 3.1 三者是同一份快照，彼此“同源一致”

三个时间和大小、属性都在同一 76 字节头中，一次读取（`:1180-1208`）后一起落库。它们描述的是**写入该快捷方式时，Windows Shell 从目标对象读到的元数据**。因此：

- 三者不是独立证据，不能互相“交叉验证”出快照之外的事实；若其中一项是伪造/异常的，其余项同样应被视为可疑，因为它们的来源相同。
- 反过来，内部一致性（例如修改时间 ≤ 访问时间、属性中的目录位与大小=0 相称）只能说明**写入端是自洽的**，不能证明目标当前仍是那个对象。

### 3.2 大小字段的证据边界

- 类型是 `uint32`（`include/liblnk.h.in:355-358`；内部 `liblnk_file_header.h:68`）。**大于 4 GiB−1 的目标无法在 LNK 中表达**，库也没有任何截断/溢出标记。因此“LNK 大小 ≠ 当前文件大小”可能只是格式上限，而不是文件被替换。
- 大小 0 可能代表：空文件、目录、Shell 未采集、目标不可达。库不区分，getter 一律返回 1 + 0。
- 大小是逻辑大小还是分配大小，格式与库都未规定；比较时应使用目标的逻辑大小，且不要与卷簇大小/压缩/稀疏属性混为一谈。

### 3.3 属性字段的证据边界

- 属性是原始位掩码，库未定义 `0x00000008`（文档称“volume label”保留位）与 `0x00008000`（Windows 95 FAT 观察到的未命名位）；公开枚举只到 `0x00010000`（`liblnk/liblnk_definitions.h.in:91-111`）。未知位会被原样返回，`lnkinfo` 不会打印（`lnktools/info_handle.c:46-141` 只覆盖已定义位）。
- `FILE_ATTRIBUTE_NORMAL`（0x80）按文档应“其他位均不置位”，库不检查；目录位（0x10）与大小 > 0 也不检查。这两类矛盾可作为人工一致性检查，但不是库结论。
- 属性会随常规运维变化：`ARCHIVE` 随备份翻转、`READONLY` 可被用户切换、`REPARSE_POINT` 与符号链接/去重相关。因此**属性不一致不足以单独证明目标被替换**，只能作为辅助信号。
- 属性与 `link_refers_to_file` 无关联：后者只看 `HasLinkInfo`（3.1 节），目录型/网络型目标也可能带一组非零属性。

### 3.4 库不做、但取证可以做的一致性检查

1. 修改时间 > 访问时间：常见且通常合理（先写后读）；反向（访问 < 创建）则异常。
2. 创建时间 == 修改时间：常见（新建后未再改；或复制时保留时间戳），**不能据此判为时间戳伪造**。
3. 三个时间全为 0 而 `HasLinkInfo` 置位：可能目标不是普通文件（目录/控制面板项/已卸载卷），也可能写入端未采集。
4. 目录位（0x10）置位而大小 > 0：内部矛盾。
5. `NORMAL` 与其他已定义位同时置位：内部矛盾。
6. 头部目标修改时间晚于 `.lnk` 容器的最后写入时间：仅凭 LNK 无法解释，需要外部时钟/来源信息（见第 5 节）。

### 3.5 仓库自带的样例（`tests/data/file_header.1` == `file_information.1`）

字节（`tests/lnk_test_file_header.c:41`）解析结果（我用 Python 独立复算并核对）：

| 字段 | 原始值 | 可读结果 |
|---|---|---|
| Data flags | `0x0000029f` | HasTargetIDList、HasLinkInfo、HasName、HasRelativePath、HasWorkingDir、IsUnicode、HasExpString |
| File attributes | `0x00000020` | ARCHIVE |
| Creation | `0x01bbb97055378c00` | 1996-10-14 01:38:00 UTC |
| Access | `0x01cbb37dfc938000` | 2011-01-14 00:00:00 UTC |
| Modification | `0x01bbb97055378c00` | 1996-10-14 01:38:00 UTC（与创建相同） |
| File size | `0x000ad510` = 709904 | 709904 字节 |

该样例正好演示 3.4 的判读：创建=修改、访问晚 14 年且恰为零点，是“写入后长期未改、后来被读取”的合理序列，而不是“快捷方式在 1996 年被使用”。测试只断言了 `file_size == 709904`（`tests/lnk_test_file_header.c:330-332`），**没有任何测试断言时间语义或属性一致性**——这从侧面说明库层面没有对时间做约定。

---

## 4. 未记载与无法解释的值如何影响排序和关联

### 4.1 “0”不是 1601-01-01

- `lnkinfo` 把 0 渲染成 `Not set (0)`；`pylnk` 把它渲染成 `datetime(1601,1,1,0,0)`。若把两种输出放进同一排序键，同一个“未记载”会分别变成“文本无时间”和“最古老事件”，制造假时序。
- 而 FILETIME 的合法纪元恰好也是 0（1601-01-01 00:00:00）在数学上成立，但 Windows 用它表示“未设置”。库不提供区分手段，只能约定：**0 = 缺失**，并记录“显式 0”与“结构不存在”的差别。
- 关联规则：排序键应为三态 `(has_value, raw_u64)`；缺失值单独分组或显式排在两端，绝不能参与数值升序的默认位置。

### 4.2 无法解释的值会伪装成时间或抛异常

| 原始情形 | lnkinfo 输出 | pylnk datetime | 对排序/关联的影响 |
|---|---|---|---|
| 年份 > 9999 / 非法日期（如 1699-12-31） | `(0x... 0x...)` 十六进制 | `ValueError` | 文本排序把它当普通字符串；批量脚本可能整条中断 |
| 任意 u64 | 若合法则文本时间 | 微秒截断 | 同一原始值在两种工具下相差 ≤999 ns，边界排序可能互换 |
| u64 接近上限 | 合法则正常 | 年份可能 > 9999 抛错 | 关联脚本需 try/except 并保留原值 |

处理原则：**任何时间比较都以 getter 返回的 64 位原值为准**（C：`uint64_t`；Python：`*_as_integer`），把“渲染成功/十六进制/异常”作为质量标签，而不是把字符串当时间解析。

### 4.3 精度与时区混排会改变同一秒内/同一天内的顺序

- 100 ns vs 1 µs vs 2 s 三级精度混排：FAT 时间会把两个相差 1.9 s 的事件判为同时；pylnk 会把相差 500 ns 的事件判为同时。
- FAT 本地时间 vs FILETIME UTC：跨时区时，同一天的事件可能被排到前后数小时。
- 结论：时间线必须为每条记录保存 `source`（header / shell_item / property_store / container）与 `precision`、`timezone_basis`，排序前按最粗精度对齐。

### 4.4 损坏/部分解析：头部时间仍在，后续证据可能已静默丢失

- 额外数据块读取失败时，库**不使 open 失败**，而是置 `LIBLNK_IO_HANDLE_FLAG_IS_CORRUPTED`，并把 `data_block_size` 保持为 0，随后 `read_count += 4; break;`（`liblnk/liblnk_file.c:1758-1778, 1797-1815`）。因此**后面的数据块（含元数据属性存储时间）可能整体缺失**，而文件头时间、大小、属性照常返回。
- 整个 open 失败（头大小 ≠ 76、类标识符不符、LocationInformation 读失败等）时，`file_information` 被释放（`:1662-1667`），getter 返回 -1，`lnkinfo` 直接放弃输出（`lnktools/lnkinfo.c` 的 `info_handle_open_input` 失败分支）。此时连头部快照都拿不到。
- `lnkinfo` 会打印 `Is corrupted`（`lnktools/info_handle.c:3190-3195`），位置在数据标志/数据块数量之后、`Link information` 之前（`:3200`），容易被只看时间字段行的脚本忽略。关联时必须以 `liblnk_file_is_corrupted()`（`liblnk/liblnk_file.c:2286, 2333`）为准，且把“损坏文件”排除出自动关联。

### 4.5 其他易误判的“同时/同值”

- 创建时间 = 修改时间很常见，不是篡改证据。
- 多个 .lnk 的头部时间完全相同，可能来自同一模板/安装包批量写入，也可能是同一目标在同一秒被多次链接；库无法区分。
- 大小 + 属性 + 三时间全部相等，只能说明“快照内容相同”，不能说明“同一对象”（不同机器上可复制出完全相同的文件）。
- `liblnk_file_get_data_size()`（`:2444, :2491`）返回的是**解析推进到的偏移**（`:1529`；失败路径 `:1668`），不是目标文件大小，也不是 .lnk 容器大小；`lnkinfo` 也不打印它。不要与 `get_file_size()` 混淆。

---

## 5. 目标记录陈旧或与当前文件不一致：三档结论

假设场景：从磁盘/镜像中取到一个 .lnk，其头部目标时间/大小/属性与当前可访问的目标文件不一致（或目标已不存在）。

### 5.1 库可证事实（仅凭 liblnk + 该 .lnk 字节即可断言）

1. 该 .lnk 的文件头在偏移 28/36/44/52/24 处的原始 64/32 位值分别是多少；它们是逐字节小端拷贝，没有任何换算或校验（1.2 节）。
2. 这些值是否为 0；`HasLinkInfo` 是否置位；`HasTargetIDList`、`HasExpString`、`HasTargetMetadata`、`ForceNoLinkTrack` 等标志位（`liblnk_file_get_data_flags`）。
3. 是否存在 LocationInformation、其卷信息/本地路径/网络路径（`include/liblnk.h.in:402-567`），以及 `link_refers_to_file` 的返回值（1.3 节）。
4. 是否解析到额外数据块、各块的原始字节（`get_data_block_by_index` + `copy_data`）与数量。
5. `is_corrupted` 状态（4.4 节）。
6. **不能**断言：目标当前是否存在、是否同一对象、目标时间是谁写的、快捷方式何时被创建/更新/使用；也没有容器时间戳可读（第 0 节、5.3 节）。

### 5.2 取证推断（合理但需假设，且应标注置信度）

1. **头部时间 / 大小 / 属性是“写入该 LNK 时目标元数据的快照”**。依据：格式定义（文档 `:143-172`）与 Shell 行为常识；liblnk 本身只证明“记录里写了这些值”。
2. 若目标仍然存在且其当前元数据与快照不一致，则**目标在快照之后被修改/替换过**（或 LNK 是从别处复制来的，快照对应的是原机器上的目标）。
3. 若快照的修改时间 **晚于** .lnk 容器的最后写入时间，属于异常，可能的原因：时钟不同步、.lnk 被复制后容器时间被重置、或快照被篡改/移植。此推断依赖“容器时间未被采集过程改写”，必须结合 5.3。
4. 若快照时间全为 0 而目标本应是普通文件，则可能写入端未采集、目标当时不可达、或该 LNK 由非 Windows 工具生成。
5. 属性中的 `ARCHIVE`/`READONLY` 变化可由备份、用户操作解释，不能单独作为替换证据（3.3 节）。
6. PIDL 中 shell item 的 FAT 时间、NTFS file reference、属性存储的日期，可作为**同一 LNK 内独立时间源**用于判断“快照是否长期未更新”：例如头部修改时间远早于属性存储的 `PKEY_DateModified`，提示两处记录的采集时机不同或其中一处陈旧。但这是 libfwsi/libfwps 层的推断，不是 liblnk 事实。
7. **关键否定**：不要因为头部“访问时间”较新就推断“用户在此刻打开了快捷方式”。头部访问时间是被链接**目标对象**的访问时间；即使它因打开目标而更新，也必须由写入端重写 LNK 才会体现，而 liblnk 无法证明 LNK 被重写。同理，“修改时间”是目标的修改时间，不是 LNK 文件的修改时间。

### 5.3 仍缺少的外部证据

| 需要的外部证据 | 为什么库给不了 | 获取途径 |
|---|---|---|
| .lnk 容器自身的 MACB 时间（$STANDARD_INFORMATION / $FILE_NAME） | liblnk 不导出任何容器时间戳，只用 libbfio 读字节大小（`liblnk_file.c:1180`） | 文件系统/NTFS 解析、镜像取证工具 |
| 采集/复制是否改写了容器时间 | 与 LNK 字节无关 | 采集日志、原始镜像对比、时间戳一致性 |
| 目标当前 $SI/$FN/$DATA 时间、大小、属性 | 库只读 LNK 记录 | 目标卷的 NTFS/MFT、USN Journal、$LogFile |
| 目标是否已被删除/移动 | 库无跨文件关联能力 | MFT 记录状态、USN、目录项扫描 |
| 磁盘/卷身份（确认快照与当前对象同卷） | 库能给出 drive serial、Droid GUID（证据级别取决于相应数据块是否存在），但不与当前卷比对 | 卷序列号、`$Volume` 的 `$OBJECT_ID`、Droid GUID 比对 |
| 写入端时区/夏令时与操作系统/版本 | LNK 不记录本地时区，FAT 时间亦然 | 注册表时区设置、系统版本、事件日志 |
| 目标时间是否被刻意修改（time stomping） | 库仅返回数值 | `$USN_JOURNAL`、`$LogFile`、与其它时间源交叉 |
| 快捷方式是否由安装包/另一台机器写入 | 库无法判断来源 | 文件来源、签名、打包记录、容器时间与目标时间差 |
| PIDL/属性存储的语义解析 | liblnk 不解析这些块（`TODO preserve information in file`，`:2057`） | 自行按 libfwsi/libfwps 或 MS-SHLLINK 规范解析原始字节 |

### 5.4 为什么不能把保存的目标快照当成快捷方式操作时刻

1. 格式里**没有任何“执行/点击/最近使用”字段**；liblnk 也没有提供此类接口（公开 API 清单见 `include/liblnk.h.in:197-1010`）。三个时间属于目标对象，不属于 .lnk 本身。
2. 容器时间（即使外部取得）记录的是 **.lnk 文件的写入/更新**，可能是安装、复制或 Shell 保存链接的时刻，仍不等于“用户使用了快捷方式”。
3. 访问时间在 Windows 上的更新策略因版本/配置而异；即便目标被打开，头部访问时间也只有在 LNK 被重写时才会变化。库无法证明“重写发生过”。
4. 写入端可能是另一台机器（漫游配置、安装包、同步工具），此时头部时间与本地容器时间属于不同时钟域，直接排序会得到“目标早于快捷方式”或“目标晚于快捷方式”的伪因果。

---

## 6. 建议的证据模型与操作规则

对每个 .lnk 保存如下结构，而不是只存“一个时间字符串”：

```
target_snapshot = {
  raw:        { creation_u64, access_u64, modification_u64, size_u32, attrs_u32 },
  state:      { each_time_is_zero, size_is_zero, link_refers_to_file,
                has_link_info, force_no_link_info,
                is_corrupted, parse_reached_offset },
  rendered:   { lnkinfo_string_or_hex, pylnk_datetime_ok_or_error,
                datetime_precision },           # 仅用于展示/审计，参与排序须回退到 raw
  blocks:     { data_block_signatures[], has_property_store,
                has_dlt, has_dll_target_id }    # 原始字节另存
}

container_record = {                            # 全部来自外部，不在 liblnk 内
  path_or_mft_reference, size_bytes,
  si_creation, si_modification, si_access, si_mft_change,
  fn_creation, fn_modification, fn_access, fn_mft_change,
  acquisition_method, copy_effects_known
}
```

规则：

1. **排序只用 raw u64**，缺失（0）用三态表示，不映射到 1601；不可解析值保留原值并打质量标签。
2. **目标快照与容器记录分属两个事件类**，时间线中分别标注 `source=lnk_header_target` 与 `source=lnk_container_fs`；不得在同一对象名下混排。
3. **头部的创建/访问/修改只与目标对象的时间线关联**；容器时间只与 .lnk 文件的生命周期关联；两者之间若建立先后假设，必须写明“依赖写入端时钟与采集未改写”。
4. 大小比较前先排除 4 GiB 上限、空/目录歧义，并声明比较的是逻辑大小。
5. 属性比较前先剔除易变位（ARCHIVE、READONLY、TEMPORARY、SPARSE 等）与未定义位，剩余位才可用于一致性判断。
6. 同 LNK 内的 shell item FAT 时间、属性存储 FILETIME 作为**独立来源**记录，并分别标注精度与“是否 UTC”。
7. 损坏/部分解析的 LNK 不参与自动关联；缺失的数据块用“未知”占位，绝不以 0 或默认值填充。
8. Python 侧统一用 `*_as_integer` 读取时间原值并自行判 0；不要依赖 `datetime` 属性（0→1601、越界→异常、微秒截断）。
9. 报告中任何“目标在 X 时刻被访问/修改”的表述，都必须引用具体来源（头部快照 / 属性存储 / shell item / 文件系统），不得笼统写成“快捷方式时间”。

---

## 7. 关键代码索引

| 主题 | 位置 |
|---|---|
| 文件头二进制布局 | `liblnk/lnk_file_header.h:34-74`；`documentation/Windows Shortcut File (LNK) format.asciidoc:143-172` |
| 时间单位/时区声明 | `documentation/Windows Shortcut File (LNK) format.asciidoc:117, 156-161` |
| 头大小/类标识符校验 | `liblnk/liblnk_file_header.c:203-226` |
| 时间/大小/属性小端拷贝（无校验） | `liblnk/liblnk_file_header.c:243-277` |
| 调试打印（仅 `HAVE_DEBUG_OUTPUT`） | `liblnk/liblnk_file_header.c:318-390`；`liblnk/liblnk_debug.c:424-515` |
| 容器大小读取 + 头读取 | `liblnk/liblnk_file.c:1180-1209` |
| 创建/修改/访问 getter | `liblnk/liblnk_file.c:2588, 2670, 2752`（赋值 `:2646, 2728, 2810`） |
| 大小 getter | `liblnk/liblnk_file.c:2834, 2892` |
| 属性 getter | `liblnk/liblnk_file.c:3159, 3217` |
| “是否指向文件”仅看 HasLinkInfo | `liblnk/liblnk_file.c:2514, 2561-2565` |
| ForceNoLinkInfo 未被采用 | `liblnk/liblnk_debug.c:85`；`pylnk/pylnk_data_flags.c:261-268` |
| 公开 API 注释（语义与实现不一致） | `include/liblnk.h.in:320-328, 350-358, 387-395` |
| 属性位定义（缺 0x08 / 0x8000） | `liblnk/liblnk_definitions.h.in:91-111`；文档 `:855-878` |
| 额外数据块失败仅置损坏并 break | `liblnk/liblnk_file.c:1758-1815` |
| 损坏标志与查询 | `liblnk/liblnk_file.c:1778, 2286, 2333`；`liblnk/liblnk_definitions.h.in:152-154` |
| 属性存储仅调试解析 / TODO | `liblnk/liblnk_file.c:2041-2108`（`:2057`） |
| 解析偏移（非目标大小/容器大小） | `liblnk/liblnk_file.c:1529, 1668, 2444, 2491` |
| lnkinfo 时间渲染（0 特判、CTIME+NANO、附 UTC） | `lnktools/info_handle.c:476-590`（`:499-505, 543-548, 561-565`） |
| lnkinfo 无条件打印目标字段 | `lnktools/info_handle.c:906-1013, 1073-1093` |
| lnkinfo 数据标志 TODO（HasLinkInfo 不打印） | `lnktools/info_handle.c:818` |
| lnkinfo 损坏提示 | `lnktools/info_handle.c:3190-3195` |
| shell item FAT 创建/访问/修改（无 UTC 标签） | `lnktools/shell_items.c:468-533, 535-600, 1390-1455` |
| shell item 属性与 NTFS file reference | `lnktools/shell_items.c:615-631, 1470-1490` |
| 属性存储 FILETIME 渲染 | `lnktools/property_store.c:220-226, 915-994`（UTC `:993`） |
| pylnk 时间 getter / 原值 getter | `pylnk/pylnk_file.c:1623-1676, 1682-1736` |
| pylnk 死分支 `result == 0` | `pylnk/pylnk_file.c:1666-1671`（及 `:1725, :1784` 等） |
| pylnk FILETIME 换算（微秒截断） | `pylnk/pylnk_datetime.c:291-345` |
| pylnk 大小/属性 getter | `pylnk/pylnk_file.c:1977-2024, 2189-2236` |
| 样例字节与唯一断言 | `tests/lnk_test_file_header.c:41-46, 330-332`；`tests/data/file_header.1` |
| 依赖声明（libfdatetime ≥ 20180910，未随仓库分发） | `m4/libfdatetime.m4:23`；`.gitignore:177` |

---

## 8. 备注与验证边界

- **libfdatetime 不在本工作区**（`libfdatetime/` 目录缺失，仅由 `synclibs.sh` 同步、`.gitignore:177` 忽略）。本文关于 ctime 文本格式、“100 ns 精度 / 末两位为 0”、年份 > 9999 十六进制兜底、1699-12-31 的 day=0 等结论，来自本机同步版本的 libfdatetime 源码（`/srv/fb2/mei8085/0445-liblnk-3-58149ff5/libfdatetime`，`LIBFDATETIME_VERSION 20261103`），并用独立 Python 复算与一个最小 C 程序（直接调用 `PyDateTime_FromDateAndTime`）交叉验证；`lnkinfo` 与 `pylnk` 的行为差异则在仓库内代码上逐行核对。若上游 libfdatetime 版本改变格式，展示字符串会变，但**原始 64 位值与库可证事实不变**。
- 仓库现有测试只校验 getter 返回码与一个 `file_size` 样例，**没有任何测试固定时间/属性语义**；因此不要把测试通过理解为“时间语义已被验证”。
- 本文所有“Windows 会如何写入/更新这些字段”的表述均属取证推断或外部知识，不是 liblnk 可证事实；凡涉及目标当前状态、容器时间、写入端时钟的结论，都必须补充第 5.3 节所列的外部证据后才能定案。
