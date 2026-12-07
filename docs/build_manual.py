"""Build the Chinese Clumsy usage guide from screenshots of the native UI."""

import argparse
from pathlib import Path
from zipfile import ZipFile

from docx import Document
from docx.enum.table import WD_CELL_VERTICAL_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Cm, Inches, Pt, RGBColor
from docx.styles.style import ParagraphStyle
from PIL import Image


HERE = Path(__file__).resolve().parent
TITLE = "Clumsy 进程弱网测试使用手册"
DEFAULT_OUTPUT = HERE.parents[1] / "dist" / "clumsy-process-picker-x64" / f"{TITLE}.docx"
FILENAMES = ("01-main.png", "02-picker.png", "03-search.png", "04-lag.png")
NAVY = "173044"
TEAL = "005F69"
INK = "233442"
MUTED = "4D6273"
PALE = "EAF5F5"
RULE = "D7E2E9"


def color(text):
    return RGBColor.from_string(text)


def font(style, name="Microsoft YaHei", size=10.5, shade=INK, bold=False):
    style.font.name = name
    style.font.size = Pt(size)
    style.font.color.rgb = color(shade)
    style.font.bold = bold
    fonts = style.element.get_or_add_rPr().rFonts
    fonts.set(qn("w:eastAsia"), name)


def add_field(paragraph, instruction):
    field = OxmlElement("w:fldSimple")
    field.set(qn("w:instr"), instruction)
    run = OxmlElement("w:r")
    value = OxmlElement("w:t")
    value.text = "1"
    run.append(value)
    field.append(run)
    paragraph._p.append(field)


def cell_shade(cell, shade):
    shd = OxmlElement("w:shd")
    shd.set(qn("w:fill"), shade)
    cell._tc.get_or_add_tcPr().append(shd)


