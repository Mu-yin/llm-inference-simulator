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
