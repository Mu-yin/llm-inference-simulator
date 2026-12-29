"""Generate the course design document from validated results."""

import csv
import json
from pathlib import Path

from docx import Document
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Inches, Mm, Pt, RGBColor

ROOT = Path(__file__).resolve().parents[1]
DATA = json.loads((ROOT / "results/final/overview.json").read_text(encoding="utf-8"))
doc = Document()
doc.core_properties.title = "大模型推理引擎仿真系统及其性能优化"
doc.core_properties.author = ""
section = doc.sections[0]
section.top_margin, section.bottom_margin = Mm(19), Mm(18)
section.left_margin = section.right_margin = Mm(17.85)
section.page_width, section.page_height = Mm(210), Mm(297)
section.header_distance, section.footer_distance = Mm(8), Mm(9)
for name, size, bold in (("Normal", 11, False), ("Title", 23, True), ("Heading 1", 18, True),
                         ("Heading 2", 13, True), ("Subtitle", 12, False)):
    style = doc.styles[name]
    style.font.name = "Microsoft YaHei"
    style.font.size = Pt(size)
    style.font.bold = bold
    style.font.color.rgb = RGBColor.from_string("132D43")
    style.element.get_or_add_rPr().rFonts.set(qn("w:eastAsia"), "Microsoft YaHei")
    style.paragraph_format.space_after = Pt(6)
    style.paragraph_format.line_spacing = 1.14
    properties = style.element.get_or_add_pPr()
    for border in properties.findall(qn("w:pBdr")):
        properties.remove(border)
doc.styles["Subtitle"].font.italic = False
doc.styles["Heading 2"].font.color.rgb = RGBColor.from_string("006D63")
doc.styles["Heading 2"].paragraph_format.space_before = Pt(10)
doc.styles["Heading 1"].paragraph_format.space_before = Pt(0)
doc.styles["Normal"].paragraph_format.line_spacing = Pt(18)
head = section.header.paragraphs[0]
run = head.add_run("C++ 课程大作业     /     大模型推理引擎仿真系统及其性能优化")
run.font.color.rgb = RGBColor.from_string("496579")
run.font.size = Pt(9)
foot = section.footer.paragraphs[0]
foot.alignment = 2
label = foot.add_run("技术设计文档      /      ")
label.font.size = Pt(9)
label.font.color.rgb = RGBColor.from_string("496579")
field = OxmlElement("w:fldSimple")
field.set(qn("w:instr"), "PAGE")
foot._p.append(field)


def text(s):
    doc.add_paragraph(s)


def page(s):
    doc.add_heading(s, 1).paragraph_format.page_break_before = True


def heading(s):
    number, _, title = s.partition("　")
    doc.add_heading(title if number.isdigit() else s, 2)


def code(s):
    p = doc.add_paragraph()
    p.paragraph_format.line_spacing = Pt(15)
    p.paragraph_format.left_indent = Mm(3)
    p.paragraph_format.keep_together = True
    p.paragraph_format.space_before = Pt(3)
    shade = OxmlElement("w:shd")
    shade.set(qn("w:fill"), "EAF1F7")
    p._p.get_or_add_pPr().append(shade)
    r = p.add_run(s)
    r.font.name = "Consolas"
    r.font.size = Pt(10)


def source(path, *numbers):
    lines = (ROOT / path).read_text(encoding="utf-8").splitlines()
    start = min(len(lines[n-1]) - len(lines[n-1].lstrip()) for n in numbers)
    code("\n".join(f"{n:>3}  {lines[n-1][start:]}" for n in numbers))


def table(columns, rows, widths, numeric=1):
    t = doc.add_table(rows=1, cols=len(columns))
    t.autofit = False
    for col, width in zip(t.columns, widths):
        col.width = Inches(width)
    t.rows[0]._tr.get_or_add_trPr().append(OxmlElement("w:tblHeader"))
    for i, values in enumerate([columns, *rows]):
        row = t.rows[0] if i == 0 else t.add_row()
        row._tr.get_or_add_trPr().append(OxmlElement("w:cantSplit"))
        for j, (cell, value) in enumerate(zip(row.cells, values)):
            cell.width = Inches(widths[j])
            shade = OxmlElement("w:shd")
            shade.set(qn("w:fill"), "18384D" if i == 0 else "EDF3F4" if i % 2 else "F7F9FA")
            cell._tc.get_or_add_tcPr().append(shade)
            p = cell.paragraphs[0]
            p.paragraph_format.space_after = Pt(3.5)
            p.paragraph_format.space_before = Pt(3.5)
            p.paragraph_format.line_spacing = Pt(15)
            if j >= numeric:
                p.alignment = 2
            r = p.add_run(str(value))
            r.font.size = Pt(10)
            if i == 0:
                r.bold = True
                r.font.color.rgb = RGBColor(255, 255, 255)


