# ClipVault

[English](README.md) | 简体中文

一个 Windows 剪贴板保管箱，用 [CUI](https://yappologistic.github.io/CUI/) 重写：
想法和原来的 WPF 版一样，代码换成 C99，界面由 CUI 自带的渲染器绘制。
整个程序——窗口、字体、每一个控件、两套语言——是一个 **432 KB** 的可执行文件，
零运行时、零依赖。

![ClipVault，深色](docs/shot-dark.png)

![ClipVault，浅色](docs/shot-light.png)

程序内置英文和简体中文：点标题栏的地球图标、在设置里切换，或者在命令面板里切换，
选择会被记住。

![ClipVault 中文界面](docs/shot-zh.png)

![中文设置面板](docs/shot-zh-settings.png)

## 它做什么

- 监视 Windows 剪贴板，把你复制的东西留下来：文字、链接、代码、颜色、图片、文件列表。
- 按内容给每条分类（文本 / 代码 / 链接 / 颜色 / 图片 / 文件），所以侧边栏那些分类
  是真的过滤器，不是摆设。
- 边打字边搜，全库即时过滤。置顶的条目浮在最上面。
- 预览面板：全文、代码用等宽字体排版、图片直接显示、颜色给出色块和深浅阶梯、
  文件列表给出路径。
- `Enter` 把选中的条目复制回剪贴板，删除后可以在提示条里点「撤销」。
- 七种强调色、浅色 / 深色 / 跟随系统主题；挂了中日韩字体兜底，复制来的中文能正常显示。
- 全界面中文或英文——包括「4 分钟前」这类相对时间。首次启动跟随 Windows 界面语言。

## 快捷键

| 按键 | 作用 |
|---|---|
| `Ctrl K` | 命令面板 |
| `Ctrl F` | 搜索 |
| `↑` / `↓` | 在条目间移动 |
| `Enter` | 把选中的条目复制回去 |
| `Ctrl P` | 置顶 / 取消置顶 |
| `Del` | 删除（可撤销） |
| `Ctrl ,` | 设置 |
| `Esc` | 清空搜索 |

命令面板里还有「切换语言」；`ClipVault.exe --lang zh` 可以直接以中文启动，
并且不改动已保存的设置（英文用 `--lang en`）。

## 跑起来

需要 Windows 10/11、Visual Studio 2022（含「使用 C++ 的桌面开发」）和 CMake 3.14+。

```sh
git clone https://github.com/yappologistic/CUI.git vendor/CUI   # 只需一次
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
./build/Release/ClipVault.exe
```

`ClipVault.exe --demo` 打开第二个库，带示例条目，和你的真实数据完全隔离。
`--settings` 直接打开设置对话框。

数据在 `%LOCALAPPDATA%\ClipVault`：`clips.db`（条目）和 `settings.ini`（设置）。
旧 WPF 版的 `clipvault.db` 原样保留，不会被碰。

## 代码结构

| 文件 | 内容 |
|---|---|
| `src/app.c` | 界面：标题栏、侧边栏、虚拟列表、预览面板、设置、命令面板 |
| `src/clip_store.c` | 存储：磁盘上的记录日志、去重、容量上限、分类、格式化 |
| `src/i18n.c` | 两张字符串表；所有可见文案，包括 printf 格式串 |
| `src/clip_capture_win32.c` | 剪贴板轮询、DIB → RGBA 缩略图、来源应用、平台路径、系统语言 |
| `src/main.c` | 解析参数，然后调 `clipvault_run` |
| `tests/test_store.c` | 存储、去重、持久化、上限、清空——不涉及窗口 |

几处值得说明的取舍：

- **主循环轮询剪贴板序号。** Windows 每次复制都会把计数器加一，所以空闲时程序每秒
  四次只读一个整数，只有真变化了才去开剪贴板。节拍靠 `cui_request_wakeup` 定。
- **列表是虚拟的。** `cui_virtual_list` 只构建屏幕上那几行，3000 条的库滚起来和
  10 条一样。
- **同样的内容复制两次是「置顶」，不是多一行。** 按内容哈希去重，命中就移到最前，
  此时连文件日志都不重写。
- **图片存 360 px 缩略图**，抓取时做盒式滤波，以 RGBA 存在同一条记录里。复制一张 4K
  截图约占 400 KB，不是 30 MB。
- **存储是 append-only 记录日志**，不是 SQLite。一条记录是
  `长度 + 定长头 + 正文 + 来源 + 缩略图`；删除、置顶、清空会通过临时文件重写整份。
  搜索是对内存里条目的不区分大小写扫描，满库也在 1 ms 以内——代价是没有全文索引，
  换来的是零依赖、零迁移。

界面遵循 CUI 的设计规则：中性底色、用细线代替阴影、强调色只花在选中行和一个主按钮上、
4 pt 间距、一条缓动曲线。

## 测试

```sh
ctest --test-dir build -C Release --output-on-failure
```

56 项断言，覆盖存储和字符串表：分类、格式化、去重、置顶、容量上限、删除与撤销、
图片的两种尺寸、保留置顶项的清空，以及同一个时间点在两种语言下的渲染结果。

`tools/sample-clipboard.py` 会往剪贴板里放一张渐变图，没有截图工具也能试图片捕获。

## 还没做的

- 没有全局热键，没有托盘图标：窗口必须开着。两者都要 Win32 hook，而 CUI 没有封装，
  与其做一半不如留到第二遍。
- 图片能预览，但还不能写回剪贴板（需要 DIB 编码器；缩略图的 RGBA 其实已经有了）。
- 旧 WPF 版的库没有迁移。同一个文件夹，不同的文件。
