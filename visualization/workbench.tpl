<nav><button onclick="show(0)">首页</button><button onclick="show(1)">调度实验</button><button onclick="show(2)">配对对比</button><button onclick="show(3)">样本与实测</button></nav><div class=flex style="margin-left:auto"><button onclick="guide.showModal()">使用指南</button><button id=fs onclick="document.fullscreenElement?document.exitFullscreen():document.documentElement.requestFullscreen()">⛶</button></div></header>
<style>body{font-family:"Microsoft YaHei",sans-serif}a{color:var(--a);text-decoration:none}h1{margin:12px 0}h2{margin-bottom:8px}section{margin:14px 0}p{color:#b8cbe1;line-height:1.9}dt{color:var(--a);margin:14px 0 5px}dd{margin:0;color:#c1cee1}textarea{height:125px}.grid section{margin:0}.bar input{flex:1}.inputs{display:grid;grid-template-columns:1fr 1fr;gap:0 13px}.inputs input,.inputs select{width:100%;padding:6px;min-width:0}.inputs label{min-width:0;margin:5px 0}.kv{height:14px;background:#213445;border-radius:4px;overflow:hidden;margin:12px 0}.kv span,.kv i{display:block;height:100%;background:#647a99}.kv i{background:var(--a)}.grid{grid-template-columns:minmax(300px,1fr) minmax(0,2.3fr)}.duo>div{height:23px}.duo{margin:9px 0}.duo i{border-radius:3px}.mono{color:#c7d9eb}.tab{max-height:315px;overflow:auto}#error{font-size:13px}#out{min-width:0}.intro{margin-bottom:20px}.chosen button{color:var(--a)}.hero h1{font-size:clamp(32px,3.5vw,60px)}.hero{min-height:390px}.tiles{margin-bottom:15px}textarea{white-space:pre}input[type=range]{accent-color:var(--a)}@media(max-width:930px){.grid{grid-template-columns:1fr}.hero{min-height:340px}}</style>
<main id=root></main>
<dialog id=guide><div class=row><h2>使用指南</h2><button onclick="guide.close()">关闭</button></div><dl>
<dt>运行示例</dt><dd>首页选「运行三请求」，点选策略名或拖动进度条，对照每轮的解码、预填充和释放记录。时间单位为微秒，1 ms = 1000 μs。</dd>
<dt>导入自己的请求</dt><dd>Windows 解压后双击 RunLab.bat，需要 Python 3.9+。每行填写到达微秒、输入长度、目标输出，可选第四列输出上限。按到达时间排序。页面最多 120 条，输入与输出总长最多 40,000。选择预算与策略后点击运行。网页计算的是 token 数与时延，真实文本后端另见 README.md。</dd>
<dt>理解组批规则</dt><dd>FCFS 逐条执行。静态批等当前批结束，连续批在轮次边界允许补位。入批策略决定选谁。已知输出可选 short，未知输出可选 predicted-short。首个输出在预填充完成时产生，后续逐轮解码。</dd>
<dt>导出数据</dt><dd>结果区可导出汇总、请求、轮次及阻塞原因。直接打开 HTML 使用已保存的 C++ 结果；自定义计算需要本地服务。</dd></dl></dialog>
<script>
/*DATA*/
const $=s=>document.getElementById(s),fmt=(x,n=2)=>isFinite(+x)&&x!==''?Number(x).toFixed(n):'—',labels={fcfs:'FCFS',static:'静态批',continuous:'连续批'},online=location.protocol==='http:'&&location.hostname==='127.0.0.1',nav=[...document.querySelectorAll('nav button')]
let result=D.data[0],data=D.cases[0],policy='continuous',pos=2,timer,seq=0,idx=0,scene='long_wait',request=0
function table(cols,rows,active=-1){return '<div class=scroll><table><tr>'+cols.map(x=>'<th>'+x+'</th>').join('')+'</tr>'+rows.map((r,i)=>'<tr class="'+(active===i?'chosen':'')+'">'+r.map(x=>'<td>'+x+'</td>').join('')+'</tr>').join('')+'</table></div>'}
function stats(a){return '<div class=stats>'+a.map(([n,v,u])=>'<div><span>'+n+'</span><b>'+v+'<small>'+u+'</small></b></div>').join('')+'</div>'}
function csv(rows,file){let a=document.createElement('a');a.download=file+'.csv';a.href=URL.createObjectURL(new Blob([''+[Object.keys(rows[0]),...rows.map(Object.values)].map(r=>r.join(',')).join('\r\n')]));a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000)}
const examples=['入门 · 三请求','队首阻塞','长输入分块']
function show(n){clearInterval(timer);seq++;nav.forEach((x,i)=>x.classList.toggle('on',i===n));document.body.classList.toggle('home',n===0);[home,lab,pairs,samples][n]();scrollTo(0,0)}
function home(){$('root').innerHTML=`<div class=hero><div><div class=kicker>大模型推理仿真　·　C++17</div><h1>从请求入队，<br>到首个 token。</h1><p>让三种批处理策略运行同一组请求。沿着每一轮执行记录，查看新请求何时进入、KV 缓存怎样分配，以及谁为吞吐量的提高付出了等待成本。</p><div class=flex><button class=primary onclick="loadCase(0)">运行三请求　→</button><button onclick="show(1)">调度实验</button></div></div><div>${engineArt()}</div></div>
<div class=intro><div><h2><b>01</b> 输入请求</h2><p>第三条请求在 300 μs 到达，需要读入 3 个 token，生成 2 个。输入 CSV 使用以下顺序。</p><div class=inputdemo><div>到达 μs<b>300</b></div><div>输入<b>3</b></div><div>目标输出<b>2</b></div></div><button class=link onclick="template()">下载输入样例 ↓</button></div>
<div><h2><b>02</b> 观察补位</h2><p>请求 2 在 1,204 μs 完成。连续批立即接入请求 3，静态批继续等请求 1。</p><div class=micro>静态批<span><i></i></span></div><div class=micro>连续批<span><i style="width:81%;background:var(--a)"></i></span></div><button class=link onclick="loadCase(0)">对照各轮记录 →</button></div>
<div><h2><b>03</b> 检查代价</h2><p>连续批将总用时从 3.986 ms 降至 3.236 ms，实际 KV 峰值从 8 增至 11 槽。切换负载，观察排队时间。</p><button class=link onclick="show(2)">比较 840 次配对运行 →</button></div></div>
<div class=herofoot><span>${online?'本地 C++ 引擎已连接':'离线记录 · 自定义计算请运行 RunLab.bat'}</span><a href="visualization/index.html">小组实验看板 ↗</a><a href="${online?'classic/index.html':'classic/实验台.html'}">经典版五策略实验 ↗</a></div>`}
function template(){csv(D.cases[0][6].map(([arrival_us,input_tokens,output_tokens])=>({arrival_us,input_tokens,output_tokens})),'demo')}
function loadCase(i){idx=i;data=D.cases[i];result=D.data[i];policy='continuous';pos=2;show(1);if(online)run()}
function lab(){
 $('root').innerHTML=`<div class=row><h1>请求调度与执行轨迹</h1><div class=mini>${examples.map((n,i)=>'<button onclick="loadCase('+i+')">'+n+'</button>').join('')}</div></div>
 <div class=grid><section><h2>输入与约束</h2><div class=hint>到达 μs，输入，输出，可选输出上限</div><textarea id=jobs aria-label="请求数据"></textarea><div class=row><button onclick="file.click()">导入 CSV</button><input hidden type=file id=file accept=".csv,.txt"><button class=link onclick="template()">模板 ↓</button></div><div class=inputs>${['批容量','KV 槽数','单轮 token 上限','分块大小 · 0 不分块'].map((k,i)=>'<label>'+k+'<input type=number id=f'+i+' value='+data[i]+'></label>').join('')}<label>缓存预留<select id=f4><option>oracle</option><option>maximum</option><option>dynamic</option><option>predicted</option></select></label><label>入批规则<select id=f5>${['fifo','backfill','short','predicted-short','greedy','qubo'].map(x=>'<option>'+x+'</option>').join('')}</select></label></div>
 <button style="width:100%;margin:14px 0" class=primary id=go onclick="run()">运行三种批处理策略</button><p id=error></p><p class=hint>${online?'使用本机 C++17 引擎。修改后请重新运行，右侧保留上次成功结果。':'这里回放已计算的样例。解压后用 RunLab.bat 启用自定义输入。'}</p>
 <details><summary>策略与缓存说明</summary><p class=hint>oracle 已知生成长度，maximum 按上限预留，dynamic 按需增长，predicted 使用历史预测。FIFO 按序，backfill 可绕过受阻队首，short 优先短输出，predicted-short 使用预测值，greedy 贪心选取，QUBO 联合选择子集。FCFS 始终按序。</p></details></section><div id=out></div></div><section id=details></section>`
 $('jobs').value=data[6].map(x=>x.join(',')).join('\n');$('f4').value=data[4];$('f5').value=data[5]
 $('file').onchange=async e=>{let f=e.target.files[0];if(f&&f.size<25000)$('jobs').value=(await f.text()).trim().replace(/^arrival_us[^\n]*\n/,'');else $('error').textContent='请选择小于 25 KB 的文本'}
 if(!online)document.querySelectorAll('.grid section:first-child input,.grid section:first-child textarea,.grid section:first-child select,.grid section:first-child button:not(.link)').forEach(e=>e.disabled=true)
 render()
}
async function run(){let ticket=++seq;$('go').disabled=true;$('error').textContent='';try{
 let rows=$('jobs').value.trim().split(/\r?\n/).map(x=>{if(!/^\d+(?:[ ,\t]+\d+){2,3}$/.test(x.trim())||/,\s*,/.test(x))throw Error('每行输入 3 或 4 个整数');return x.trim().split(/[,\s]+/).map(Number)})
 let next=[...Array.from({length:4},(_,i)=>+$('f'+i).value),$('f4').value,$('f5').value,rows]
 let resp=await fetch('/simulate',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(next)});let r=await resp.json();if(ticket!==seq)return;if(r.error)throw Error(r.error)
 result=r;data=next;idx=-1;pos=2;render()
 }catch(e){if(seq===ticket)$('error').textContent=e.message}finally{if(seq===ticket)$('go').disabled=false}}
