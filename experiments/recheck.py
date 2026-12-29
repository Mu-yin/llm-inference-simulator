from pathlib import Path
from tempfile import TemporaryDirectory
import csv,hashlib,math
from fusion import generate,trial,ROOT
def audit():
    with TemporaryDirectory() as tmp,open(ROOT/'results/final/fusion/trials.csv') as f:
        folder=Path(tmp)
        source=folder/'input.csv'
        rows=list(csv.DictReader(f))
        for i,r in enumerate(rows):
            jobs=generate(r['scene'],int(r['seed']))
            source.write_text(''.join(','.join(map(str,j))+'\n' for j in jobs),encoding='ascii')
            assert len(jobs)==72 and hashlib.sha256(source.read_bytes()).hexdigest()==r['workload_sha256']
            actual=trial(ROOT/'bin/llm_sim.exe',folder/'out',source,int(r['cap']),r['kv'],r['admission'])
            for k,v in actual.items():
                if k not in ('kv','admission'): assert math.isclose(v,float(r[k]),abs_tol=1e-5),(i,k,v,r[k])
        print('Verified',len(rows),'paired runs against stored values')
if __name__=='__main__':audit()
