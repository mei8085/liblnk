# liblnk 网络目标解析分析报告

## 摘要

本报告基于 liblnk 仓库（分支 `task/443`，提交 `e3d18f1`）的实际源码排查，并
辅以本地编译的 `lnkinfo`（开启 `--enable-debug-output --enable-verbose-output`）
对 18 个手工构造 LNK 样本（6 个基础样本、5 个边界样本、4 个损坏样本、
3 个跨工作站样本）的实测，回答两个问题：

1. 网络共享信息与公共路径后缀如何进入最终目标解释，哪些字段代表远端资源
   身份，哪些字段只对创建快捷方式的原工作站有意义；
2. 当各层标志与编码表示不一致时，库实际保留和展示了什么，这些结果能否支持
   跨工作站归并，以及证据边界在哪里。

核心结论：**库对外呈现的 `network_path` 只由"网络共享名 + 公共路径后缀"
拼成；设备名（device name，常为原工作站的映射盘符）虽然被读入内存，但没有
任何公共 API 或工具输出，不参与目标路径的构成。因此跨工作站归并只能建立在
共享名与公共路径之上，且这两者只是文件中保存的声明性文本，库不校验其 UNC
语义、不证明其曾被访问。**

---

## 1. 数据进入路径：从 LinkInfo 字节到最终目标解释

### 1.1 涉及的结构与两层标志

网络目标信息位于 LNK 的 LinkInfo（库内称 location information）结构中，
格式定义见 `liblnk/lnk_location_information.h` 与
`liblnk/lnk_network_share_information.h`。存在两层独立标志：

**第一层：LinkInfoFlags（位置标志，`liblnk_definitions.h.in:159-163`）**

| 值 | 枚举 | 含义 |
|---|---|---|
| 0x1 | `LIBLNK_LOCATION_FLAG_HAS_VOLUME_INFORMATION` | 本地卷信息有效 |
| 0x2 | `LIBLNK_LOCATION_FLAG_HAS_NETWORK_SHARE_INFORMATION` | 网络共享信息有效 |

**第二层：NetworkShareFlags（网络共享标志/类型，NSI 内偏移 4）**
文档 `documentation/Windows Shortcut File (LNK) format.asciidoc:386-395` 记载：

| 值 | 标识符 | 文档含义 |
|---|---|---|
| 0x1 | ValidDevice | 设备名含有效数据 |
| 0x2 | ValidNetType | 网络提供程序类型含有效数据 |

另有一个库内部维护的 `string_flags` 位图
（`liblnk_definitions.h.in:167-174`，0x01/0x02/0x04/0x08/0x10），它**不是
文件字段**，而是解析器根据"实际采用了哪个 Unicode 偏移"在读取过程中自行
置位，用来标记卷标、本地路径、共享名、设备名、公共路径各自的实际编码。

### 1.2 解析入口与门控

文件级调度在 `liblnk/liblnk_file.c:1261-1300`：只有当文件头
`LinkFlags` 含 `HAS_LOCATION_INFORMATION (0x2)` 时才实例化并读取
location information。实测样本 `net_dataflag_clear.lnk`（该文件头标志清零、
LinkInfo 字节仍在）证实：此时整个 LinkInfo 被静默跳过，`lnkinfo` 不输出
任何 Network path，也不报错。

进入 `liblnk_location_information_read_data`（`liblnk_location_information.c`）
后，各部分的门控条件不同：

| 数据 | 门控条件 | 代码位置 |
|---|---|---|
| 卷信息 | 位置标志 0x1 **且**偏移 > 0 | `:392-393` |
| 本地路径 | 仅位置标志 0x1 | `:737` |
| 网络共享信息（NSI） | 位置标志 0x2 **且** NSI 偏移 > 0 | `:967-968` |
| 公共路径（ANSI 与 Unicode） | **仅看偏移 > 0，不检查任何位置标志** | `:1529`、`:1585` |

### 1.3 NSI 内部四个字符串的命运

NSI（CommonNetworkRelativeLink）含两组共四个字符串，每个都有 ANSI 与
Unicode 两份：

- **network share name（网络共享名）**：如 `\\fileserver\share`，是对远端
  共享资源的命名；
- **device name（设备名）**：如 `Z:` 或与共享名相同的 UNC，是创建该快捷
  方式的工作站上的本地设备名；
- 二者之外，LinkInfo 还有 **common path（公共路径后缀）**：如
  `dir\report.docx`，是共享根之下的相对后缀。

解析时的编码选择规则（以共享名为例，`liblnk_location_information.c:1172-1278`）：