const filtered=k=>result[k].filter(x=>x.policy===policy)
function render(){
 clearInterval(timer);let a=result.summary,s=filtered('summary')[0],steps=filtered('steps'),jobs=filtered('requests'),duration=+s.makespan_us
 pos=Math.min(pos,steps.length-1)
 $('out').innerHTML=`<div class=stepbar><strong>${idx<0?'本次运行':examples[idx]+' · 记录'}</strong><span>${s.requests} 条请求　${s.generated_tokens} 个输出　${data[4]} / ${data[5]}　时间轴单位 μs</span></div>
 ${table(['批处理','用时 ms','token/s','TTFT ms','TPOT ms','均延迟 ms','KV 峰值'],a.map(v=>['<button onclick="policy=\''+v.policy+'\';render()">'+labels[v.policy]+'</button>',fmt(v.makespan_us/1000,3),fmt(v.throughput_tok_s),fmt(v.mean_ttft_ms,3),+v.tpot_samples?fmt(v.mean_tpot_ms,3):'—',fmt(v.mean_latency_ms,3),v.peak_kv_tokens]),a.indexOf(s))}
 <div class=note>连续批相较静态批的总用时变化 ${fmt((a[2].makespan_us/a[1].makespan_us-1)*100)}%，P95 首输出时延从 ${fmt(a[1].p95_ttft_ms,3)} 变为 ${fmt(a[2].p95_ttft_ms,3)} ms。</div>
 <section><div class=row><h2>${labels[policy]} · 请求生命周期</h2><small>灰　等待　　紫　接纳至首输出　　青　后续生成</small></div>
 <div class=tab>${jobs.map(r=>{let x=[r.arrival_us,r.admitted_us,r.first_token_us,r.finished_us].map(Number);return '<div class=duo><span>请求 '+r.id+'</span><div>'+['#63728b','#9887f4','#5bd9c2'].map((c,i)=>'<i style="background:'+c+';left:'+100*(x[i]-jobs[0].arrival_us)/duration+'%;width:'+100*(x[i+1]-x[i])/duration+'%"></i>').join('')+'<i class=marker style="height:130%;top:-15%;border-left:1px solid white"></i></div><b>'+r.finished_us+' μs</b></div>'}).join('')}</div>
 <div class=bar><button onclick="advance(-1)">◀</button><button id=play class=primary onclick="playback()">播放</button><button onclick="advance(1)">▶</button><input aria-label="轮次" type=range id=seek min=0 max=${steps.length-1} oninput="pos=+this.value;advance(0)"><span id=counter></span></div><div id=step></div></section>`
 $('details').innerHTML='<div class=row><h2>逐请求结果 · μs</h2><div class=mini>'+['汇总','请求','轮次','决策'].map((x,i)=>'<button onclick="dump('+i+')">'+x+' CSV ↓</button>').join('')+'</div></div>'+table(['请求','输入 / 输出','到达','接纳','首输出','完成','排队','总时延'],jobs.map(r=>[r.id,r.input_tokens+' / '+r.output_tokens,r.arrival_us,r.admitted_us,r.first_token_us,r.finished_us,r.admitted_us-r.arrival_us,r.finished_us-r.arrival_us]))+'<p class=blurb>首输出时延 TTFT 包括排队。TPOT 按首个输出之后的生成间隔计算。时间条包含中途暂停，逐轮记录可查执行成员。导出文件包含全部三种批处理策略。</p>'
 draw()
}
function dump(i){let k=['summary','requests','steps','decisions'][i];csv(result[k],k)}
function advance(n){clearInterval(timer);timer=null;$('play').textContent='播放';pos=Math.max(0,Math.min(filtered('steps').length-1,pos+n));draw()}
function playback(){if($('play').textContent==='暂停')return advance(0);let max=filtered('steps').length-1;if(!max)return;if(pos===max)pos=0;draw();$('play').textContent='暂停';timer=setInterval(()=>{if(pos>=max)return advance(0);pos++;draw()},720)}
function draw(){let st=filtered('steps'),r=st[pos],s=filtered('summary')[0],t0=+st[0].start_us
 $('seek').value=pos;$('counter').textContent=(pos+1)+' / '+st.length
 document.querySelectorAll('.marker').forEach(a=>a.style.left=100*(r.end_us-t0)/s.makespan_us+'%')
 $('step').innerHTML=`<div class=flow>${[['本轮 μs',r.start_us+' → '+r.end_us],['解码编号',r.decode_ids],['预填充编号',r.prefill_ids],['完成编号',r.finished_ids]].map(([n,v])=>'<div><small>'+n+'</small><b>'+ (v||'—')+'</b></div>').join('')}</div>
 <p>本轮先解码 ${r.decode_us} μs，再预填充 ${r.prefill_tokens} 个输入 token，耗时 ${r.prefill_us} μs。</p><div class=kv><span style="width:${100*r.kv_reserved_tokens/s.kv_capacity}%"><i style="width:${100*r.kv_peak_tokens/Math.max(1,r.kv_reserved_tokens)}%"></i></span></div><small>实际峰值 ${r.kv_peak_tokens}　预留 ${r.kv_reserved_tokens}　总容量 ${s.kv_capacity} 槽</small>`
}
function pairs(){
 let list=D.pairs.filter(x=>x.scene===scene),q=list.find(x=>x.admission==='qubo')
 $('root').innerHTML=`<h1>同一请求流，七种配置</h1><p>连续批 · 批上限 8 · 单轮 512 token · 每条分块 128 · 每种场景 30 个种子。比较平均速度，也看最久等待的请求。</p><div class=opts>${['dense','mixed','tight','long_wait'].map((v,i)=>'<button class="'+(scene===v?'on':'')+'" onclick="scene=\''+v+'\';pairs()">'+['密集到达','长短混合','缓存受限','长请求等待'][i]+'</button>').join('')}</div>
 ${stats([['每组请求',72,'条'],['KV 容量',scene==='tight'||scene==='long_wait'?800:3072,'槽'],['QUBO 时延变化',fmt(q.mean_ms_delta_pct),'%'],['最长排队变化',fmt(q.max_wait_ms_delta_pct),'%'],['时延胜出',q.latency_wins,'/ 30']])}
 <section><div class=row><h2>同种子配对 · 各指标中位数</h2><button onclick="csv(D.trials.filter(x=>x.scene===scene),'paired')">导出 210 行 ↓</button></div>
 ${table(['KV / 入批','吞吐 token/s','均时延 ms','P95 总时延 ms','最长排队 ms','时延变化','时延胜出'],list.map(x=>[x.kv+' / '+x.admission,fmt(x.tok_s),fmt(x.mean_ms),fmt(x.p95_ms),fmt(x.max_wait_ms),fmt(x.mean_ms_delta_pct)+'%',x.admission==='fifo'?'基准':x.latency_wins+'/30']),list.indexOf(q))}
 <div class=note>与同一缓存规则下的 FIFO 相比，QUBO 的平均总时延变化 ${fmt(q.mean_ms_delta_pct)}%，最长排队变化 ${fmt(q.max_wait_ms_delta_pct)}%，吞吐变化 ${fmt(q.tok_s_delta_pct)}%。未计规划耗时。</div><p>每个种子先算相对变化，再取 30 个百分比的中位数。maximum 按上限预留，oracle 已知真实长度。混合与缓存受限两组使用完全相同的请求，只更改 KV 容量。</p></section>
 <section><div class=row><h2>逐次记录</h2><select aria-label="种子" onchange="raw(+this.value)">${Array.from({length:30},(_,i)=>'<option>'+(300+i)+'</option>').join('')}</select></div><div id=raw></div></section>`;raw(300)
}
function raw(n){let a=D.trials.filter(x=>x.scene===scene&&+x.seed===n);$('raw').innerHTML='<small>输入指纹 '+a[0].workload_sha256.slice(0,16)+'…　同组七次复用同一输入</small>'+table(['配置','吞吐量','平均时延 ms','首输出 ms','最长排队 ms','峰值 KV'],a.map(x=>[x.kv+' / '+x.admission,fmt(x.tok_s),fmt(x.mean_ms),fmt(x.ttft_ms),fmt(x.max_wait_ms),x.peak_kv]))}
function samples(){
 $('root').innerHTML=`<h1>实验规模与真机记录</h1><p>分开统计输入样本、重复测量和策略运行。相同提示词反复运行不增加原始样本数。</p>
 ${stats([['真机每轮',5,'条提示词'],['混合基准',120,'条请求'],['配对条件',120,'组'],['不同输入流',90,'组'],['配对运行',840,'次']])}
 <section><h2>样本来源与复用关系</h2>${table(['实验','一次输入','复用与测量','记录位置'],[['在线补位','展示前 2 条，日志共 4 条','另两条检验后续提交','online/native_events.txt'],['Qwen 基准','5 条提示词','2 种输出模式 × 2 种策略 × 3 次 = 12 次','native/live.csv'],['Qwen 受限缓存','每轮 5 条','5 种策略 × 5 次 = 25 次','fusion/fusion.csv'],['仿真基准','3 类 × 120 条','3 种批处理，共 9 行','simulation/baseline/summary.csv'],['配对实验','每流 72 条','4 场景 × 30 种子 × 7 配置 = 840 次','fusion/trials.csv']])}
 <p class=blurb>配对实验按场景计 120 × 72 = 8,640 个请求位置。按整份输入去重后有 90 份，即 6,480 个请求位置。按配置重复执行为 60,480 次请求处理。三者统计对象不同。</p></section>
 <section><h2>Qwen2.5-0.5B-Instruct · 在线运行记录</h2><p>从提交算术题开始计时。故事正在生成时插入“2 + 2 等于几？”。点击时间点查看事件。</p><div class=events id=events></div><div id=eventText class=note></div><small>已有模型实测日志，未在当前设备加载权重。各事件间隔不按图上距离缩放。</small></section>
 <section><h2>固定输出与自然输出 · 三次测量中位数</h2>${table(['生成模式','策略','重复次数','吞吐 token/s','首输出 ms'],D.native.map(x=>[x.mode,labels[x.policy],x.samples,fmt(x.throughput_wall),fmt(x.mean_wall_ttft_ms)]))}<p class=blurb>固定输出下，连续批吞吐量为 FCFS 的 1.51 倍。自然输出下约为 1.11 倍。5 条提示词只支持这组输入下的对照。</p></section>
 <section><h2>仿真基准 · 每类 120 条，种子 42</h2>${table(['场景','策略','输出 token','吞吐 token/s','首输出 ms','平均时延 ms'],D.base.map(x=>[x.scenario,labels[x.policy],x.generated_tokens,fmt(x.throughput_tok_s),fmt(x.mean_ttft_ms),fmt(x.mean_latency_ms)]))}<p class=blurb>mixed 组输出 6,353 个 token，连续批吞吐量为 FCFS 的 4.25 倍。此处采用虚拟时钟，与真机测量分别统计。</p></section>`;eventAt(3)
}
function eventAt(i){let v=[['0','提交算术题','故事已产生首个输出，算术题进入等待队列。'],['68.48','接纳请求','引擎分配缓存并接纳新请求。'],['86.851','首个输出','接纳后 18.371 ms 产生首个 token。'],['604.8','返回答案 4','算术题先完成，释放自己的缓存，故事继续生成。'],['1,649.931','故事完成','故事比算术题晚约 1.05 s 完成。']];$('events').innerHTML=v.map(([t,n],j)=>'<button class="'+(i===j?'on':'')+'" onclick="eventAt('+j+')"><b>'+t+' ms</b>'+n+'</button>').join('');$('eventText').textContent=v[i][2]}
show(0)
</script></html>