class Guide:
    def __init__(self, images):
        self.doc = Document()
        self.images = images
        self.figure_index = 0
        section = self.doc.sections[0]
        section.page_width, section.page_height = Cm(21), Cm(29.7)
        section.top_margin, section.bottom_margin = Cm(1.65), Cm(1.5)
        section.left_margin = section.right_margin = Cm(1.65)
        section.header_distance, section.footer_distance = Cm(0.65), Cm(0.65)

        def style(key):
            result = self.doc.styles[key]
            assert isinstance(result, ParagraphStyle)
            return result

        font(style("Normal"))
        fmt = style("Normal").paragraph_format
        fmt.line_spacing = 1.25
        fmt.space_after = Pt(6)
        font(style("Title"), size=29, shade=NAVY, bold=True)
        font(style("Subtitle"), size=12, shade=MUTED)
        font(style("Heading 1"), size=23, shade=NAVY, bold=True)
        font(style("Heading 2"), size=13, shade=TEAL, bold=True)
        font(style("Caption"), size=9, shade=MUTED)
        style("Heading 1").paragraph_format.space_before = Pt(2)
        style("Heading 1").paragraph_format.space_after = Pt(11)
        style("Heading 2").paragraph_format.space_before = Pt(9)
        style("Heading 2").paragraph_format.space_after = Pt(4)
        style("Caption").paragraph_format.space_before = Pt(3)
        style("Caption").paragraph_format.space_after = Pt(9)
        core = self.doc.core_properties
        core.title, core.subject = TITLE, "Windows x64 · Process Picker · 游戏弱网 QA"
        core.author = "Clumsy 进程弱网版"
        core.language = "zh-CN"
        header = section.header.paragraphs[0]
        self.small(header, "CLUMSY  /  PROCESS PICKER                                      WINDOWS x64  ·  游戏 QA")
        footer = section.footer.paragraphs[0]
        footer.alignment = WD_ALIGN_PARAGRAPH.RIGHT
        self.small(footer, "CLUMSY 0.3  ·  使用手册    /    ")
        add_field(footer, "PAGE")

    @staticmethod
    def small(paragraph, text):
        run = paragraph.add_run(text)
        run.font.size = Pt(8)
        run.font.color.rgb = color(MUTED)

    def paragraph(self, text):
        return self.doc.add_paragraph(text)

    def item(self, label, text):
        paragraph = self.doc.add_paragraph()
        paragraph.add_run(label + "　").bold = True
        paragraph.add_run(text)
        return paragraph

    def kicker(self, text):
        paragraph = self.doc.add_paragraph()
        paragraph.paragraph_format.keep_with_next = True
        paragraph.paragraph_format.space_after = Pt(5)
        run = paragraph.add_run(text)
        run.bold = True
        run.font.color.rgb = color(TEAL)
        run.font.size = Pt(10)
        return paragraph

    def page(self, index, title):
        kicker = self.kicker(f"操作手册  /  {index:02d}")
        kicker.paragraph_format.page_break_before = True
        self.doc.add_heading(title, level=1)

    def heading(self, text):
        self.doc.add_heading(text, level=2)

    def figure(self, filename, caption, height=4.6):
        path = self.images.get(filename)
        if not path:
            return
        with Image.open(path) as image:
            image_width, image_height = image.size
        self.figure_index += 1
        paragraph = self.doc.add_paragraph()
        paragraph.alignment = WD_ALIGN_PARAGRAPH.CENTER
        paragraph.paragraph_format.keep_with_next = True
        paragraph.paragraph_format.space_before = Pt(6)
        paragraph.paragraph_format.space_after = Pt(0)
        image_width_inches = min(6.86, height * image_width / image_height)
        shape = paragraph.add_run().add_picture(str(path), width=Inches(image_width_inches))
        shape._inline.docPr.set("descr", caption)
        paragraph = self.doc.add_paragraph(f"图 {self.figure_index:02d}　{caption}", style="Caption")
        paragraph.alignment = WD_ALIGN_PARAGRAPH.CENTER

    def table(self, headers, rows, widths):
        table = self.doc.add_table(rows=1, cols=len(headers))
        table.style = "Table Grid"
        table.autofit = False
        for index, width in enumerate(widths):
            table.columns[index].width = Cm(width)
        for row_idx, values in enumerate([headers, *rows]):
            row = table.rows[0] if row_idx == 0 else table.add_row()
            row_props = row._tr.get_or_add_trPr()
            row_props.append(OxmlElement("w:cantSplit"))
            if row_idx == 0:
                row_props.append(OxmlElement("w:tblHeader"))
            for index, value in enumerate(values):
                cell = row.cells[index]
                cell.width = Cm(widths[index])
                cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
                paragraph = cell.paragraphs[0]
                paragraph.paragraph_format.space_before = Pt(4)
                paragraph.paragraph_format.space_after = Pt(4)
                run = paragraph.add_run(value)
                run.font.size = Pt(9.5)
                if row_idx == 0:
                    cell_shade(cell, TEAL)
                    run.bold = True
                    run.font.color.rgb = color("FFFFFF")
                elif row_idx % 2 == 0:
                    cell_shade(cell, "F2F6F8")
        borders = OxmlElement("w:tblBorders")
        for edge in ("top", "left", "bottom", "right", "insideH", "insideV"):
            border = OxmlElement(f"w:{edge}")
            border.set(qn("w:val"), "single")
            border.set(qn("w:sz"), "4")
            border.set(qn("w:color"), RULE)
            borders.append(border)
        table._tbl.tblPr.append(borders)

    def callout(self, title, text):
        table = self.doc.add_table(rows=1, cols=1)
        cell = table.cell(0, 0)
        cell_shade(cell, PALE)
        paragraph = cell.paragraphs[0]
        paragraph.paragraph_format.space_before = Pt(7)
        paragraph.paragraph_format.space_after = Pt(7)
        paragraph.add_run(title + "  ").bold = True
        paragraph.add_run(text)


