from http.server import BaseHTTPRequestHandler,HTTPServer
from pathlib import Path
import tempfile,subprocess,csv,json,sys,webbrowser
root=Path(__file__).resolve().parent
class API(BaseHTTPRequestHandler):
 def send(self,data,mime):
  self.send_response(200);self.send_header('Content-Type',mime);self.send_header('Content-Length',str(len(data)));self.send_header('Cache-Control','no-store');self.end_headers();self.wfile.write(data)
 def do_GET(self):
  if self.path=='/':self.send((root/'实验台.html').read_bytes(),'text/html; charset=utf-8')
  elif self.path=='/favicon.ico':self.send_response(204);self.end_headers()
  else:self.send_error(404)
 def do_POST(self):
  try:
   n=int(self.headers['Content-Length'])
   if self.path!='/run' or self.headers.get('Origin')!=url or self.headers.get('Content-Type')!='application/json' or not 0<n<30000:raise ValueError()
   b,c,h,a=json.loads(self.rfile.read(n))
   if not all(type(x)==int for x in [b,c,h]) or not(1<=b<=64 and 2<=c<=100000 and 0<=h<=100000 and 1<=len(a)<=120):raise ValueError()
   prev=0
   for t,x,y in a:
    if not all(type(z)==int for z in [t,x,y]) or not(prev<=t<=10000000 and x>0 and y>0 and x+y<=c):raise ValueError()
    prev=t
   if sum(r[2] for r in a)>6000 or h and sum((r[1]+h-1)//h for r in a)>8000:raise ValueError()
   with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)
    (path/'in.txt').write_text(''.join('%d %d %d\n'%tuple(r) for r in a))
    subprocess.run([root/'sim.exe','in.txt',str(b),str(c)]+([str(h)] if h else []),cwd=tmp,check=True,timeout=10,capture_output=True,creationflags=subprocess.CREATE_NO_WINDOW)
    prefix='chunk_' if h else 'custom_'
    with open(path/(prefix+'summary.csv')) as f:stats=list(csv.DictReader(f))
    traces={r['policy']:[] for r in stats}
    with open(path/(prefix+'trace.csv')) as f:
     for r in csv.DictReader(f):traces[r['policy']].append([float(r['end_ms']),int(r['KV_used']),int(r['reserved_before']),int(r['reserved_after']),r['ids'].strip(),float(r['prefill_ms']),float(r['decode_ms'])])
   self.send(json.dumps([stats,list(traces.values())]).encode(),'application/json')
  except Exception as e:print(e);self.send_error(400)
server=HTTPServer(('127.0.0.1',0),API)
url='http://127.0.0.1:'+str(server.server_port)
print(url,flush=True)
if '--test' not in sys.argv:webbrowser.open(url)
server.serve_forever()
