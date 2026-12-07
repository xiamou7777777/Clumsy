# 构建、测试与打包

本页说明如何在 Windows 上从源码构建 x64 版本、运行测试、重新生成截图和 Word 手册。

## 1. 环境要求

- Windows 10 / 11 x64。
- x64 MinGW-w64 GCC，需包含 `windres`，并支持 `-mcrtdll=msvcrt-os`
  （WinLibs 或 MSYS2 的 mingw-w64 工具链均可）。
- `mingw32-make`。
- Python 3（仅重新生成 Word 手册时需要 `python-docx` 和 `Pillow`）。

仓库已包含 `external/` 下的 IUP 3.30 与 WinDivert 2.2.0（A/B/C 三个签名版本），
无需额外下载依赖。

验证工具链：

```powershell
gcc -dumpmachine        # 应输出 x86_64-w64-mingw32
windres --version
mingw32-make --version
```

## 2. 编译与测试

在仓库根目录执行：

```powershell
mingw32-make -f Makefile.win64 test
mingw32-make -f Makefile.win64
```

- `test` 编译并运行四组测试：进程清单、过滤器、进程选择器、抓包逻辑。
- 默认目标 `package` 生成 `clumsy.exe`，并把 EXE、WinDivert DLL/SYS、许可证
  和 `PROCESS-MODE.zh-CN.md` 复制到 `../dist/clumsy-process-picker-x64/`。

测试覆盖：

| 测试 | 覆盖内容 |
| --- | --- |
| `test_process_inventory` | 进程枚举、Unicode 名称/路径搜索、PID 匹配、图标与句柄 |
| `test_process_filter` | 过滤器编译、TCP 五元组、UDP 共用端口、方向与地址约束 |
| `test_process_picker` | 对话框分组、搜索、刷新、图标、选择与取消 |
| `test_process_capture` | 抓包循环、归属复查、未知归属放行、目标退出 |

测试使用 WinDivert 的用户态 DLL 与 Windows 原生套接字，不启动驱动，也不需要管理员权限。
实际游戏的端到端验收仍需在具备管理员权限的测试机上完成。

## 3. 重新生成界面截图

截图工具只在隐藏的独立桌面上渲染本程序自己的演示窗口，不启用网络模块、不抓包：

```powershell
mingw32-make -f Makefile.win64 manual-captures
```

输出位于 `build/process-x64/*.bmp`。

## 4. 重新生成 Word 手册

```powershell
python -X utf8 -m pip install python-docx Pillow
python -X utf8 docs/build_manual.py --require-all --from-bmp build/process-x64
```

生成 `dist/clumsy-process-picker-x64/Clumsy 进程弱网测试使用手册.docx`。
如果只修改文字、复用已有截图，可省略 `--from-bmp`：

```powershell
python -X utf8 docs/build_manual.py --require-all
```

## 5. 打包发行

```powershell
mingw32-make -f Makefile.win64
Compress-Archive -Path ..\dist\clumsy-process-picker-x64\* `
  -DestinationPath ..\dist\clumsy-process-picker-x64.zip -Force
```

发行目录应包含：

```text
clumsy.exe
WinDivert.dll
WinDivert64.sys
config.txt
PROCESS-MODE.zh-CN.md
LICENSE-Clumsy.txt
LICENSE-WinDivert.txt
Clumsy 进程弱网测试使用手册.docx
```

## 6. 旧构建方式

仓库根目录的 `build.zig` 是上游基于 Zig 的旧构建脚本，读取
`external/WinDivert-2.2.0-{A,B,C}`，需要相应版本的 Zig 和 Windows SDK。
本版日常构建、测试和打包以 `Makefile.win64` 为准。