def build(images):
    g = Guide(images)
    g.kicker("实操手册  /  01")
    g.doc.add_paragraph(TITLE, style="Title")
    g.doc.add_paragraph("Windows x64 · Process Picker · 延迟与丢包对照", style="Subtitle")
    g.paragraph("适合需要验证游戏在高延迟、丢包或重连时表现的测试人员。先选真正联网的游戏进程，再开启一项弱网效果；不要把整机当作试验目标。")
    g.heading("开始前：解压并启动")
    g.item("01", "完整解压新版 ZIP。clumsy.exe、WinDivert.dll、WinDivert64.sys、config.txt 应在同一文件夹，不能只拷贝 EXE，也不建议从压缩包内直接运行。")
    g.item("02", "如有旧版正在运行，先点 Stop 并退出。启动游戏并进入能与远端服务器交互的场景，再右键 clumsy.exe → 以管理员身份运行。")
    g.figure("01-main.png", "Clumsy 主窗口：Choose process… 用于选进程，Filtering 用于查看自动生成的规则。", 4.2)
    g.callout("测试顺序", "选目标 → 查看规则 → 配置一项效果 → Start → 对比游戏和其他应用 → Stop。")

    g.page(2, "在列表中找到真正的游戏进程")
    g.item("打开选择器", "点 Choose process…。Apps 是有可见应用窗口的进程；Background processes 包含无可见窗口的进程，不代表它没有网络。后台组默认折叠，可点组标题旁的箭头。")
    g.item("搜索和刷新", "Search 支持应用名、EXE 文件名或 PID，不区分大小写；中文名称也可搜索。搜索跨两组。若游戏刚启动或重新打开，点 Refresh 更新列表。")
    g.figure("02-picker.png", "原生进程选择器：显示分组、程序图标、可执行文件名和 PID。", 4.7)
    g.item("确认目标", "看 Executable 和 PID，而不是只认图标。双击结果或点 Select 提交；Cancel 保留原目标。同名实例可在任务管理器「详细信息」用 PID 核对。")
    g.callout("为什么要看 PID", "同一游戏的启动器、主程序和辅助进程可能都有相似名字或图标。选的是一个进程，不会自动把它们全部合并。")

    g.page(3, "示例 A：给游戏配置 300 ms 延迟")
    g.item("1. 找主进程", "以 SilverPalace 为例，在 Search 输入 SilverPalace，选择 Executable 为 SilverPalaceClient-Win64-Shipping.exe 的运行实例，不要选 Launcher。实际 EXE 名或 PID 以本机为准。")
    g.figure("03-search.png", "筛选结果：主进程（示例 PID 4820）与启动器（示例 PID 5736）是两个目标。", 4.4)
    g.item("2. 核对规则", "回到主窗口，确认顶部显示目标 EXE 和 PID。Filtering 会自动填入只读规则。若显示 false 且状态提示没有符合条件的连接，先在游戏里进入联机并发起一次服务器交互。")
    g.item("3. 配置 Lag", "只勾选 Lag，保留 Inbound（入站）和 Outbound（出站），在 Delay(ms) 填 300。已有联机基线后，点 Start 并重复相同操作。此设置对命中的双向数据包分别加延迟，不是把游戏 Ping 设为 300 ms。")
    g.item("4. 对照恢复", "让浏览器打开同一网页做对照，同时记录游戏的响应或游戏内 Ping（如果提供）。点 Stop 后再重复一次，确认停用后的表现。")

    g.page(4, "示例 B：单独测试 10% 丢包")
    g.figure("04-lag.png", "点击 Start 前的参数：已选目标进程，Lag 双向均开启，Delay(ms) 为 300。", 3.8)
    g.item("切换效果", "完成延迟测试后点 Stop（运行时 Start 会变为 Stop），取消 Lag，只勾选下一行 Drop。保留 Inbound 与 Outbound，把 Chance(%) 填 10，再点 Start。10% 是命中包被随机丢弃的概率，短时间观察值不一定正好是 10%。")
    g.heading("同场景做三段对照")
    g.table(
        ("阶段", "对游戏做什么", "记录什么"),
        [
            ("基线（未 Start）", "在同一联机场景重复一次固定操作", "响应耗时、Ping（若提供）、浏览器表现"),
            ("弱网（单一效果）", "重复同动作；观察重试、卡顿或重连提示", "响应变化、重连是否成功、浏览器是否同时变化"),
            ("恢复（点 Stop）", "再次重复；如果断线，恢复后再重连", "是否回到基线；记录本轮是否可复现"),
        ],
        (3.6, 6.8, 7.3),
    )
    g.paragraph("建议一次只开一个效果，保持场景和操作相同。可以按「日期 / 目标 EXE 与 PID / 方向 / 参数 / 基线 / 弱网 / 恢复」记录，避免把一次偶发卡顿当结论。")
    g.paragraph("记录示例（虚构）：PID 4820，双向 Lag 300 ms；同一联机操作基线正常 → 弱网时游戏响应变慢、浏览器未见变化 → Stop 后游戏恢复。")

    g.page(5, "常见问题与隔离边界")
    g.table(
        ("遇到的情况", "下一步"),
        [
            ("搜索不到游戏", "先确认游戏已启动，点 Refresh，再搜 EXE 的一部分或 PID；检查后台组。受保护或无权限访问的进程可能不列出。"),
            ("Filtering 显示 false", "若提示无符合条件的连接，可 Start 等待并在游戏里产生联机流量；若提示读取失败，观察状态并重新选进程，不要手工用宽规则替代。"),
            ("游戏重启后无效果", "退出游戏会自动停止。重新启动后，即使 EXE 同名也可能是新 PID，应重新打开选择器并重新选。相同 PID 内的换端口会自动刷新。"),
            ("Start 失败或驱动报错", "确认以管理员身份运行、WinDivert 文件与 EXE 同目录，先关闭其他 Clumsy 实例。记录底部状态和错误码；不要关闭系统安全策略。"),
            ("游戏或其他应用表现异常", "先 Stop。确认不是 Manual filter、不是选错进程；排查游戏是否经代理、加速器或另一进程代发。再单开一项效果复测。"),
        ],
        (4.35, 13.35),
    )
    g.heading("哪些流量通常不会被处理？")
    g.paragraph("TCP 按双端地址和端口匹配，UDP 仅处理未被其他 PID 共用的本地端口。无法确认归属的包直接放行；本机回环、共享端口及部分广播、组播或代理流量可能不受影响。这不是内核级绝对 PID 隔离，不适合作为整机带宽压测工具。")
    g.heading("手册里的截图与测试口径")
    g.paragraph("截图由本版原生界面在测试夹具中渲染；进程、PID、地址和规则为教学示例，未用游戏或驱动执行截图中的网络测试，也不代表游戏的实测质量。使用前请以真实测试机为准。")
    g.paragraph("维护参考：Clumsy 官方 0.3（d7c5fcfe）及随包 PROCESS-MODE.zh-CN.md。")
    return g.doc


