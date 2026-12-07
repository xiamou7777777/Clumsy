# 变更记录

## 0.3-process.1

基于上游 Clumsy 0.3（`d7c5fcfe`）。

### 新增

- 原生进程选择器：Apps / Background processes 分组，显示图标、名称、EXE 与 PID。
- 支持按应用名、EXE 文件名和 PID 的 Unicode 子串搜索，可刷新列表。
- 选择进程后自动生成只读 WinDivert 过滤规则并显示在 **Filtering** 中。
- 运行中约每 500 ms 刷新目标端点，跟随同一 PID 的重连与端口变化。
- 目标进程退出时自动停止弱网并提示重新选择。
- **Manual filter** 可恢复进入进程模式前的手工规则与预设。
- 进程模式下的状态提示：规则条数、无可匹配连接、读取失败、目标退出。
- 新增进程清单、过滤器、选择器、抓包四组自动化测试。
- 新增中文使用手册、界面截图、Word 图文手册与构建文档。

### 保持不变

- Lag、Drop、Throttle、Duplicate、Out of order、Tamper、Set TCP RST、Bandwidth。
- Inbound / Outbound 方向、Presets、`config.txt` 自定义预设、命令行参数。
- 上游 MIT 许可证与 WinDivert 2.2.0 签名驱动。

### 已知限制

- 数据包层无法直接按 PID 匹配，隔离基于连接表端点，非内核级绝对隔离。
- 回环、共享端口、部分 IPv6/双栈、广播/组播、代理或加速器流量可能不受影响。
- 仅提供 x64 构建。
