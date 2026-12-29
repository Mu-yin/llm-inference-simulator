import csv,statistics as st
from pathlib import Path
def rows(name):
    with open(name+'.csv',newline='') as f:return list(csv.DictReader(f))
def means():
    with open('recomputed.csv','w',newline='') as out:
        w=csv.writer(out)
        w.writerow(['case','budget','policy','n','tok_s','sd_tok_s','TTFT','TPOT','mean_ms','P95_ms','KV_peak','mean_wins_vs_FIFO'])
        for source,cap in [('trials',1024),('stress',384)]:
            raw=rows(source)
            for mode in dict.fromkeys(r['case'] for r in raw):
                groups={p:[r for r in raw if r['case']==mode and r['policy']==p] for p in ['FCFS','FIXED','FIFO','FILL','SHORT']}
                for p,g in groups.items():
                    assert len(g)==30 and len({r['seed'] for r in g})==30
                    assert all(a['seed']==b['seed'] and a['tokens']==b['tokens'] for a,b in zip(g,groups['FIFO']))
                    z=[st.mean(float(r[k]) for r in g) for k in ('tok_s','TTFT','TPOT','mean_ms','P95_ms','KV_peak')]
                    z.insert(1,st.stdev(float(r['tok_s']) for r in g))
                    wins=sum(float(a['mean_ms'])<float(b['mean_ms']) for a,b in zip(g,groups['FIFO']))
                    w.writerow([mode,cap,p,len(g)]+[round(a,7) for a in z]+[wins])
if __name__=='__main__':means()