def verify(path, expected_count):
    with ZipFile(path) as archive:
        if archive.testzip() is not None:
            raise RuntimeError("Corrupt DOCX archive")
        embedded = [name for name in archive.namelist() if name.startswith("word/media/")]
        if not 1 <= len(embedded) <= expected_count:
            raise RuntimeError("Missing image assets")
    doc = Document(path)
    if len(doc.inline_shapes) != expected_count or len(doc.tables) != 4:
        raise RuntimeError("Unexpected figure or table count in generated guide")
    for shape in doc.inline_shapes:
        if not shape._inline.docPr.get("descr"):
            raise RuntimeError("Figure lacks alternative text")
    for heading in (TITLE, "示例 A：给游戏配置 300 ms 延迟", "示例 B：单独测试 10% 丢包"):
        if not any(p.text == heading for p in doc.paragraphs):
            raise RuntimeError(f"Heading not found: {heading}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--images", type=Path, default=HERE / "screenshots")
    parser.add_argument("--from-bmp", type=Path, help="convert freshly rendered BMPs to the screenshot PNGs")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--require-all", action="store_true", help="fail if any planned screenshot is missing")
    args = parser.parse_args()
    if args.from_bmp is not None:
        inputs = {name: args.from_bmp / Path(name).with_suffix(".bmp") for name in FILENAMES}
        if not all(path.is_file() for path in inputs.values()):
            parser.error("Run the manual-captures build target before converting screenshots.")
        args.images.mkdir(parents=True, exist_ok=True)
        for name, path in inputs.items():
            with Image.open(path) as image:
                image.convert("RGB").save(args.images / name, optimize=True)
    images = {name: args.images / name for name in FILENAMES if (args.images / name).is_file()}
    missing = [name for name in FILENAMES if name not in images]
    if not images or (args.require_all and missing):
        parser.error("Missing screenshots: " + ", ".join(missing))
    for path in images.values():
        with Image.open(path) as image:
            image.verify()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    build(images).save(args.output)
    verify(args.output, len(images))
    print(f"Validated {args.output.resolve()} ({len(images)} embedded screenshots)")
    if missing:
        print("Not embedded (no file): " + ", ".join(missing))


if __name__ == "__main__":
    main()
