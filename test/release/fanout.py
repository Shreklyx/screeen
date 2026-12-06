#!/usr/bin/env python3
"""Local C++ relay HEVC/FLAC fan-out benchmark; never contacts production."""
import argparse, concurrent.futures, json, os, pathlib, secrets, socket, subprocess, tempfile, time, urllib.request

def port(kind):
    with socket.socket(socket.AF_INET, kind) as s:
        s.bind(('127.0.0.1', 0)); return s.getsockname()[1]

def main():
    p=argparse.ArgumentParser(); p.add_argument('server',type=pathlib.Path); p.add_argument('cli',type=pathlib.Path); p.add_argument('--viewers',type=int,default=4); p.add_argument('--seconds',type=int,default=6); p.add_argument('--output',type=pathlib.Path); p.add_argument('--fixture',type=pathlib.Path); a=p.parse_args()
    if not 1<=a.viewers<=32 or not 3<=a.seconds<=60: p.error('viewers 1–32, seconds 3–60')
    root=pathlib.Path(__file__).resolve().parents[2]; fixture=a.fixture.resolve() if a.fixture else root/'native/tests/data/test.h265'; password=secrets.token_hex(16); http=port(socket.SOCK_STREAM); url=f'http://127.0.0.1:{http}'
    server=a.server.resolve(); cli=a.cli.resolve(); results={}; procs=[]
    with tempfile.TemporaryDirectory() as temp:
        env=dict(os.environ, HOST='127.0.0.1', PORT=str(http), DIRECT_PORT=str(port(socket.SOCK_DGRAM)), HOST_PASSWORD=password, ROOM_SECRET=secrets.token_hex(32), DATA_DIR=temp, PUBLIC_DIR=str(root/'public'), TRUST_PROXY='0')
        def get(path):
            with urllib.request.urlopen(url+path,timeout=2) as r: return r.read().decode()
        try:
            srv=subprocess.Popen([server],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL); procs.append(srv)
            for _ in range(100):
                try: get('/readyz'); break
                except OSError: time.sleep(.1)
            else: raise RuntimeError('relay not ready')
            before=get('/metrics')
            log=pathlib.Path(temp)/'host.log'
            with log.open('w') as f:
                host=subprocess.Popen([cli,'host','--server',url,'--password',password,'--hevc',fixture,'--tone','--seconds',str(a.seconds+12),'--tcp'],stdout=f,stderr=subprocess.STDOUT); procs.append(host)
            for _ in range(100):
                room=next((x.split(' ',1)[1] for x in log.read_text().splitlines() if x.startswith('ROOM ')),None)
                if room: break
                time.sleep(.1)
            else: raise RuntimeError('host did not create room')
            started=time.monotonic()
            def view(i):
                cmd=[cli,'view','--server',url,'--code',room,'--seconds',str(a.seconds),'--tcp','--verify-hevc',fixture,'--verify-tone','--out',str(pathlib.Path(temp)/f'view-{i}.h265')]
                proc=subprocess.run(cmd,capture_output=True,text=True,timeout=a.seconds+12)
                result=json.loads(next(x[7:] for x in proc.stdout.splitlines() if x.startswith('RESULT ')))
                result['exitCode']=proc.returncode
                dec=subprocess.run(['ffmpeg','-v','error','-xerror','-threads','1','-i',str(pathlib.Path(temp)/f'view-{i}.h265'),'-f','null','-'],capture_output=True,timeout=30)
                result['ffmpegDecode']=dec.returncode==0
                return result
            with concurrent.futures.ThreadPoolExecutor(max_workers=a.viewers) as pool:
                futures=[pool.submit(view,i) for i in range(a.viewers)]; samples=[]
                while not all(f.done() for f in futures):
                    sample={'elapsed_s':round(time.monotonic()-started,3),'metrics':get('/metrics')}
                    try:
                        status=pathlib.Path(f'/proc/{srv.pid}/status').read_text(); sample['rss_kib']=int(next(x.split()[1] for x in status.splitlines() if x.startswith('VmRSS:'))); stat=pathlib.Path(f'/proc/{srv.pid}/stat').read_text().rsplit(')',1)[1].split(); sample['cpu_seconds']=(int(stat[11])+int(stat[12]))/os.sysconf('SC_CLK_TCK')
                    except (OSError,StopIteration,ValueError): pass
                    samples.append(sample); time.sleep(.5)
                viewers=[f.result() for f in futures]
            results={'viewers':viewers,'samples':samples,'metricsBefore':before,'metricsAfter':get('/metrics'),'fixture':fixture.name,'duration_seconds':a.seconds,'passed':all(v['exitCode']==0 and v['hevcFrames']>0 and v['hevcFirstKey'] and not v['hevcBad'] and v['lossless']>0 and not v['losslessBad'] and v['ffmpegDecode'] for v in viewers)}
        finally:
            for proc in reversed(procs):
                if proc.poll() is None: proc.terminate()
            for proc in reversed(procs):
                try: proc.wait(timeout=5)
                except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    report=json.dumps(results,indent=2); print(report)
    if a.output: a.output.write_text(report+'\n')
    return 0 if results['passed'] else 1
if __name__=='__main__': raise SystemExit(main())