1. 若 Unicode 偏移 > 0，则拷贝 Unicode 串，置
   `NETWORK_SHARE_NAME_IS_UNICODE (0x04)`；
2. 否则若 ANSI 偏移 > 0，才回退到 ANSI 串（按 `ascii_codepage`，默认
   Windows-1252，见 `liblnk_io_handle.c:94`）。

设备名（`:1371-1477`）、公共路径（`:1585-1704`）遵循同样的"Unicode 优先、
ANSI 兜底"模式。解析后五个字段保存在内部结构
`liblnk_location_information_t`（`liblnk_location_information.h:38-99`）：
`network_share_name`、`device_name`、`common_path` 及各自 size，外加
`network_provider_type`。

### 1.4 最终目标解释：network_path 的拼接

对外唯一的网络目标字符串由 `liblnk_location_information_get_utf8_network_path`
（`:3165` 起）与对应的 UTF-16 版本（`:3520` 起）产生，经
`liblnk_file_get_utf8_network_path`（`liblnk_file.c:4251`）、Python 绑定
`pylnk_file_get_network_path`（`pylnk/pylnk_file.c:2607`）与 `lnkinfo`
的 "Network path" 行（`lnktools/info_handle.c:1472-1493`）暴露。拼接算法：

1. 先拷贝 `network_share_name`（含其结尾 NUL），回退一个字符位置；
2. 检查共享名末字符是否已是反斜杠（Unicode 版检查倒数第 4/3 字节，
   ANSI 版检查倒数第 2 字节，`:3250-3296`）；若不是，**且**公共路径非空
   （Unicode 串 size > 2，ANSI 串 size > 1），则补一个 `\`；
3. 再追加 `common_path`。

**关键事实：拼接只使用 `network_share_name` 与 `common_path`；
`device_name` 在整个 getter 中一次都没有被引用。** 全库对
`device_name` 的非调试引用只有：结构初始化/释放（`:150-154`、`:1765-1770`）、
读取拷贝，以及一处调试打印缺陷（见 2.4）。公共头 `include/liblnk.h.in`
与 `pylnk` 均不提供任何 device name 访问器；`lnkinfo` 默认输出中也不
出现设备名。

实测（`cross_ws/` 三个样本，同一共享 `\\corp\data`、设备名分别为
`\\corp\data`、`Y:`、`M:`）：

```
wsA_unc.lnk     共享名=\\corp\data  设备名=\\corp\data  Network path=\\corp\data\finance\q1.xlsx
wsB_driveY.lnk  共享名=\\corp\data  设备名=Y:           Network path=\\corp\data\finance\q1.xlsx
wsC_driveM.lnk  共享名=\\corp\data  设备名=M:           Network path=\\corp\data\finance\q2.xlsx
```

设备名差异对最终 Network path 完全不可见。

### 1.5 远端资源身份 vs 仅对原工作站有意义的名称

| 字段 | 性质 | 库的处理 |
|---|---|---|
| network share name | 远端共享的命名身份（UNC 形式，但库不强制 UNC） | 进入 network_path，公共 API 可见 |
| common path suffix | 共享根之下的路径后缀，标识共享内对象 | 进入 network_path，公共 API 可见 |
| device name | 原工作站本地设备名（盘符或本地 UNC），跨工作站不稳定 | 读入内存但无公共 API、不进 network_path |
| network provider type | 提供程序类型（如 0x00020000=SMB） | 存入内部字段，无 getter，仅 `-v` 调试输出 |
| network share type/flags | ValidDevice/ValidNetType 位 | **从不存储**到运行时结构，仅 `-v` 调试输出原始值 |
| 卷序列号、drive type | 本地卷身份，网络目标下通常为空 | 有公共 getter，但网络 LNK 中不适用 |

此外，独立的 Distributed Link Tracker 数据块
（`liblnk_distributed_link_tracker_properties.h`）提供另一类身份信息：
`machine_identifier_string`（16 字节 NetBIOS 名）与四个 GUID（droid/birth
droid 的 volume/file 标识），这些有公共 API
（`include/liblnk.h.in:1166` 起）。它们与 LinkInfo 是不同结构，机器标识
同样带有工作站属性，而 droid GUID 才是更稳定的对象级身份——但该数据块
可能缺失（文件头 `NO_DISTRIBUTED_LINK_TRACKING_DATA_BLOCK` 等情形）。

---

## 2. 标志与编码不一致时的实际行为

以下结论均有对应样本实测支撑（样本由 `scripts/make_samples.py`、
`scripts/make_edge_samples.py` 生成，构建与测试在 `/tmp/lnkbuild` 完成，
未改动仓库源码）。

### 2.1 位置标志与偏移矛盾

**情形 A：位置标志 0x2 清零，但 NSI/公共路径偏移仍有值**
（`net_flag_clear_offset_set.lnk`，模拟文档 `...asciidoc:293-297` 记载的
Windows 95 行为）：

- NSI 整块被跳过（`:967` 的标志门控失败），共享名、设备名均不读取；
- 但公共路径**照常读取**（`:1529`/`:1585` 只看偏移），verbose 日志中
  能看到 common path 内容；
- `get_utf8_network_path` 在入口检查 0x2 标志（`:3035`、`:3209`）后
  返回 0，默认输出无 Network path，打开过程不报错。

**含义**：标志清零时，库不会用偏移数据"补救"出网络路径；但内部结构里
仍可能残留公共路径文本。归并时不能假定"能读到字符串就等于库认定它是
网络目标"。

**情形 B：文件头 HAS_LOCATION_INFORMATION 清零**
（`corrupt_samples/net_dataflag_clear.lnk`）：整个 LinkInfo 不解析，
无任何路径输出，不报错。

**情形 C：位置标志 0x3（本地+网络两位同时置位）但卷偏移为 0**
（`net_both_flags_set.lnk`）：NSI 正常解析，但工具随后取卷标时因
`volume_label` 为 NULL 触发 `libuna ... invalid byte stream`，打印阶段
失败。说明两位并存时库没有"二选一"的协调逻辑，矛盾状态会延迟到输出期
才暴露为错误，而不是在解析期被拒绝。

### 2.2 编码表示不一致

**ANSI 与 Unicode 共享名内容不同**（`net_ansi_unicode_diverge.lnk`，
ANSI 槽放 `Z:`、Unicode 槽放 `\\server\share`）：

- 库无条件优先 Unicode（只要 Unicode 偏移 > 0），ANSI 串被读出但随即
  丢弃，不做任何一致性比对；
- 实测 Network path = `\\server\share\a\b.txt`，ANSI 槽的 `Z:` 不可见。

**只有 ANSI、无 Unicode 偏移**（`net_ansi_only.lnk`，20 字节 NSI 头、
LinkInfo 头 28 字节）：回退 ANSI 路径正常工作，实测
`\\oldserver\share\old\path.dat`。此时编码由内部 string_flags 反映，
而非任何文件中的显式编码声明。

**Unicode 偏移越界**（`net_bad_unicode_offset.lnk`，偏移超过 NSI size）：
解析期直接报错 `unicode network share name offset exceeds volume
information data`，文件打开失败。同理，NSI size 超过 LinkInfo 剩余空间
（`net_nsi_oversize.lnk`）、文件被截断（`net_truncated.lnk`）都在解析期
硬失败，不产生部分结果。LinkInfo 总 size 字段为 0
（`net_zero_linkinfo_size.lnk`）则置 `IS_CORRUPTED` 标志
（`:276-280`），文件可打开但 `liblnk_file_is_corrupted` 返回真、
无路径输出。

### 2.3 NSI 标志位（ValidDevice/ValidNetType）与数据矛盾

`net_share_flags_zero.lnk` 把 NSI 的 share type 字段置 0（ValidDevice 位
清零），但设备名与共享名数据齐全：实测两个字符串都被正常读取，
Network path 正常输出。**代码中不存在任何对 ValidDevice(0x1)/
ValidNetType(0x2) 位的测试**（全库 grep 无对应符号引用）；解析器只依据
偏移是否为 0 判断字符串是否存在。也就是说，这两个标志位对库的保留/
展示结果没有任何约束力。

同时，`network_share_type` 字段仅在 `HAVE_DEBUG_OUTPUT` 块内被读入一个
局部变量 `value_32bit` 并打印（`:1066-1072`），运行时结构不保存；
`network_provider_type` 虽存入内部结构（`:1054-1056`），但公共头没有
getter，同样只有 verbose 输出。verbose 日志里 0x00020000 被打印为
`_UNKNOWN_`（`liblnk_debug.c` 的 switch 未覆盖该值），说明即使调试
通道对枚举的解释也不完整。

### 2.4 调试通道自身的缺陷

`liblnk_location_information.c:1731-1750`：ANSI（非 Unicode）公共路径的
调试打印分支，标签写的是 "common path"，实际传入的却是
`location_information->device_name` / `device_name_size`。在
`net_ansi_only.lnk` 上复现：真实公共路径为 `old\path.dat`，而 verbose
日志的 "common path" 行错误地打印了设备名 `\\oldserver\share`。该缺陷
仅影响 `-v` 调试输出，不影响 `get_utf8_network_path` 的正确结果
（默认输出仍为正确的完整路径），但说明调试输出不能直接当作字段真值
引用。

### 2.5 库不做的语义校验

- 不校验共享名是否为 UNC 形式：`net_non_unc_share_name.lnk` 中共享名为
  普通别名 `somealias`，库原样接受并拼出 `somealias\dir\f.bin`；
- 不做任何网络访问、不验证共享是否可达；
- 不比对 ANSI/Unicode 两份字符串、不比对共享名与设备名、不比对
  IDList（shell item）与 LinkInfo 两条路径来源；
- LinkTargetIdentifier（IDList）整体作为不透明字节流保存
  （`liblnk_link_target_identifier.c:243-262`），仅在调试构建里交给
  libfwsi 做一次有效性解析，网络位置 shell item 的解释发生在 libfwsi/
  lnktools 层，与 LinkInfo 的 network_path 互不校正。

---

## 3. 对跨工作站归并的支持度与可证范围

### 3.1 可作为归并键的字段及其强度

1. **network share name + common path（即 network_path）**：是库稳定、
   公共、跨工作站可见的唯一组合路径表示。同一远端对象在不同工作站生成
   的 LNK，只要共享名与后缀一致，network_path 就逐字符相同（实测
   wsA/wsB），支持基于字符串的归并。
2. **Distributed Link Tracker 的 droid GUID**（若数据块存在）：对象级
   身份，强度高于路径文本，且有公共 API；但该块可被标志位抑制或缺失，
   覆盖不完整。
3. **machine_identifier**：标识创建机器，适合作为"来源工作站"维度，
   不适合作为远端资源身份。

### 3.2 不能作为归并依据的字段

- **device name**：库在公共层面完全隐藏它，且其内容（盘符）天然随工作
  站变化；它只能解释"同一共享为何在不同机器上显示不同"，不能用来识别
  远端资源。
- **NSI share type / provider type**：前者不存储，后者无公共 getter，
  均无法供上层程序使用；verbose 文本还有枚举解释缺口。
- **可显示文本本身**：见 3.3。

### 3.3 可证范围与信息缺失的影响

库的证据边界止于"文件中声明了这些字符串"：

- 可证：某 LNK 的 LinkInfo 中**保存过**某共享名与某后缀，解析器在当前
  标志/偏移条件下**采用了**哪一份编码、产出了什么 network_path；
- 不可证：该共享是否真实存在、快捷方式是否曾成功访问过该资源、共享名
  是否被篡改或与 IDList 矛盾。库无网络行为，也无跨结构一致性校验，
  恶意或损坏文件可以提供任意文本（`somealias` 已证明无 UNC 约束）。

信息缺失对归属结论的具体影响：

| 缺失/矛盾情形 | 库的结果 | 对归属结论的影响 |
|---|---|---|
| 文件头 LinkInfo 标志清零 | 无 network_path，不报错 | 不能判为"无网络目标"，只能判为"LinkInfo 未被解释" |
| 位置标志 0x2 清零、偏移有值 | 仅公共路径入内存，getter 返回空 | 字符串存在不等于网络目标成立，归并键不可用 |
| Unicode 偏移越界/NSI 超长/截断 | 打开失败，无部分结果 | 该样本无法提供任何归属证据，需标记为解析失败而非"不同目标" |
| LinkInfo size=0 | is_corrupted=真 | 同上，且应进入损坏样本处理流程 |
| Tracker 数据块缺失 | droid/machine ID 均为空 | 只能退化为路径文本归并，无法获得对象级强身份 |
| ANSI/Unicode 分歧 | 静默采用 Unicode | 归并键取决于哪份偏移存在；只解析 ANSI 的工具会得到不同键 |
| 两位位置标志并存 | 解析可过、输出期报错 | 矛盾文件需要单独容错，不能简单归入本地或网络任一类 |

### 3.4 操作建议（基于库的实际能力）

1. 跨工作站归并以 `network_path`（共享名+后缀）的规范化比较为主键，
   显式忽略 device name；有 Tracker 块时优先用 birth droid 做对象级
   关联，machine_identifier 仅用于来源标注。
2. 区分三种状态：成功产出 network_path（可归并）、getter 返回 0 但
   LinkInfo 存在（证据不足，不可归并）、打开失败/is_corrupted（损坏，
   单独处置），不要把后两类计为"不同网络资源"。
3. 引用字段真值时以公共 API（`liblnk_file_get_utf8_network_path` 等）
   为准，不要引用 `-v` 调试文本（存在 2.4 的错印缺陷，且 share type
   枚举解释不完整）。
4. 报告任何归属结论时附带限定语：结论基于 LNK 内声明性路径文本，
   不构成对网络资源实际存在或被访问的证明。

---

## 附录 A：关键代码位置索引

| 主题 | 文件:行 |
|---|---|
| LinkInfo 读取调度（文件头标志门控） | `liblnk/liblnk_file.c:1261-1300` |
| 位置标志枚举 | `liblnk/liblnk_definitions.h.in:159-163` |
| 内部 string_flags 枚举 | `liblnk/liblnk_definitions.h.in:167-174` |
| NSI 解析门控（0x2 + 偏移） | `liblnk/liblnk_location_information.c:967-968` |
| 公共路径无标志门控（只看偏移） | `liblnk/liblnk_location_information.c:1529, 1585` |
| 共享名 Unicode 优先/ANSI 兜底 | `liblnk/liblnk_location_information.c:1172-1278` |
| 设备名读取（无公共 getter） | `liblnk/liblnk_location_information.c:1371-1477` |
| network_path 拼接与反斜杠补全 | `liblnk/liblnk_location_information.c:3165-3348, 3520-3700` |
| getter 的 0x2 标志入口检查 | `liblnk/liblnk_location_information.c:3035, 3209` |
| share type 仅调试、不存储 | `liblnk/liblnk_location_information.c:1066-1072` |
| provider type 存储但无公共 API | `liblnk/liblnk_location_information.c:1054-1056` |
| ANSI 公共路径调试错印设备名（缺陷） | `liblnk/liblnk_location_information.c:1731-1750` |
| LinkInfo size=0 置损坏标志 | `liblnk/liblnk_location_information.c:276-280` |
| 损坏状态查询 | `liblnk/liblnk_file.c:2286` 起 |
| Tracker 机器标识/droid 结构 | `liblnk/liblnk_distributed_link_tracker_properties.h:37-56` |
| IDList 不透明保存 | `liblnk/liblnk_link_target_identifier.c:243-262` |
| NSI 二进制布局 | `liblnk/lnk_network_share_information.h:34-73` |
| LinkInfo 二进制布局 | `liblnk/lnk_location_information.h:34-81` |

## 附录 B：实测样本与结果一览

构建方式：仓库副本置于 `/tmp/lnkbuild/liblnk-src`，`./configure
--disable-shared --enable-static --disable-nls --enable-debug-output
--enable-verbose-output` 后 `make`，使用生成的 `lnktools/lnkinfo`。
样本生成脚本：`/tmp/lnkbuild/scripts/make_samples.py`、
`make_edge_samples.py`（均在仓库工作区之外）。

| 样本 | 构造要点 | 实测结果 |
|---|---|---|
| `net_canonical.lnk` | 共享名=设备名=UNC，全 Unicode | Network path 正确拼接 |
| `net_separator.lnk` | 共享名无尾反斜杠 | 自动补 `\` 后拼接 |
| `net_ansi_only.lnk` | 仅 ANSI，头 28 字节 | ANSI 回退成功；verbose 公共路径错印设备名 |
| `net_flag_clear_offset_set.lnk` | 位置标志 0、偏移有值 | NSI 跳过、公共路径仍读、无 Network path |
| `net_device_mapped_drive.lnk` | 设备名 `Z:` | 设备名不影响 Network path |
| `net_empty_common.lnk` | 无公共路径、共享名带尾 `\` | 不重复加分隔符 |
| `net_ansi_unicode_diverge.lnk` | ANSI=`Z:` vs Unicode=UNC | 静默采用 Unicode |
| `net_bad_unicode_offset.lnk` | Unicode 偏移越界 | 解析期硬失败，打不开 |
| `net_both_flags_set.lnk` | 位置标志 0x3、卷偏移 0 | 解析过、输出期卷标错误 |
| `net_non_unc_share_name.lnk` | 共享名非 UNC | 原样接受，无语义校验 |
| `net_share_flags_zero.lnk` | ValidDevice 位清零但数据齐全 | 字符串照常读取 |
| `corrupt_samples/net_zero_linkinfo_size.lnk` | LinkInfo size=0 | is_corrupted=真 |
| `corrupt_samples/net_truncated.lnk` | 文件截断 | 打开失败 |
| `corrupt_samples/net_nsi_oversize.lnk` | NSI size 超出 | 打开失败 |
| `corrupt_samples/net_dataflag_clear.lnk` | 文件头 LinkInfo 标志清零 | 整个 LinkInfo 静默跳过 |
| `cross_ws/wsA|wsB|wsC.lnk` | 同共享、三种设备名 | network_path 仅随共享名/后缀变化，与设备名无关 |
