from lab import *
import hashlib,random,statistics
def read(f):
    with open(ROOT/'results/final'/(f+'.csv'),encoding='utf-8-sig') as fp:return list(csv.DictReader(fp))
a=read('fusion/trials')
assert len(a)==840 and len({r['workload_sha256'] for r in a})==90
for seed in range(300,330):
    v=[r for r in a if int(r['seed'])==seed]
    assert len(v)==28
    assert len({r['workload_sha256'] for r in v if r['scene'] in ('tight','mixed')})==1
    for sc in ('mixed','dense','long_wait','tight'):
        u=[r for r in v if r['scene']==sc]
        assert len(u)==7 and len(set(r['workload_sha256'] for r in u))==1
assert len(read('native/live'))==60 and len(read('fusion/fusion'))==125
assert len(read('simulation/baseline/summary'))==9
demo=[2,11,10,0,'oracle','fifo',[[0,4,4],[0,2,2],[300,3,2]]]
sets=[demo,[3,38,128,0,'oracle','fifo',[[0,14,9],[0,14,6],[50,4,2],[80,2,2]]],[2,1024,128,64,'oracle','fifo',[[0,2,4],[0,2,1],[0,512,2]]]]
d=dict(cases=sets,data=[compute(x) for x in sets],pairs=read('fusion/summary'),trials=a,native=read('native-overview'),base=read('simulation/baseline/summary'))
old=Path('classic/实验台.html').read_text(encoding='utf8')
head=old[:old.index('<nav>')].replace('推理调度实验台','推理调度实验台').replace('overflow-x:hidden','overflow-x:hidden')
art=old[old.index('function engineArt'):old.index('function home()')].replace('4,1,2','4,2,2').replace('分别输入两个 token','输入长度分别为 4、2、3').replace('四个、一个和两个','四个、两个和两个').replace('length:2},(_,k)','length:[4,2,3][j]},(_,k)').replace('58+k*30','52+k*17').replace('width="24" height="14"','width="14" height="14"')
body=Path('visualization/workbench.tpl').read_text(encoding='utf8')
Path('实验台.html').write_text(head+body.replace('/*DATA*/','const D='+json.dumps(d,separators=(',',':'))+';\n'+art),encoding='utf8')
