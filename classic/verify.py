"""Run from the extracted folder. Only Python 3.9+ standard library is needed."""
import csv, subprocess, random, tempfile, math, statistics
from pathlib import Path
from stats import rows, means

root=Path(__file__).resolve().parent
exe=root/'sim.exe'
if not __debug__: raise RuntimeError('Run without -O')
def run(*args,ok=True):
    result=subprocess.run([exe,*map(str,args)],capture_output=True,timeout=30)
    assert result.returncode==(0 if ok else 1), (args,result.stderr)
    return result.stdout
def near(x,y):
    assert abs(float(x)-y)<0.00001,(x,y)

def replay(prefix,batch,capacity):
    """Rebuild the clock, first/last token times and actual KV from the ID sequence."""
    requests=rows(prefix+'requests')
    traces={}
    for line in rows(prefix+'trace'):
        traces.setdefault((line['case'],line['policy']),[]).append(line)
    inputs={}
    summaries=rows(prefix+'summary')
    assert len(summaries)==len(traces)
    for s in summaries:
        case,policy=s['case'],s['policy']
        group=[x for x in requests if (x['case'],x['policy'])==(case,policy)]
        jobs=[tuple(int(x[k]) for k in ('arrival','input','output')) for x in group]
        assert inputs.setdefault(case,jobs)==jobs
        n=len(jobs)
        starts,first,finish,progress={}, {}, {}, [0]*n
        peak=0
        t=jobs[0][0]
        active=set()
        steps=traces[case,policy]
        for number,row in enumerate(steps,1):
            ids=list(map(int,row['ids'].split()))
            assert int(row['round'])==number and active<=set(ids)
            assert 0<len(ids)==len(set(ids))<=(1 if policy=='FCFS' else batch)
            assert all(0<=i<n and i not in finish for i in ids)
            if not active:t=max(t,min(jobs[i][0] for i in range(n) if i not in finish))
            # Use a plain list of eligible IDs to check actual scheduling decisions.
            queue=[i for i in range(n) if jobs[i][0]<=t and i not in starts]
            expected=[]
            free=capacity-sum(sum(jobs[i][1:]) for i in active)
            if policy=='FIXED' and active:queue=[]
            while queue and len(active)+len(expected)<(1 if policy=='FCFS' else batch):
                choices=queue
                if policy in ('FCFS','FIXED','FIFO') or t-jobs[queue[0]][0]>=80:
                    choices=queue[:1]
                fit=[i for i in choices if sum(jobs[i][1:])<=free]
                if not fit:break
                pick=min(fit,key=lambda i:jobs[i][2]) if policy=='SHORT' else fit[0]
                free-=sum(jobs[pick][1:])
                queue.remove(pick)
                expected.append(pick)
            assert [i for i in ids if i not in active]==expected
            new=set(ids)-active
            for i in new:
                assert i not in starts and jobs[i][0]<=t+1e-8
                starts[i]=t
            if policy in ('FCFS','FIXED','FIFO'):assert set(starts)==set(range(len(starts)))
            pre=0.3+sum(jobs[i][1] for i in new)*0.025 if new else 0
            step=1+sum(.12+(jobs[i][1]+progress[i])/2000 for i in ids)
            near(row['prefill_ms'],pre);near(row['decode_ms'],step)
            t=round(t+pre+step,4);near(row['end_ms'],t)
            for i in ids:
                first.setdefault(i,t)
                progress[i]+=1
                if progress[i]==jobs[i][2]:finish[i]=t
            used=sum(jobs[i][1]+progress[i] for i in ids)
            active=set(ids)-finish.keys()
            reserved=sum(sum(jobs[i][1:]) for i in ids)
            assert used==int(row['KV_used'])<=reserved==int(row['reserved_before'])<=capacity
            assert sum(sum(jobs[i][1:]) for i in active)==int(row['reserved_after'])
            peak=max(peak,used)
        assert not active and len(finish)==n and progress==[j[2] for j in jobs]
        assert int(s['rounds'])==len(steps) and int(s['tokens'])==sum(progress)
        lat,ttft,tpot=[],[],[]
        for i,r in enumerate(group):
            assert i==int(r['id'])
            for k,v in [('start',starts),('first',first),('finish',finish)]:near(r[k],v[i])
            lat.append(finish[i]-jobs[i][0]);ttft.append(first[i]-jobs[i][0])
            near(r['total'],lat[-1]);near(r['TTFT'],ttft[-1])
            if progress[i]>1:
                tpot.append((finish[i]-first[i])/(progress[i]-1));near(r['TPOT'],tpot[-1])
            else:assert r['TPOT']==''
        duration=t-jobs[0][0]
        near(s['ms'],duration);near(s['tok_s'],1000*sum(progress)/duration)
        near(s['TTFT'],statistics.mean(ttft));near(s['mean_ms'],statistics.mean(lat))
        near(s['P95_ms'],sorted(lat)[math.ceil(.95*n)-1]);near(s['KV_peak'],peak)
        if tpot:near(s['TPOT'],statistics.mean(tpot))
        else:assert s['TPOT']=='NA'
    return len(requests),sum(map(len,traces.values()))