policy = {"fcfs": "FCFS", "static": "静态批处理", "continuous": "连续批处理"}
mixed = [r for r in DATA["baseline"] if r["scenario"] == "mixed"]
fixed = [r for r in DATA["native"] if r["mode"] == "fixed"]
kv = DATA["kv"]
adaptive = next(r for r in DATA["adaptive"] if r["scenario"] == "mixed" and r["case"] == "adaptive_both")
charged = next(r for r in DATA["qubo"] if r["mode"] == "charged")
optima = sum(int(r["optimal"]) for r in DATA["solver"])

doc.add_paragraph("大模型推理引擎仿真系统及其性能优化", "Title")
doc.add_paragraph("技术设计文档　　题目二　　C++17 离散事件仿真与本地模型验证", "Subtitle")
heading("1　问题背景与目标")
text("模型先处理全部输入 token，建立键值缓存（KV Cache），再逐个生成输出 token。请求的输入和输出长度相差很大。先结束的请求可以释放缓存，长请求继续使用同一设备。如果等待整批结束才补入下一条请求，空出的计算位置无法及时利用。若过度合并请求，一轮计算耗时也会上升，用户看到的生成间隔可能变长。")
text("本系统使用 C++17 实现离散事件仿真。一次实验可以替换批处理规则、入批策略或执行后端。以 120 条混合请求为例，连续批处理的仿真吞吐量为静态的 2.42 倍，代价是平均每 token 生成时延从 1.26 ms 上升至 2.16 ms。")
heading("2　系统结构")
table(["模块", "职责"], [
    ("请求与负载", "Request 保存输入，RequestState 管理每次运行的进度、暂停与恢复。"),
    ("离散事件引擎", "Engine 推进时钟、调度队列并通过 KVCacheManager 校验每条请求的缓存。"),
    ("调度策略", "BatchingPolicy 决定能否补位，AdmissionPolicy 决定接纳哪些请求。"),
    ("执行后端", "使用预设公式、真机校准模型或 llama.cpp 逐批执行。"),
    ("结果与展示", "记录汇总、请求级时间和逐轮事件，支持离线时间轴和数据复验。")
], [1.50, 5.36], numeric=2)
heading("3　请求生命周期")
text("请求依次经历到达、等待、接纳、Prefill、Decode 和完成。每轮收集已到达请求，先给每条正在解码的序列安排一个 token，再用剩余预算处理已有 Prefill 和队首请求。系统跳过空闲时段，执行后端按 Decode、Prefill 顺序返回耗时。")
text("Prefill 完成输入后产生首 token。其余 O−1 个 token 由逐轮 Decode 产生。最后一个输出直接返回，完整序列最多占用 P+O−1 个 KV 槽位。每个阶段先计入读取后新增的 KV，再释放已结束序列。")
text("吞吐为输出总数除以首到达至末完成的秒数。TTFT 为到达到首 token 的时长。TPOT 为首尾间隔除以 O−1，按 O>1 的请求取均值。")

heading("阅读路径")
text("第 2–4 页结合源码解释对象、协作和四轮执行。第 5–7 页给出指标口径、资源策略、QUBO 与校准方法。第 8–10 页比较仿真、策略和真机结果。第 11 页列出复现命令。第 12 页介绍运行期间接收外部请求的在线模式。")

from design_sections import architecture, verification

