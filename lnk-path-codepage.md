# liblnk 字符串读取与代码页转换分析报告

## 背景与结论摘要

同一份 `.lnk` 文件在不同代码页（codepage）下，**显示**出来的相对路径、本地路径等字符串可能不同，但文件中被这些字符串**占用的原始字节范围**以及后续字段的解析位置是固定的。本报告核对了 liblnk 的字符串读取（`liblnk_data_string.c`、`liblnk_location_information.c`、`liblnk_strings_data_block.c`）与转换（libuna 系列调用）代码，确认：

1. 原字节范围只由**文件自带的编码标志 + 字符计数**（或 NUL 终结符扫描）决定，与调用方选择的代码页无关；
2. 代码页只在**读取之后的转换阶段**影响 ANSI（非 Unicode）字符串的可读表示；
3. 转换失败或路径来源冲突时，原始字节证据始终保留，公开读取接口报错而不猜测，后续字段解析不受影响；
4. 库不使用分析机器的默认区域设置（locale）来补出文件未提供的路径——默认代码页固定为 Windows 1252，且可被调用方显式覆盖。

---

## 1. 编码标志与字符计数如何决定原字节范围

### 1.1 文件级编码标志：`IsUnicode`

文件头（ShellLinkHeader）的 LinkFlags 中 `LIBLNK_DATA_FLAG_IS_UNICODE = 0x00000080UL`
（`include/liblnk/definitions.h.in:64`）在读取文件头后被复制到 IO 句柄：

```c
/* liblnk/liblnk_file.c:1211-1218 */
if( ( internal_file->file_information->data_flags & LIBLNK_DATA_FLAG_IS_UNICODE ) != 0 )
{
        internal_file->io_handle->is_unicode = 1;
}
else
{
        internal_file->io_handle->is_unicode = 0;
}
```

该标志在**读取任何 StringData 之前**确定，之后每条数据字符串在读取时把它快照到自己的结构里
（`liblnk/liblnk_data_string.c:217`、`liblnk/liblnk_data_string.c:440`：

```c
data_string->is_unicode = io_handle->is_unicode;
```

因此"这条字符串是 UTF-16LE 还是 ANSI 字节流"是**文件自带的事实**，不随调用方后续设置变化。

### 1.2 字符计数 → 字节范围

StringData（description、relative path、working directory、command line arguments、icon
location）的磁盘布局为：16 位小端 `CountCharacters` + 字符数据。
`liblnk_data_string_read_file_io_handle`（`liblnk/liblnk_data_string.c:392`）先读 2 字节计数，
再按编码标志换算字节数：

```c
/* liblnk/liblnk_data_string.c:487-493 */
/* The size contains the number of characters
 * a Unicode (UTF-16) string requires 2 bytes per character
 */
if( data_string->is_unicode != 0 )
{
        data_string->data_size *= 2;
}
```

内存缓冲区变体 `liblnk_data_string_read_data` 还按剩余数据做了边界校验
（`liblnk/liblnk_data_string.c:237-265`）：

- Unicode：`count ≤ (data_size - 2) / 2`，然后 `data_size = count × 2`；
- ANSI：`count ≤ data_size - 2`，字节数即字符数。

读取阶段只做 `memory_copy` 原样拷贝字节（`liblnk_data_string.c:291`、`:519-535`），
**不做任何编码转换**。调用方随后用

```c
/* liblnk/liblnk_file.c:1383 */
file_offset += 2 + internal_file->relative_path->data_size;
```

推进偏移。也就是说，**下一条字符串/数据块的起点 = 当前偏移 + 2 + 由标志和计数算出的字节数**，
这个推进量与代码页完全无关。无论调用方用 1252 还是 936 去"看"相对路径，文件里相对路径占据的
字节区间和后续 working directory 等字段的位置都固定不变。

### 1.3 LocationInformation：偏移表 + NUL 扫描

LinkInfo 内的字符串（local path、common path suffix、network share name、device name、
volume label）不是计数前缀，而是由头部偏移定位、以 NUL 终结。每个字符串有 ANSI 与 Unicode
两套偏移（如 `local_path_offset` / `unicode_local_path_offset`），
**Unicode 偏移非零时优先**（`liblnk/liblnk_location_information.c:795-882`）：

- 按双字节扫描 `00 00` 终结符确定 `unicode_value_size`，原样拷贝字节，
  并置位 `LIBLNK_LOCATION_INFORMATION_STRING_FLAG_LOCAL_PATH_IS_UNICODE`（`:881`）；
- 否则回退到 ANSI 偏移，按单字节扫描 `00` 终结符（`:767-776`），拷贝后不置位。

`string_flags` 逐字符串记录"这份字节是 UTF-16LE 还是 ANSI"，与 StringData 的
`data_string->is_unicode` 作用相同：都是读取期固化的编码事实。common path suffix
（`:1600-1710`）、network share name（`:1172-1277`）、device name、volume label 同理。

### 1.4 定长字符串数据块

EnvironmentVariablesLocation / IconLocation 等数据块含定长 260 字节 ANSI + 520 字节
UTF-16 两个字段（`liblnk/liblnk_strings_data_block.c:114-200`）。读取时在各自定长窗口内
找 NUL 终结符；Unicode 字段有效则优先采用（`is_unicode = 1`，`:271`），否则用 ANSI 字段
（`is_unicode = 0`，`:305`）。范围由结构体大小和终结符决定，同样与代码页无关。

### 1.5 代码页到底影响什么

`io_handle->ascii_codepage` 默认 `LIBLNK_CODEPAGE_WINDOWS_1252`
（`liblnk/liblnk_io_handle.c:94`），只能取 `liblnk_file_set_ascii_codepage` 白名单中的值
（`liblnk/liblnk_file.c:2253-2267`：ASCII、Windows 874/932/936/949/950/1250-1258）。

