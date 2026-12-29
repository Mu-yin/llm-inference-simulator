from pathlib import Path
from http.server import BaseHTTPRequestHandler,HTTPServer
import tempfile,csv,json,subprocess,webbrowser,sys
ROOT=Path(__file__).resolve().parent
def compute(data):
    b,k,t,h,kv,rule,rows=data
    if kv not in ('oracle','maximum','dynamic','predicted') or rule not in ('fifo','backfill','short','predicted-short','greedy','qubo'):raise ValueError('策略无效')
    if not all(type(i)==int for i in (b,k,t,h)) or not(1<=b<=64 and 1<=k<=65536 and 1<=t<=8192 and 0<=h<=t and 1<=len(rows)<=120):raise ValueError('请检查并行位置、KV、单轮预算及分块大小')
    prev=0
    for row in rows:
        if len(row) not in [3,4] or not all(type(x)==int for x in row):raise ValueError('每行需要三列或四列整数')
        a,x,y=row[:3]
        if not(prev<=a<=10**9 and 0<x<=k and 0<y<=row[-1]<=65536 and x+y-1<=k):raise ValueError('请检查时间排序、长度及 KV 容量')
        prev=a
    if sum(r[1]+r[2] for r in rows)>40000:raise ValueError('交互模式总长度上限为 40000')
    with tempfile.TemporaryDirectory() as tmp:
        d=Path(tmp)
        (d/'input.csv').write_text(''.join(','.join(map(str,r))+'\n' for r in rows),encoding='ascii')
        cmd=[str(ROOT/'bin/llm_sim.exe'),'--workload','input.csv','--trace','--out','out','--policy','all','--batch',str(b),'--kv',str(k),'--step-tokens',str(t),'--prefill-chunk',str(h),'--kv-policy',kv,'--admission',rule]
        p=subprocess.run(cmd,cwd=d,capture_output=True,timeout=20,creationflags=subprocess.CREATE_NO_WINDOW)
        if p.returncode:raise ValueError(p.stderr.decode(errors='replace')[:250])
        result={}
        for f in ['summary','requests','steps','decisions']:
            with open(d/'out'/(f+'.csv'),encoding='utf8') as src:result[f]=list(csv.DictReader(src))
        return result
class Handler(BaseHTTPRequestHandler):
    def reply(self,content,mime):
        self.send_response(200);self.send_header('Content-Type',mime);self.send_header('Content-Length',str(len(content)));self.send_header('Cache-Control','no-store');self.end_headers();self.wfile.write(content)
    def do_GET(self):
        files={'/':'实验台.html','/classic/实验台.html':'classic/实验台.html','/visualization/index.html':'visualization/index.html','/classic/index.html':'classic/实验台.html'}
        if self.path not in files:return self.send_error(404)
        content=(ROOT/files[self.path]).read_bytes()
        if self.path=='/classic/index.html':
            content=content.replace(b"if(location.protocol==='file:')return",b"return;")
        self.reply(content,'text/html;charset=utf-8')
    def do_POST(self):
        if self.path!='/simulate' or self.headers.get('Origin')!=url or self.headers.get('Content-Type')!='application/json':return self.send_error(403)
        try:
            n=int(self.headers['Content-Length'])
            if not 0<n<=16000:raise ValueError('输入过长')
            r=compute(json.loads(self.rfile.read(n)))
        except Exception as e:r={'error':str(e)}
        self.reply(json.dumps(r).encode(),'application/json')
if __name__=='__main__':
    server=HTTPServer(('127.0.0.1',0),Handler);url='http://127.0.0.1:'+str(server.server_port);print(url,flush=True)
    if '--test' not in sys.argv:webbrowser.open(url)
    server.serve_forever()