architecture(page, heading, text, table, source, code)
page("06　调度策略与资源约束")
heading("4　同一请求流的三种基线")
table(["策略", "接纳规则", "三请求耗时（μs）"], [
    (policy[r["policy"]], rule, r["makespan_us"])
    for r, rule in zip(DATA["demo_summary"], ("上一个请求完成后接纳。", "同批全部完成后接纳。", "每轮检查空位并补入。"))
], [1.49, 3.57, 1.80], numeric=2)
text("演示配置的批上限为 2，KV 容量为 11，单轮预算为 10。第 1、2 条请求同时到达，第 3 条在 300 μs 到达。第 2 条于 1204 μs 完成。连续批处理在同一时刻接纳第 3 条，同时让第 1 条继续 Decode。")
heading("5　输出未知与 KV 分配")
text("最大长度策略用每条请求的输出上限预留。按需策略在每次 Decode 前申请一个新槽位。预测策略按最近 128 条已完成请求的 P90 预留，冷启动用 32，始终受输出上限约束。所有未知长度策略通过生成到达停止条件完成请求。已知真实长度的策略提供理想参考。")
text("空间不足时暂停部分在途请求，释放其缓存并保留生成进度。最早入批的活跃请求独自推进，结束后再恢复暂停请求。恢复时重算丢失的输入和已生成的上下文。重算占用轮预算和仿真时间，详细轨迹校验无重复输出。")
heading("6　分块 Prefill 和自适应")
text("长输入拆分到多轮后，其他请求可在块间生成 token。目标间隔设为 2000 μs。有 Decode 时，若上一轮 Prefill 用时超过扣除解码后的目标余量，本轮 Prefill 预算上限为 64，否则按等待数是否超过 4 选 256 或 128。若上轮 Decode 超过 1500 μs，新接纳上限从 12 降到 8。在途请求继续执行。")
text("每条请求从首 token 到完成的时长分为自身参与的 Decode、其他 Decode、其他请求的 Prefill、自身重算及计入时钟的规划时间。暂停期间继续累计。用逐轮记录独立复算各项，再检查总和。")

heading("通过虚函数替换策略、后端和时钟")
text("BatchingPolicy 决定能否补位，AdmissionPolicy::plan 根据候选快照返回编号。ExecutionBackend::execute 接收批次并返回耗时。EngineClock::advanceTo 推进时间。时钟和后端各有接口，因此使用虚拟时钟时也可以回放校准耗时。")
text("Mu-yin/llm-inference-simulator（abe90ca）提供请求封装、入批策略和离线 QUBO 设计。CangLing-Cerulean 版本（ea0a294）提供仿真引擎、在线规划与实测后端。")
page("07　QUBO 与真实耗时模型")
heading("7　QUBO 接纳候选批")
text("从队首取至多 6 条候选。二元变量 x(i,b) 表示请求 i 进入批 b。首批收益为 (1+等待微秒/5000)/(1+预测输出/128)，次批减半，延期为零。负收益近似等待代价。惩罚系数 λ 取所有首批收益之和加 1。")
text("以最小化负收益为目标。对每项资源 r 和候选批 b 加惩罚 λ(Σᵢ cᵢᵦᵣxᵢᵦ + sᵦᵣ − Cᵦᵣ)²，资源包括请求数、单轮处理 token 与 KV 槽位。再对同一请求的 xᵢ₀xᵢ₁ 加惩罚。将非负松弛量按整数权重编码后导出上三角矩阵，常数项单列。")
text("退火从贪心可行解开始，在三种选择中搜索，解析消去松弛量。执行前检查资源，只落实首批，余位按 FIFO 补齐。次批按满容量估计，下一轮重算。队首等待满 200 ms 或等待恢复时直接用 FIFO。")
text(f"手算例的 64 种组合和运行时 6 个候选的 4096 种组合均通过能量核对。40 个小例全部可行，{optima} 个命中精确最优。计入求解开销后，混合负载的平均总时延相对贪心的配对中位变化为 {charged['mean_latency_ms_change']:+.2%}。")
text("独立的离线 QUBO 将四条请求分两批，穷举 22 个二元变量的全部组合，用 8 个可行方案复核。B、D 同批后再运行 A、C 最快，平均完成时间为 14.171 ms。")
heading("8　校准阶段耗时")
text("原始 Prefill 耗时为 250+4×输入 token 总量，Decode 耗时为 750+Σ(90+⌊上下文长度/32⌋)，单位为微秒。RTX 5060 Laptop 上用 Qwen2.5-0.5B-Instruct Q4_K_M 和 llama.cpp Vulkan 记录同步完成的每阶段时间。")
text("校准特征包括序列数、输入 token 总数、已有上下文总数、注意力对数和最长序列长度。对每个阶段分别拟合非负系数。每组配置单独预热并测 5 次，取中位数作真值。训练和验证按配置划分，重复样本不跨集合。")
table(["阶段", "留出配置", "预设 MAPE", "校准 MAPE", "校准 P90"],
      [(r["phase"], r["test_configurations"], *(f"{float(r[k]):.1%}" for k in
        ("baseline_mape", "calibrated_mape", "calibrated_p90"))) for r in DATA["calibration"]],
      [1.27, 1.20, 1.45, 1.45, 1.49])