它**只**出现在转换调用中，例如：

```c
/* liblnk/liblnk_data_string.c:755-764（UTF-8 取值，UTF-16 及 size 变体同构） */
if( data_string->is_unicode != 0 )
{
        result = libuna_utf8_string_copy_from_utf16_stream( ... );   /* 不用代码页 */
}
else
{
        result = libuna_utf8_string_copy_from_byte_stream(
                  ..., ascii_codepage, ... );                        /* 只用在这里 */
}
```

结论：调用方的代码页选择**只影响 ANSI 字符串的可读表示**（UTF-8/UTF-16 输出内容）。
对 Unicode 字符串代码页被完全忽略；对字节范围、字段偏移、后续解析零影响。且由于原始字节
一直保留在 `data_string->data` / `location_information->local_path` 等缓冲区里，读取完成后
更换代码页再调 getter，会用新代码页对**同一份原字节**重新转换——证据基础不变。

---

## 2. 转换失败或来源冲突时的保留策略

报告区分三个层次：**原字节依据**（文件里实际有什么）、**可读表示**（按某代码页/UTF-16
转换出的文本）、**目标解析**（把多个路径来源拼成"目标"）。liblnk 的处理如下。

### 2.1 原字节依据：读取阶段永不丢失

- 读取只拷贝字节并记录 `is_unicode` / `string_flags`，不做转换，因此不存在"读取时解码失败"。
- 转换全部推迟到 getter。getter 失败返回 -1（如
  `liblnk_data_string_get_utf8_string` 在 libuna 失败时返回 -1，
  `liblnk/liblnk_data_string.c:765-776`），但 `data_string->data` 原字节仍在，
  换代码页或换 UTF-16 出口可重试。
- 调试输出先打印原始字节十六进制转储（`libcnotify_print_data`），再打印解码后的字符串
  （`liblnk/liblnk_data_string.c:316-374`），两条信息相互独立，解码失败不抹掉字节证据。

### 2.2 可读表示：路径字符串的宽容转换与显式报错

- 路径类 getter（relative path、working directory、local path、common path 等）在
  UTF-16 流转换时带 `LIBUNA_UTF16_STREAM_ALLOW_UNPAIRED_SURROGATE`
  （如 `liblnk/liblnk_data_string.c:1094`、`liblnk/liblnk_location_information.c:2334`），
  孤立代理项按 RFC 2279 式 6 字节 UTF-8 / UCS-2 透传，而不是转换失败——
  尽量让"文件里有的字节"都能映射为可读形式。
- 相对路径、工作目录在读取时就传入该标志（`liblnk/liblnk_file.c:1371`、`:1412`）。
- 真正无法转换时，公开 API 返回 -1 并设置错误；lnkinfo 在 getter 失败时直接报错退出
  （如 `lnktools/info_handle.c:1359-1368` "unable to retrieve local path"），
  **不会**用分析机器的默认编码去猜一份"看起来合理"的路径。值不存在（返回 0）与
  转换失败（返回 -1）在 API 层面严格区分。

### 2.3 来源冲突：固定优先级，不混合、不猜测

同一逻辑路径可能有多个来源，库的取舍规则是确定性的：

1. **LinkInfo 内部 ANSI vs Unicode**：Unicode 偏移非零即采用 Unicode 版本
   （`liblnk_location_information.c:795` 对 `:883` 的 `else if`），ANSI 字节仍留在文件里，
   但 getter 只暴露被选中的那一份，并用过 `string_flags` 记住它是什么编码。
2. **Local path = local path + common path suffix**：getter 拼接两段时各自按自己的
   `string_flags` 转换（`liblnk_location_information.c:2329-2444`），需要时在中间补
   `\` 分隔符（`:2360-2410`）。两段编码可以不同，转换互不影响。
3. **Local path vs network path vs relative path vs link target identifier**：
   库把它们作为**独立字段**分别暴露（`liblnk_file_get_utf8_local_path`、
   `..._network_path`、`..._relative_path`、`liblnk_file_copy_link_target_identifier_data`），
   不做跨来源合并或"解析出唯一目标"。shell item list 由 libfwsi 用调用方传入的同一代码页
   另行解析（`lnktools/info_handle.c:2276-2281`）。哪个来源可信、如何裁决，留给调用方；
   库保证每个来源的字节依据和编码事实都原样可查。

### 2.4 不用分析机器的默认解码补路径

- 库内代码页只有显式状态（默认 1252 + 白名单 setter），没有任何读取宿主 locale/
  控制台代码页来决定解码的路径。lnkinfo 的 `-codepage` 选项由用户显式给定
  （`lnktools/info_handle.c:321-406`），默认值同样是固定的 1252（`info_handle.c:217`），
  而非 `setlocale` 结果。
- 文件未提供的路径（如无 LocationInformation、无 relative path），getter 返回 0
  （"值不可用"），库与工具都不会用宿主环境拼出一份路径顶替。

---

## 3. 对取证消费的含义

- **引用字节证据时**：以"标志 + 计数/终结符"划定的原字节区间为准（StringData 为
  `偏移 + 2 + count×(is_unicode?2:1)`；LinkInfo 为偏移表 + NUL 扫描区间）。该区间
  跨代码页稳定，可作为哈希、比对、报告引用的固定锚点。
- **引用可读路径时**：必须同时记录所用代码页（或"Unicode 来源，代码页不适用"），
  因为同一 ANSI 字节序列在 1252 与 936 下可读表示不同。
- **做目标解析时**：本地路径、网络路径、相对路径、shell item 路径是并列证据；
  转换失败只封闭对应 getter，不污染其他来源，也不改变后续字段的解析位置。