def verify_qubo():
    # Independent static-wave simulation; integer units of 0.0005 ms.
    jobs=[(24,28),(32,6),(8,16),(12,4)]
    feasible={}
    for mask in range(1,16):
        jobs_in=[j for i,j in enumerate(jobs) if mask>>i&1]
        if len(jobs_in)>3 or sum(x+1 for x,y in jobs_in)>55 or sum(x+y for x,y in jobs_in)>90:continue
        t=600+50*sum(x for x,y in jobs_in)
        total=0
        for k in range(max(y for x,y in jobs_in)):
            t+=2000+sum(240+x+k for x,y in jobs_in if y>k)
            total+=t*sum(y==k+1 for x,y in jobs_in)
        feasible[mask]=(t,total,len(jobs_in))
    costs={a:sa+feasible[15-a][1]+ta*feasible[15-a][2] for a,(ta,sa,_) in feasible.items() if 15-a in feasible}
    plans=rows('plans')
    assert len(plans)==len(costs)==6
    for r in plans:
        a=int(r['first_mask'])
        assert a+int(r['second_mask'])==15
        near(r['mean_ms'],costs[a]/8000)
        assert int(r['selected'])==(costs[a]==min(costs.values()))
    with open('Q.csv') as f:q=[[round(float(x)*2000) for x in r] for r in csv.reader(f)]
    opts=rows('variables')
    masks=[int(v['mask']) for v in opts]
    assert masks==list(feasible)*2 and len(q)==20
    for i,m in enumerate(masks):
        near(opts[i]['span'],feasible[m][0]/2000);near(opts[i]['sum_ms'],feasible[m][1]/2000)
        for j,n in enumerate(masks):
            common=int(i//10==j//10)+bin(m&n).count('1')
            expect=0
            if i==j:expect=feasible[m][1]-2000000*common
            if i<j:expect=4000000*common+(feasible[m][0]*feasible[n][2] if i<10<=j else 0)
            assert q[i][j]==expect
    # Enumerate all assignments by expanding the low bits, in a different order from C++.
    energies=[12000000]
    for j in range(20):
        delta=[q[j][j]]
        for i in range(j):delta+=[x+q[i][j] for x in delta]
        energies.extend([x+y for x,y in zip(energies,delta)])
    assert min(energies)==min(costs.values()) and len(energies)==1048576
    bits=Path('solution.txt').read_text().splitlines()[1].split()[-1]
    assert energies[int(bits[::-1],2)]==min(energies)
    print('QUBO PASS: 400 coefficients, 1048576 bit strings, 6 feasible schedules')

if __name__=='__main__':
    import os
    with tempfile.TemporaryDirectory() as td:
        os.chdir(td)
        run()
        print('Replayed requests / rounds:',replay('',8,1024))
        raw=rows('averages')
        means()
        for a,b in zip(raw,rows('recomputed')):
            assert a['policy']==b['policy'] and a['case']==b['case']
            for k in a:
                if k not in ('policy','case'):near(a[k],float(b[k]))
        for name in ['summary','requests','trace','trials','crossover','sweep','stress','averages','variables','Q','plans']:
            assert Path(name+'.csv').read_text()==(root/'实验记录'/(name+'.csv')).read_text(),name
        verify_qubo()
        sweep=rows('crossover')
        assert len(sweep)==512
        for length,r in enumerate(sweep,1):
            assert int(r['input_C'])==length
            # 三请求例子的解析式，独立于引擎的轮次遍历。
            near(r['fixed_A'],5.008);near(r['fifo_A'],5.5485+.026*length)
            near(r['fixed_B'],1.642);near(r['fifo_B'],1.642)
            near(r['fixed_C'],7.5485+.026*length);near(r['fifo_C'],4.426+.026*length)
            for label in ('fixed','fifo'):
                times=[float(r[label+'_'+a]) for a in 'ABC']
                near(r[label+'_mean'],sum(times)/3)
                near(r[label+'_end'],max(times))
            near(r['delta_mean'],(.026*length-2.582)/3)
        assert next(int(r['input_C']) for r in sweep if float(r['delta_mean'])>0)==100
        print('All 512 lengths match the analytical solution')
        run(root/'long.txt',2,1024)
        replay('custom_',2,1024)
        for z in rows('custom_summary'):
            if z['policy'] in ['FIXED','FIFO']:near(z['mean_ms'],float(sweep[-1][z['policy'].lower()+'_mean']))

        run(root/'demo.txt',2,32)
        replay('custom_',2,32)
        assert [r['ids'].strip() for r in rows('custom_trace') if r['policy']=='FIXED']==['0 1','0','0','0','2','2']
        assert [r['ids'].strip() for r in rows('custom_trace') if r['policy']=='FIFO']==['0 1','0 2','0 2','0']
        run(root/'demo.txt',2,6)
        assert all(int(z['rounds'])==7 for z in rows('custom_summary'))
        f=Path('in.txt')
        for bad in ['', '1 2 3 4','2 3\n1 2 3 4','1 1 -1','-1 2 1','0 0 1','0 100 1','2 2 1\n0 1 1','x']:
            f.write_text(bad);run(f,2,64,ok=False)
        f.write_text('0 2 1\n100 2 1',encoding='utf-8-sig')
        run(f,2,64);replay('custom_',2,64)
        for b in ['0','2x','-3','10000000000000000']:run(f,b,64,ok=False)
        rng=random.Random(2026)
        for j in range(40):
            batch=j%10+1
            cases=sorted((rng.randrange(300),rng.randint(1,42),rng.randint(1,22)) for _ in range(30))
            f.write_text(''.join('%d %d %d\n'%z for z in cases))
            run(f,batch,64);replay('custom_',batch,64)
        print('PASS: 40 randomized inputs, demo, tight KV, BOM, single token, idle, 13 rejected inputs')
        os.chdir(root)