page("08　仿真对照与调度结果")
heading("9　吞吐与时延")
text("种子 42，120 条混合请求，KV 8192，每轮预算 1536，预设耗时，共生成 6353 个 token。")
table(["策略", "吞吐（token/s）", "平均 TTFT（ms）", "平均 TPOT（ms）", "P99 总时延（ms）"],
      [(policy[r["policy"]], f'{float(r["throughput_tok_s"]):,.0f}', f'{float(r["mean_ttft_ms"]):.0f}',
        f'{float(r["mean_tpot_ms"]):.2f}', f'{float(r["p99_latency_ms"]):.0f}') for r in mixed],
      [1.24, 1.42, 1.43, 1.42, 1.35])
text("连续批处理分摊固定开销，吞吐为静态批处理的 2.42 倍。批变大后，平均 TPOT 也上升。")
heading("低负载下还有收益吗？")
table(["负载", "FCFS 吞吐", "静态吞吐", "连续吞吐", "连续平均时延（ms）", "连续峰值 KV"],
      [(name, *(f'{float(r["throughput_tok_s"]):,.0f}' for r in group),
        f'{float(group[-1]["mean_latency_ms"]):,.1f}', group[-1]["peak_kv_tokens"])
       for scenario, name in (("light", "轻载"), ("burst", "突发"), ("mixed", "混合"))
       for group in [[r for r in DATA["baseline"] if r["scenario"] == scenario]]],
      [0.7, 1.07, 1.04, 1.04, 1.77, 1.24])
text("吞吐单位为 token/s，KV 单位为逻辑槽位。轻载时几乎没有请求重叠，三种规则得到相同结果。到达集中时，连续补位才有机会减少空闲。")
heading("10　KV 紧张下的策略对照")
text("混合负载、KV 2048、每请求分块 128。种子 200–209，表中是各指标的中位数。")
kv_name = {"oracle": "已知长度", "maximum": "最大上限", "dynamic": "按需增长", "predicted": "P90 预测"}
table(["KV 策略", "吞吐（token/s）", "闲置预留槽", "暂停次数", "重算 token"],
      [(kv_name[r["strategy"]], f'{r["throughput_tok_s"]:,.0f}', f'{r["mean_idle_reservation"]:.1f}',
        f'{r["pauses"]:g}', f'{r["recomputed_tokens"]:,.0f}') for r in kv],
      [1.30, 1.50, 1.39, 1.19, 1.48])
text(f"相对最大长度预留，预测策略的配对中位变化为闲置预留下降 {abs(kv[-1]['mean_idle_reservation_change']):.1%}，吞吐增加 {kv[-1]['throughput_tok_s_change']:.1%}。按需增长节省更多预留槽位，遇到显存紧张时增加重算。")
heading("11　分块调度的消融实验")
text(f"对比开发集选定的固定分块 128，联动调节在 {adaptive['rounds']} 轮中有 {adaptive['reduced_rounds']} 轮降低接纳上限。P99 间隔 {adaptive['p99_gap_ms_median']:+.1%}，吞吐 {adaptive['throughput_tok_s_median']:+.1%}，P95 TTFT {adaptive['p95_ttft_ms_median']:+.1%}。吞吐损失超过 5% 的目标上限。")

page("09　真实模型的运行结果与边界")
heading("12　C++ 调度器逐轮执行真实模型")
text("原生运行以序列 ID 将批次交给 llama.cpp。后端通过独立 KV 槽位维护不同请求，使用贪心采样返回 token，并在请求结束后清理序列。测试固定输出长度与 EOS 自然结束，验证活跃批动态补位。")
table(["固定输出策略", "整组吞吐（token/s）", "平均首 token（ms）", "耗时回放误差"],
      [(policy[r["policy"]], f'{r["throughput_wall"]:.1f}', f'{r["mean_wall_ttft_ms"]:.1f}',
        f'{r["calibrated_span_error"]:.1%}') for r in fixed], [1.52, 1.75, 1.83, 1.76])
text("5 条短提示词，固定生成总计 64 个 token。表中取 3 次重复的中位数。整组吞吐和首 token 使用实测墙钟。回放误差比较模型累计计算时间，与包含采样、日志和时钟推进的墙钟边界不同。")
text("30 对输出中 24 对完全一致。固定组请求 4 在第 8 个输出位置分歧，此前已出现结束标记。自然组请求 2 的前 26 个输出相同，第 27 个位置上，连续批处理把 ID 5702 排在 1251 前，得分仅差 0.000925。固定前缀后，单独换槽位不改变首选，拆开 Prefill 或 Decode 都恢复为 1251。42 次重放数据见 probe.csv。")
heading("与第五页汇报对应的受限缓存实验")
with (ROOT / "results/final/fusion/native_summary.csv").open(encoding="utf-8") as f:
    measured = list(csv.DictReader(f))
