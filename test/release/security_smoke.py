#!/usr/bin/env python3
"""Local HTTP/WS policy smoke tests; not an independent security audit."""
import argparse,http.client,os,pathlib,secrets,socket,subprocess,tempfile,time,json
from fanout import port
p=argparse.ArgumentParser();p.add_argument('server',type=pathlib.Path);a=p.parse_args();root=pathlib.Path(__file__).resolve().parents[2];n=port(socket.SOCK_STREAM)
with tempfile.TemporaryDirectory() as state:
    env=dict(os.environ,HOST='127.0.0.1',PORT=str(n),DIRECT_PORT='0',HOST_PASSWORD=secrets.token_hex(16),ROOM_SECRET=secrets.token_hex(32),DATA_DIR=state,PUBLIC_DIR=str(root/'public'),TRUST_PROXY='0')
    srv=subprocess.Popen([a.server.resolve()],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    def request(method,path,headers={}):
        c=http.client.HTTPConnection('127.0.0.1',n,timeout=2);c.request(method,path,headers=headers);r=c.getresponse();result=(r.status,dict((k.lower(),v) for k,v in r.getheaders()),r.read());c.close();return result
    try:
        for _ in range(100):
            try:
                if request('GET','/readyz')[0]==200: break
            except OSError: time.sleep(.1)
        else: raise RuntimeError('server not ready')
        status,h,body=request('GET','/');assert status==200 and h['x-content-type-options']=='nosniff' and h['x-frame-options']=='DENY' and "frame-ancestors 'none'" in h['content-security-policy']
        assert request('GET','/../../etc/passwd')[0]==404
        assert request('POST','/readyz')[0]==405
        status,h,body=request('HEAD','/readyz');assert status==200 and h['content-length']=='2' and body==b''
        headers={'Connection':'Upgrade','Upgrade':'websocket','Sec-WebSocket-Version':'13','Sec-WebSocket-Key':'dGhlIHNhbXBsZSBub25jZQ==','Origin':'https://unrelated.invalid'}
        assert request('GET','/ws',headers)[0]==403
        assert request('GET','/direct',headers)[0]==403
        print(json.dumps({'passed':6,'scope':'HTTP/WS policy smoke only'}))
    finally:
        srv.terminate()
        try:srv.wait(timeout=5)
        except subprocess.TimeoutExpired:srv.kill();srv.wait()
