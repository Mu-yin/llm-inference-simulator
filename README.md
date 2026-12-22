# LLM 推理引擎仿真与批处理调度

用 C++11 模拟请求从到达、排队、预填充到逐 token 解码的过程。每个请求维护独立的 KV Cache 使用量，五种调度策略共用同一个离散事件时钟。所有时间来自预设模型，无需模型权重或 GPU。

下载仓库后双击 [demo.html](demo.html) 可以离线查看逐轮回放、长输入实验、负载对照和 QUBO 矩阵。页面使用随仓库保存的数据快照，不会自动读取新生成的 CSV。

## 编译与运行

在仓库根目录使用 g++。Windows 用 PowerShell 执行以下命令，Linux 和 macOS 把命令中的 .\sim.exe 换成 ./sim.exe。

~~~powershell
g++ -std=c++11 -O2 -Wall -Wextra -pedantic sim.cpp -o sim.exe
.\sim.exe
.\sim.exe demo.txt 2 32
.\sim.exe long.txt 2 1024
.\sim.exe --qubo
~~~

无参数时运行完整实验并重写默认报表。自定义输入每行依次为到达时间（整数毫秒）、输入长度、目标输出长度，按到达顺序排列。两个可选参数为并行位置数与 KV 槽数，默认值为 8 和 1024。结果写入 custom_ 开头的三个文件。Windows 编译后也可以双击 Run.bat。

## 补位是否总能减少等待？

[三条请求](demo.txt)同时到达，分别生成 4、1、2 个 token。第一轮 B 完成后，固定批要等 A 也结束才能接入 C，连续批允许 C 在下一轮补位。

| 策略 | 接纳规则 | 密集流平均吞吐量 (token/s) | 平均总时延 (ms) |
| --- | --- | ---: | ---: |
| FCFS | 逐条执行 | 826.39 | 1378.82 |
| FIXED | 整批结束后再接纳 | 2551.63 | 406.14 |
| FIFO | 按队首连续补位 | 2950.58 | 341.39 |
| FILL | 允许能放入的小请求绕过队首 | 2950.58 | 341.39 |
| SHORT | 优先接纳目标输出最短者 | 2952.24 | 334.60 |

表中数据来自 [30 组配对实验](averages.csv)，每组 120 条请求。批上限 8，KV 预算 1024 槽。FILL 和 SHORT 在队首等待达到 80 ms 后停止绕行。

把 C 的输入增加到 [512 个 token](long.txt)，连续批仍提前 2 ms 全部结束，但 A 要等待 C 预填充，平均总时延从 9.17 增至 12.75 ms。[逐长度扫描](crossover.csv)显示，只有在本例的计时系数和请求组合下，100 是平均时延首次变差的输入长度。

## 代码与复核

- [sim.cpp](sim.cpp) 中的 Request 保存进度，Batch 存储请求编号，Engine 通过 Policy 虚函数切换接纳规则。
- [trace.csv](trace.csv) 记录每轮成员、预填充与解码时间、实际和预留缓存。[requests.csv](requests.csv) 记录每条请求的首次输出与完成时刻。
- 独立的四请求两批 QUBO 实验枚举 20 位变量。对照 [矩阵](Q.csv)、[变量表](variables.csv) 和 [六个可行顺序](plans.csv)，最优顺序为 BD 后 AC。此结果限于这个离线算例。
- 使用 Python 3.9+ 执行 python -B verify.py。脚本在临时目录运行已编译的 sim.exe，重建调度轨迹，核对 512 种输入长度和全部 QUBO 能量。保留仓库中的默认报表作为比对基准。

## 长输入插队时，能否让正在生成的 A 少等一会儿？

运行 `./sim.exe long.txt 2 1024 64`，最后一个参数限制全批每轮预填充的输入 token 总数，省略时维持原行为。结果写入 chunk_summary.csv、chunk_requests.csv 和 chunk_trace.csv。ids 包含仍在预填充的请求。decode_ms 为零表示这轮无人解码。运行 `python budgets.py` 可在临时目录复现实验并生成 [budgets.csv](budgets.csv)。

|每轮上限|A 完成 ms|C 首 token ms|整组吞吐 token/s|
|---:|---:|---:|---:|
|512|18.86|16.24|371.15|
|256|19.16|17.66|365.33|
|128|15.51|20.38|321.68|
|64|10.71|21.58|304.87|
|32|8.31|23.98|276.02|

A 只剩三次解码。把 C 的 512 个输入分成两块，A 仍要等完全部输入，还多付一次 0.30 ms 的启动成本。分成八块后，A 只需等前三块。若希望 A 在 12 ms 内结束，在表中满足条件的两档里，64 能让 C 更早得到首个 token。

分块实验参考了 [CangLing-Cerulean 的课程项目](https://github.com/CangLing-Cerulean/llm-inference-simulator) 提出的分块 Prefill 对照思路。这里沿用本项目的 C++11 引擎、已知输出长度和全额 KV 预留，按接纳顺序分配输入预算，解码单独计时。所有数据均为仿真值。