table(["连续批处理策略", "吞吐（token/s）", "平均 TTFT（ms）", "长请求 TTFT（ms）"],
      [(r["policy"], *(f'{float(r[k]):.1f}' for k in ("tok_s", "mean_ttft_ms", "long_ttft_ms")))
       for r in measured if r["policy"] in ("fifo", "backfill", "predicted-short")],
      [1.65, 1.54, 1.75, 1.92])
text("这里固定连续批处理，收紧可分配的 KV 容量，专门制造队首阻塞。与上方比较整套批处理规则的实验不同，本表每项取五次测量的中位数。允许绕过队首后，短请求更早获得响应，长请求额外等待约 76 ms。")
heading("14　参考实现与适用范围")
text("核心仿真和调度为本项目 C++ 实现。真实模型执行使用 llama.cpp ac4cdde 和 Qwen2.5-0.5B-Instruct Q4_K_M。校准来自一块 GPU，适用于已测模型、精度、上下文和批大小范围。应用到其他设备前须重新测量。万级规模验证针对仿真器事件处理。")
text("参考：llama.cpp 官方仓库（ggml-org/llama.cpp，提交 ac4cdde）。模型卡：Qwen/Qwen2.5-0.5B-Instruct-GGUF。")

page("10　同一引擎下的入批策略对照")
heading("15　一次调度中各对象如何协作")
text("RequestPool 保存请求状态。BatchBuilder 根据策略选择结果核对批大小和 token 预算。引擎落实计划时，缓存管理器逐请求检查预留量。后端执行 Batch 后，RequestState 按阶段更新进度。暂停时释放物理缓存，恢复时保留已生成数量。")
text("引擎通过基类引用调用虚函数。把 FifoPolicy 换成 BackfillPolicy 只改变接纳顺序。换用 NativeBackend 则由 llama.cpp 执行同一批次接口。调用方持有后端，引擎借用它。调度器只需在本次 run 期间有效。")
heading("16　同一请求流的接纳策略对照")
text("实验固定连续批处理和最大长度预留。每种场景运行 30 个种子，每组 72 条请求。Backfill 跳过暂时放不下的队首。预测短请求优先按输入长度分组，用各组最近 128 条完成记录的中位数排序。两者在队首等待满 80 ms 后停止绕行。")
def fusion_rows(name):
    with (ROOT / f"results/final/fusion/{name}.csv").open(encoding="utf-8") as stream:
        return list(csv.DictReader(stream))

table(["混合负载", "吞吐（token/s）", "平均时延（ms）", "时延变化", "胜出组数"],
      [(name, f'{float(r["tok_s"]):,.1f}', f'{float(r["mean_ms"]):.2f}',
        f'{float(r["mean_ms_delta_pct"]):+.2f}%' if i else "基准", r["latency_wins"] if i else "—")
       for i, (name, r) in enumerate(zip(["FIFO", "Backfill", "预测短请求优先", "贪心", "QUBO"],
        [r for r in fusion_rows("summary") if r["scene"] == "mixed" and r["kv"] == "maximum"]))],
      [1.60, 1.48, 1.46, 1.12, 1.2])
text("表中为各指标中位数。变化率按种子与 FIFO 配对后取中位数，仿真时钟不含规划时间。")
heading("17　真实模型上的取舍")
text("将逻辑 KV 上限收紧至 77，五条请求共生成 64 个 token。各策略预热两次后交错测量五次。Backfill 让请求 3 提前进入首批，平均首 token 时延中位数从 133.4 降至 49.9 ms。请求 2 的首 token 时延却从 47.3 升至 123.5 ms。完整数据见 results/final/fusion。")
heading("实验范围与复核")
text("对照组使用同一批请求、同一 KV 策略和同一计时后端。四种负载各 30 个种子、每个种子运行七种配置，共 840 次。另用校准后端回放 28 次。真机比较固定五条提示词，仅改变入批规则，逻辑容量 77 与模型物理上下文 8192 分开设置。")
text("数据见 results/final/fusion 下的 trials.csv、summary.csv、calibrated.csv 和 native_summary.csv。不同后端的绝对时延不可直接相减。")
verification(page, heading, text, table, source, code)
out = ROOT / "submission" / "技术设计文档.docx"
out.parent.mkdir(exist_ok=True)
doc.save(out)
